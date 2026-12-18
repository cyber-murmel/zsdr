#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Host stand-in for the board's web side: static files, GET /info and the WebSocket /iq with a
synthetic complex tone in noise as VRT 49.2 packets, paced in real time (needs `websockets`).

  mock_server.py [--port 8080] [--www DIR] [--rate 1250000] [--tone 125000] [--burst -200000]
                [--pkt-bytes 1360] [--pkts-per-msg 3] [--restart-ms 0] [--loss-percent 0] [--freeze-after-s S]
                [--clock-ppm P] [--refuse-tune] [--bad-every N]
                [--multiapp [--running APP] [--in-use-by WHO] [--drive-busy] [--fail-start]
                 [--start-ms N] [--stop-ms N] [--slow-file NAME [--slow-s S]]]

Control (text JSON): tune, rate, gain, start, stop. Each setting change bumps the settings epoch, answers
{"op":"ack","epoch":N} and sends a context packet carrying it. A context also goes out at connect and
every second. Besides the tone the signal has short FSK bursts (100 to 400 us, mean gap 0.25 s) around
the burst offset, scheduled by sample index. /info carries the extra "tone_hz" and "burst_hz" so a test
knows where the peaks belong.

Faults for the stability tests: --restart-ms N pauses the stream for N ms after every ack and its context, like
the radio restarting behind a change (no samples, no packets). --loss-percent P skips P percent of the messages
the way a loaded board does: the sample clock, the time stamp and the packet counter advance, nothing is sent,
and the next packet carries the trailer loss bit. --freeze-after-s S makes the first connection go silent S
seconds after it opened (TCP stays open, nothing is sent or answered), like a board that lost power; later
connections are fine.
--clock-ppm P makes the time stamps run P ppm slow against the wall clock the stream is paced
by: stream time falls behind wall time by P microseconds per second, as with the crystal drift of a real board
(use a large P to see it in seconds). --refuse-tune answers every tune with an
err, like a board that cannot reach the frequency. --bad-every N ends every Nth data message with two stray bytes
(a mis-sized message: its packets are good, the message does not end on a packet boundary).

