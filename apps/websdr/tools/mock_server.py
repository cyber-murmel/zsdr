#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Host stand-in for the board's web side: static files, GET /info and the WebSocket /iq with a
synthetic complex tone in noise as VRT 49.2 packets, paced in real time (needs `websockets`).

  mock_server.py [--port 8080] [--www DIR] [--rate 1250000] [--tone 125000]
                [--pkt-bytes 1360] [--pkts-per-msg 1]

Control (text JSON): tune, rate, gain, start, stop. Each setting change bumps the settings epoch, answers
{"op":"ack","epoch":N} and sends a context packet carrying it. A context also goes out at connect and
every second. /info carries an extra "tone_hz" so a test knows where the peak belongs."""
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
import vrt_build  # noqa: E402

RATES = [640000, 800000, 1000000, 1250000, 1600000, 2000000, 2500000, 3200000, 4000000, 5000000, 8000000, 10000000, 16000000, 20000000, 40000000]
FMIN, FMAX = 2200000000, 2900000000
GAINS = ["auto", 0, 10, 20, 30, 40, 50, 60, 71]
PKT_BYTES = 1360           # payload bytes of a data packet: one TCP segment of 20 + 1360 + 4 + 4 (WebSocket header) = 1388
PKTS_PER_MSG = 1           # one packet per WebSocket message, as the board's ring sender (tmp/websdr ring design)
PS = 10**12


def info(a):
    return {"board": "websdr-mock", "fw": "mock-1", "proto": "1.0", "rates": RATES, "formats": ["8+8"],
            "freq_min_hz": FMIN, "freq_max_hz": FMAX, "gains": GAINS, "tone_hz": a.tone}


class Session:
    def __init__(self, ws, a):
        self.ws, self.a = ws, a
        self.freq, self.rate, self.gain = 2437000000, a.rate, -1
        self.epoch, self.running = 0, False
        self.dcount = self.ccount = 0
        self.rng = np.random.default_rng(1)
        self.restart()

    def restart(self):
        self.n0 = 0                       # samples sent since the (re)start of the time base
        self.t0 = time.monotonic()
        self.base_ps = int(time.time()) * PS

    def ts(self, extra=0):
        sec, ps = divmod(self.base_ps + (self.n0 + extra) * PS // self.rate, PS)
        return sec, ps

    def context(self, changed):
        sec, ps = self.ts()
        pkt = vrt_build.context_packet(self.ccount, self.freq, self.rate, self.gain, sec, ps, changed, self.epoch)
        self.ccount = (self.ccount + 1) & 15
        return pkt

    def block(self, n):
        """n samples of the tone (amplitude 0.5 of full scale) plus noise, int8 I,Q."""
        t = (np.arange(self.n0, self.n0 + n) % self.rate) / self.rate
        ph = 2 * np.pi * self.a.tone * t
        iq = np.empty(2 * n)
        iq[0::2], iq[1::2] = 64 * np.cos(ph), 64 * np.sin(ph)
        iq += self.rng.normal(0, 1.5, 2 * n)
        return np.clip(np.round(iq), -128, 127).astype(np.int8).tobytes()

    def message(self):
        spp, npk = self.a.pkt_bytes // 2, self.a.pkts_per_msg
        pay = self.block(spp * npk)
        out = []
        for k in range(npk):
            sec, ps = self.ts(k * spp)
            out.append(vrt_build.data_packet(self.dcount, sec, ps, pay[k * spp * 2:(k + 1) * spp * 2]))
            self.dcount = (self.dcount + 1) & 15
        self.n0 += spp * npk
        return b"".join(out)

    async def control(self, text):
        try:
            m = json.loads(text)
            op = m["op"]
        except (ValueError, KeyError, TypeError):
            return await self.err("bad message")
        if op == "tune":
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
            return
        else:
            return await self.err("unknown op")
        self.epoch = (self.epoch + 1) & 0xFF
        await self.ws.send(json.dumps({"op": "ack", "epoch": self.epoch}))
        await self.ws.send(self.context(True))

    async def err(self, msg):
        await self.ws.send(json.dumps({"op": "err", "msg": msg}))

    async def reader(self):
        async for m in self.ws:
            if isinstance(m, str):
                await self.control(m)

    async def writer(self):
        spp_msg = self.a.pkt_bytes // 2 * self.a.pkts_per_msg
        last_ctx = 0.0
        while True:
            now = time.monotonic()
            if now - last_ctx >= 1.0:
                last_ctx = now
                await self.ws.send(self.context(False))
            if self.running and self.n0 <= (now - self.t0) * self.rate:
                if (now - self.t0) * self.rate - self.n0 > self.rate:   # fell behind by a second: resync, no catch up burst
                    self.restart()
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
        ctype = mimetypes.guess_type(f.name)[0] or "application/octet-stream"
        return Response(200, "OK", Headers({"Content-Type": ctype, "Cache-Control": "no-store"}), f.read_bytes())

    current = []   # the live session: the newest client wins, as on the board

    async def iq(ws):
        olds = list(current)
        current[:] = [ws]  # before the close handshakes: a client arriving meanwhile replaces this one
        for old in olds:
            await old.close(4001, "replaced")
        try:
            await Session(ws, a).run()
        finally:
            if ws in current:
                current.remove(ws)

    return http, iq


async def main(a, ready=None):
    http, iq = make_handlers(a)
    async with serve(iq, a.host, a.port, process_request=http, max_size=1 << 16, compression=None) as srv:
        port = srv.sockets[0].getsockname()[1]
        print(f"mock board on http://{a.host}:{port}/", flush=True)
        if ready:
            ready(port)
        await asyncio.get_running_loop().create_future()


def parser():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--host", default="127.0.0.1")
    p.add_argument("--port", type=int, default=8080)
    p.add_argument("--www", default=str(Path(__file__).resolve().parents[1] / "www"))
    p.add_argument("--rate", type=int, default=1250000, choices=RATES)
    p.add_argument("--tone", type=float, default=125000.0)
    p.add_argument("--pkt-bytes", type=int, default=PKT_BYTES, help="payload bytes of a data packet (multiple of 4)")
    p.add_argument("--pkts-per-msg", type=int, default=PKTS_PER_MSG, help="data packets per WebSocket message")
    return p


if __name__ == "__main__":
    try:
        asyncio.run(main(parser().parse_args()))
    except KeyboardInterrupt:
        pass
