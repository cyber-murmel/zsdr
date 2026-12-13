# SPDX-License-Identifier: GPL-3.0-or-later
"""Fault injection on a real board (ring design stage 5): reloads, zero window, injected drops. After each case
the `ring` shell command must show all slots free and nothing in flight. Skipped unless ZSDR_WEB_URL names the
board (http://host/ or ws://host/iq) and ZSDR_WEB_CONSOLE=roc selects the board's UART shell on the ROC. The
console opens once per session (it resets the board; see zsdr_web_board.py)."""

import asyncio
import json
import os
import socket
import sys
import time
from urllib.parse import urlparse

import pytest

from conftest import REPO
import zsdr_web_board as wb
import zsdr_web_margins as wm

websockets = pytest.importorskip("websockets")
sys.path.insert(0, str(REPO / "apps/zsdr-web/tools"))
import ws_probe  # noqa: E402

URL = os.environ.get("ZSDR_WEB_URL")
RATE = round(float(os.environ.get("ZSDR_WEB_FAULT_MSPS", "2.0")) * 1e6)
RELOADS = 20
RUN_S = 10.0
PAUSE_S = 5.0
SETTLE_S = 2.0
RCVBUF = 4096
REPLACED_CODE = 4001  # stream.c: the client was replaced by a newer one

pytestmark = pytest.mark.skipif(not (URL and wb.ENABLED),
                                reason="no board: set ZSDR_WEB_URL=http://<board>/ and ZSDR_WEB_CONSOLE=roc")


@pytest.fixture(scope="session")
def console():
    c = wb.Console(URL)
    yield c
    c.close()


@pytest.fixture(autouse=True)
def slots_free_after(console):
    yield
    text, idle = wb.wait_idle(console)
    print("RING:", next((ln for ln in text.splitlines() if ln.startswith("ring ")), text))
    assert idle, f"slots not all free ({wb.SLOTS}) or data in flight after the stream stopped:\n{text}"


class Meter:
    """Counts data packets, loss flags and counter gaps of the messages fed to it."""

    def __init__(self):
        self.samples = self.packets = self.gaps = self.lost = 0
        self.t0 = self.t1 = self.last = None

    def feed(self, msg):
        for typ, cnt, p in ws_probe.vrt_packets(msg):
            if typ == 4:
                continue
            self.t1 = time.time()
            if self.t0 is None:
                self.t0 = self.t1
                self.last = cnt
                continue
            self.packets += 1
            if cnt != (self.last + 1) & 15:
                self.gaps += 1
            self.last = cnt
            tr = int.from_bytes(p[-4:], "big")
            if tr >> 24 & 1 and tr >> 12 & 1:
                self.lost += 1
            self.samples += (len(p) - 24) // 2

    def stats(self):
        dt = (self.t1 - self.t0) if self.t0 is not None and self.t1 > self.t0 else 1.0
        return {"msps": self.samples / dt / 1e6, "lost": self.lost, "gaps": self.gaps}


def fails_of(meter):
    return wm.check_stream(meter.stats(), RATE, meter.packets, wm.BOARD)


async def connect(rcvbuf=None):
    import websockets
    url = ws_probe.normalize_url(URL)
    if rcvbuf is None:
        return await websockets.connect(url, max_size=None, ping_interval=None)
    u = urlparse(url)
    sock = socket.socket()
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, rcvbuf)
    sock.connect((u.hostname, u.port or 80))
    return await websockets.connect(url, sock=sock, max_size=None, ping_interval=None)


async def start(ws):
    for c in ({"op": "rate", "sps": RATE}, {"op": "tune", "hz": 2437000000}, {"op": "gain", "db": "auto"},
              {"op": "start"}):
        await ws.send(json.dumps(c))


async def read_for(ws, secs, meter=None):
    end = time.time() + secs
    while time.time() < end:
        m = await asyncio.wait_for(ws.recv(), 5)
        if meter is not None and isinstance(m, bytes):
            meter.feed(m)


def abort_tcp(ws):
    """Drop the connection without a WebSocket or TCP close handshake (RST)."""
    sock = ws.transport.get_extra_info("socket")
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, b"\x01\x00\x00\x00\x00\x00\x00\x00")
    ws.transport.abort()


def stream_run(secs):
    r = ws_probe.probe(URL, secs, RATE)
    print(ws_probe.summary(r))
    return wm.check_stream({"msps": r["msps"], "lost": r["lost"], "gaps": r["gaps"]}, RATE, r["packets"], wm.BOARD), r


def test_reloads_then_stream_within_margins():
    async def reload(i):
        ws = await connect()  # the newest client wins: a reload needs no retry
        await start(ws)
        await read_for(ws, 1.0)
        if i % 2:
            abort_tcp(ws)
        else:
            await ws.close()

    for i in range(RELOADS):
        try:
            asyncio.run(reload(i))
        except Exception as e:
            raise AssertionError(f"reload {i} ({'abort' if i % 2 else 'close'}): {e!r}") from e
    time.sleep(SETTLE_S)  # the board may still be tearing down the last reset connection
    fails, r = stream_run(RUN_S)
    assert not fails, f"{fails}; lossat {r['loss_at']} gapat {r['gap_at']}"


def test_second_client_takes_over():
    async def run():
        first = await connect()
        await start(first)
        await read_for(first, 1.0)
        second = await connect()
        await start(second)
        await read_for(second, 1.0)
        with pytest.raises(websockets.exceptions.ConnectionClosed):
            await read_for(first, 5.0)
        assert first.close_code == REPLACED_CODE, f"close code {first.close_code}"
        await second.close()

    asyncio.run(run())


TAKEOVER_S = 5.0  # a newer client must be served within this, whatever the evicted peer does


def test_stalled_peer_is_replaced():
    """The live client stops reading (zero window, no close handshake possible): a second one is served within
    TAKEOVER_S, then a third replaces the second."""
    async def first_data(ws):
        while True:
            if isinstance(await ws.recv(), bytes):
                return

    async def served(ws):
        await start(ws)
        await asyncio.wait_for(first_data(ws), TAKEOVER_S)

    async def run():
        stalled = await connect(RCVBUF)
        await start(stalled)
        await read_for(stalled, 1.0)
        stalled.transport.pause_reading()  # its window fills, the board's close and 4001 frames cannot be sent
        await asyncio.sleep(PAUSE_S)
        second = await connect()
        await served(second)
        third = await connect()
        await served(third)
        await third.close()
        stalled.transport.abort()

    asyncio.run(run())


def test_zero_window_then_resume():
    async def run():
        ws = await connect(RCVBUF)
        await start(ws)
        await read_for(ws, 1.0)
        ws.transport.pause_reading()  # the receive buffer fills, the board sees a zero window and probes
        await asyncio.sleep(PAUSE_S)
        ws.transport.resume_reading()
        await read_for(ws, SETTLE_S)  # backlog and the loss flags of the pause
        meter = Meter()
        await read_for(ws, RUN_S, meter)
        await ws.close()
        return meter

    meter = asyncio.run(run())
    print(meter.stats(), "packets", meter.packets)
    assert meter.packets > 0, "no data after the pause: stream did not continue"
    fails = fails_of(meter)
    assert not fails, str(fails)


def test_drop_injection_recovers(console):
    permille = 10  # 1 %
    console.shell(f"ring drop {permille}")
    try:
        r = ws_probe.probe(URL, 30, RATE)
        print(ws_probe.summary(r))
    finally:
        console.shell("ring drop 0")
    fails, r = stream_run(RUN_S)
    assert not fails, f"{fails}; lossat {r['loss_at']} gapat {r['gap_at']}"