--multiapp plays the web build of apps/multiapp (mock_apps.py) in place of the standalone firmware apps/zsdr-web: the
list of apps at /, /apps with run and stop, the page at /zsdr-web/ with /zsdr-web/info and /zsdr-web/iq (the
stream above, while the app zsdr_web runs). Without it the page is at / with /info and /iq and there is no /apps."""
import argparse
import asyncio
import json
import mimetypes
import sys
import time
from http import HTTPStatus
from pathlib import Path

import numpy as np
from websockets.asyncio.server import serve
from websockets.datastructures import Headers
from websockets.http11 import Response

sys.path.insert(0, str(Path(__file__).resolve().parent))
import mock_apps  # noqa: E402
import vrt_build  # noqa: E402

RATE_4BIT = 80000000       # 4+4 bit items, one byte a sample (I high nibble, Q low); every other rate is 8+8
LSB_RANGE = range(2, 7)    # the 4 bit window [lsb+3:lsb] of the 10 bit values; 8+8 carries [9:2]
RATES = [640000, 800000, 1000000, 1250000, 1600000, 2000000, 2500000, 3200000, 4000000, 5000000, 8000000, 10000000, 16000000, 20000000, 40000000, RATE_4BIT]
FMIN, FMAX = 2200000000, 2900000000
GAINS = ["auto", 0, 10, 20, 30, 40, 50, 60, 71]
PKT_BYTES = 1360           # payload bytes of a data packet: one TCP segment of 20 + 1360 + 4 + 4 (WebSocket header) = 1388
PKTS_PER_MSG = 3           # as the board: one ring node of three packets is one WebSocket message (the board sends it fragmented)
STRAY_TAIL = b"\0\0"        # less than a packet header: a message that does not end on a packet boundary
PS = 10**12
DEFAULT_WWW = Path(__file__).resolve().parents[3] / "web" / "zsdr-qt" / "dist"
BURST_MEAN_GAP_S = 0.25
BURST_MIN_S, BURST_MAX_S = 100e-6, 400e-6
BURST_SYMBOL_S = 4e-6
BURST_DEVIATION_HZ = 50e3
BURST_AMPLITUDE = 64       # int8 counts, like the tone: half of full scale


def make_burst(rate, length, center_hz, rng):
    """A continuous-phase FSK burst of `length` samples around `center_hz`, complex, amplitude 1."""
    samples_per_symbol = max(1, round(BURST_SYMBOL_S * rate))
    symbols = rng.choice([-1.0, 1.0], size=-(-length // samples_per_symbol))
    inst_hz = center_hz + BURST_DEVIATION_HZ * np.repeat(symbols, samples_per_symbol)[:length]
    return np.exp(2j * np.pi * np.cumsum(inst_hz) / rate)


def lsb_field(a):
    """The window of the 4 bit items the board chose, as the firmware reports it; nothing with --lsb 0."""
    return {"lsb": a.lsb} if a.lsb else {}


def info(a):
    return {"board": "zsdr-web-mock", "fw": "mock-1", "proto": "1.0", "rates": RATES, "formats": ["8+8", "4+4"],
            "freq_min_hz": FMIN, "freq_max_hz": FMAX, "gains": GAINS, "tone_hz": a.tone,
            "burst_hz": a.burst, **lsb_field(a)}


class Session:
    def __init__(self, ws, a, freeze_after_s=None):
        self.ws, self.a = ws, a
        self.freeze_at = None if freeze_after_s is None else time.monotonic() + freeze_after_s
        self.paused_until = 0.0           # the radio restart after a change: no samples before this time
        self.loss_pending = False         # the next packet carries the loss bit
        self.loss_rng = np.random.default_rng(2)
        self.freq, self.rate, self.gain = 2437000000, a.rate, -1
        self.epoch, self.running = 0, False
        self.dcount = self.ccount = 0
        self.messages_built = 0
        self.send_lock = asyncio.Lock()   # an ack and its context go out with no data message between them
        self.rng = np.random.default_rng(1)
        self.restart()

    def restart(self):
        self.n0 = 0                       # samples sent since the (re)start of the time base
        self.burst = None                 # (first sample index, complex waveform) of the next burst
        self.t0 = time.monotonic()
        self.base_ps = int(time.time()) * PS

    def ts(self, extra=0):
        stamped = int((self.n0 + extra) * PS / (self.rate * (1 + self.a.clock_ppm / 1e6)))
        sec, ps = divmod(self.base_ps + stamped, PS)
        return sec, ps

    def context(self, changed):
        sec, ps = self.ts()
        pkt = vrt_build.context_packet(self.ccount, self.freq, self.rate, self.gain, sec, ps, changed, self.epoch)
        self.ccount = (self.ccount + 1) & 15
        return pkt

    def next_burst(self, after_n):
        start = after_n + int(self.rng.exponential(BURST_MEAN_GAP_S) * self.rate)
        length = int(self.rng.uniform(BURST_MIN_S, BURST_MAX_S) * self.rate)
        self.burst = (start, make_burst(self.rate, length, self.a.burst, self.rng))

    def add_bursts(self, iq, n):
        """Add the bursts that overlap samples n0 .. n0 + n of the block (interleaved I,Q floats)."""
        end_n = self.n0 + n
        while True:
            if self.burst is None:
                self.next_burst(self.n0)
            start, wave = self.burst
            if start >= end_n:
                return
            first, last = max(start, self.n0), min(start + len(wave), end_n)
            if last > first:
                part = BURST_AMPLITUDE * wave[first - start:last - start]
                iq[2 * (first - self.n0):2 * (last - self.n0):2] += part.real
                iq[2 * (first - self.n0) + 1:2 * (last - self.n0):2] += part.imag
            if start + len(wave) > end_n:
                return
            self.next_burst(start + len(wave))

    def is_wide4(self):
        return self.rate == RATE_4BIT

    def bytes_per_sample(self):
        return 1 if self.is_wide4() else 2

    def block(self, n):
        """n samples of the tone (amplitude 0.5 of full scale), the bursts and noise: int8 I,Q, or at 80 MS/s the
        4+4 bytes of the same ADC values (8+8 counts divided by 2^(lsb-2), the window of the 4 bits)."""
        t = (np.arange(self.n0, self.n0 + n) % self.rate) / self.rate
        ph = 2 * np.pi * self.a.tone * t
        iq = np.empty(2 * n)
        iq[0::2], iq[1::2] = 64 * np.cos(ph), 64 * np.sin(ph)
        self.add_bursts(iq, n)
        if not self.is_wide4():
            iq += self.rng.normal(0, 1.5, 2 * n)
            return np.clip(np.round(iq), -128, 127).astype(np.int8).tobytes()
        iq = iq / 2 ** ((self.a.lsb or max(LSB_RANGE)) - 2) + self.rng.normal(0, 0.5, 2 * n)
        nibbles = np.clip(np.round(iq), -8, 7).astype(np.int8)
        return ((nibbles[0::2] & 15) << 4 | (nibbles[1::2] & 15)).astype(np.uint8).tobytes()

    def message(self):
        width = self.bytes_per_sample()
        spp, npk = self.a.pkt_bytes // width, self.a.pkts_per_msg
        pay = self.block(spp * npk)
        out = []
        for k in range(npk):
            sec, ps = self.ts(k * spp)
            out.append(vrt_build.data_packet(self.dcount, sec, ps, pay[k * spp * width:(k + 1) * spp * width],
                                             self.loss_pending))
            self.loss_pending = False
            self.dcount = (self.dcount + 1) & 15
        self.n0 += spp * npk
        self.messages_built += 1
        if self.a.bad_every and self.messages_built % self.a.bad_every == 0:
            out.append(STRAY_TAIL)
        return b"".join(out)

    def skip_message(self):
        """A message the board shed: its samples, time and packet counter pass, the next packet says so."""
        self.n0 += self.a.pkt_bytes // self.bytes_per_sample() * self.a.pkts_per_msg
        self.dcount = (self.dcount + self.a.pkts_per_msg) & 15
        self.loss_pending = True

    def is_shedding(self):
        return self.a.loss_percent > 0 and self.loss_rng.random() * 100 < self.a.loss_percent

    def is_frozen(self):
        return self.freeze_at is not None and time.monotonic() >= self.freeze_at

    async def control(self, text):
        if self.is_frozen():
            return
        try:
            m = json.loads(text)
            op = m["op"]
        except (ValueError, KeyError, TypeError):
            return await self.err("bad message")
        if op == "tune":
            if self.a.refuse_tune:
                return await self.err("frequency not reachable")
            hz = m.get("hz")
            if not isinstance(hz, (int, float)) or not FMIN <= hz <= FMAX:
                return await self.err("frequency out of range")
            self.freq = int(hz)
        elif op == "rate":
            if m.get("sps") not in RATES:
                return await self.err("rate not offered")
            self.rate = m["sps"]
            self.restart()
        elif op == "gain":
            g = m.get("db")
            if g == "auto":
                self.gain = -1
            elif isinstance(g, (int, float)) and 0 <= g <= 71:
                self.gain = g
            else:
                return await self.err("gain out of range")
        elif op in ("start", "stop"):
            self.running = op == "start"
            if self.running:
                self.restart()
        else:
            return await self.err("unknown op")
        self.epoch = (self.epoch + 1) & 0xFF
        async with self.send_lock:
            # the firmware knows the window before the start only with the automatic gain (a fixed gain picks it from a
            # burst at the start)
            lsb = lsb_field(self.a) if self.is_wide4() and self.gain < 0 else {}
            await self.ws.send(json.dumps({"op": "ack", "epoch": self.epoch, **lsb}))
            await self.ws.send(self.context(True))
        self.paused_until = time.monotonic() + self.a.restart_ms / 1e3

    async def err(self, msg):
        await self.ws.send(json.dumps({"op": "err", "msg": msg}))

    async def reader(self):
        async for m in self.ws:
            if isinstance(m, str):
                await self.control(m)

    async def writer(self):
        spp_msg = self.a.pkt_bytes // self.bytes_per_sample() * self.a.pkts_per_msg
        last_ctx = 0.0
        was_paused = False
        while True:
            now = time.monotonic()
            if self.is_frozen():
                await asyncio.sleep(0.05)
                continue
            if now - last_ctx >= 1.0:
                last_ctx = now
                async with self.send_lock:
                    await self.ws.send(self.context(False))
            is_paused = now < self.paused_until
            if was_paused and not is_paused:
                self.restart()   # the stream starts again in real time, with no catch up
            was_paused = is_paused
            if self.running and not is_paused and self.n0 <= (now - self.t0) * self.rate:
                if (now - self.t0) * self.rate - self.n0 > self.rate:   # fell behind by a second: resync, no catch up burst
                    self.restart()
                if self.is_shedding():
                    self.skip_message()
                else:
                    async with self.send_lock:
                        await self.ws.send(self.message())
                await asyncio.sleep(0)
            else:
                await asyncio.sleep(min(0.01, spp_msg / self.rate / 4))

    async def run(self):
        await self.ws.send(self.context(True))
        tasks = [asyncio.create_task(self.reader()), asyncio.create_task(self.writer())]
        try:
            await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
        finally:
            for t in tasks:
                t.cancel()


def make_handlers(a):
    www = Path(a.www).resolve()

    def http(connection, request):
        path = request.path.split("?")[0]
        if path == "/iq":
            return None
        if path == "/info":
            return Response(200, "OK", Headers({"Content-Type": "application/json"}), json.dumps(info(a)).encode())
        rel = "index.html" if path == "/" else path.lstrip("/")
        f = (www / rel).resolve()
        if www not in f.parents and f != www or not f.is_file():
            return Response(404, "Not Found", Headers({"Content-Type": "text/plain"}), b"not found\n")
        ctype = "application/wasm" if f.suffix == ".wasm" else mimetypes.guess_type(f.name)[0] or "application/octet-stream"
        return Response(200, "OK", Headers({"Content-Type": ctype, "Cache-Control": "no-store"}), f.read_bytes())

    current = []   # the live session: the newest client wins, as on the board
    freezes_left = [a.freeze_after_s is not None]

    async def iq(ws):
        olds = list(current)
        current[:] = [ws]  # before the close handshakes: a client arriving meanwhile replaces this one
        for old in olds:
            await old.close(4001, "replaced")
        try:
            freeze_after_s = a.freeze_after_s if freezes_left[0] else None
            freezes_left[0] = False
            await Session(ws, a, freeze_after_s).run()
        finally:
            if ws in current:
                current.remove(ws)

    return http, iq


async def main(a, ready=None):
    http, iq = make_handlers(a)
    host, port = (a.host, a.port) if not a.multiapp else ("127.0.0.1", 0)   # the router takes the public port
    async with serve(iq, host, port, process_request=http, max_size=1 << 16, compression=None) as srv:
        port = srv.sockets[0].getsockname()[1]
        if a.multiapp:
            board = mock_apps.AppBoard(a, a.www, lambda: info(a))
            router = await board.serve(a.host, a.port, port)
            port = router.sockets[0].getsockname()[1]
        print(f"mock board on http://{a.host}:{port}/", flush=True)
        if ready:
            ready(port)
        await asyncio.get_running_loop().create_future()


def parser():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--host", default="127.0.0.1")
    p.add_argument("--port", type=int, default=8080)
    p.add_argument("--www", default=str(DEFAULT_WWW))
    p.add_argument("--rate", type=int, default=1250000, choices=RATES)
    p.add_argument("--lsb", type=int, default=max(LSB_RANGE), choices=[0, *LSB_RANGE],
                   help="80 MS/s: the window of the 4 bits, in /info and the ack (0: not reported)")
    p.add_argument("--tone", type=float, default=125000.0)
    p.add_argument("--burst", type=float, default=-200000.0, help="centre of the FSK bursts, Hz from the tuned frequency")
    p.add_argument("--pkt-bytes", type=int, default=PKT_BYTES, help="payload bytes of a data packet (multiple of 4)")
    p.add_argument("--pkts-per-msg", type=int, default=PKTS_PER_MSG, help="data packets per WebSocket message")
    p.add_argument("--restart-ms", type=int, default=0, help="pause the stream this long after every ack, like the radio restart")
    p.add_argument("--loss-percent", type=float, default=0.0, help="share of messages shed with the loss bit set on the next packet")
    p.add_argument("--freeze-after-s", type=float, default=None, help="the first connection goes silent after this long, TCP stays open")
    p.add_argument("--clock-ppm", type=float, default=0.0, help="time stamps run this many ppm slow against wall time")
    p.add_argument("--bad-every", type=int, default=0, help="end every Nth data message with two stray bytes")
    p.add_argument("--refuse-tune", action="store_true", help="answer every tune with an err")
    p.add_argument("--multiapp", action="store_true", help="play the web build of apps/multiapp (list, /apps, /zsdr-web/)")
    p.add_argument("--running", choices=[name for name, _, _ in mock_apps.APPS], help="multiapp: this app runs at the start")
    p.add_argument("--in-use-by", help="multiapp: the running app is in use by a client of this address")
    p.add_argument("--drive-busy", action="store_true", help="multiapp: run and stop answer 409 busy, force or not")
    p.add_argument("--fail-start", action="store_true", help="multiapp: a start ends stopped, with an error")
    p.add_argument("--slow-file", help="multiapp: this file of the page streams for --slow-s seconds, no other request is answered meanwhile")
    p.add_argument("--slow-s", type=float, default=4.0, help="multiapp: the time the --slow-file takes")
    p.add_argument("--start-ms", type=int, default=300, help="multiapp: a start takes this long")
    p.add_argument("--stop-ms", type=int, default=100, help="multiapp: a stop takes this long")
    return p


if __name__ == "__main__":
    try:
        asyncio.run(main(parser().parse_args()))
    except KeyboardInterrupt:
        pass
