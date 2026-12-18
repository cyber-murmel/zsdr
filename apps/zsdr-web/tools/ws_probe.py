#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Probe the zsdr-web /iq stream: set rate, tune, gain, start; count messages, bytes, delivered rate,
stream counter gaps, VRT trailer loss flags and context packets for N seconds.

  ws_probe.py ws://HOST/zsdr-web/iq [SECS] [RATE_SPS] [RECV_S]    (apps/multiapp; the app must run)
  ws_probe.py ws://HOST/iq [SECS] [RATE_SPS] [RECV_S]             (the firmware apps/zsdr-web)

RECV_S (default 5) is the silence in seconds after which the probe gives up.

The last output line is the summary (bench scripts take it with tail -1). New fields are appended at its end:
  packets N gapat [[idx, sec], ...] lossat [[idx, sec], ...]   (first 10 each; idx counts data packets, sec since the first one)."""

import asyncio
import json
import struct
import sys
import time

MAX_EVENTS = 10
RATE_4BIT_SPS = 80_000_000  # the rate of the 4+4 bit items: one byte a sample, the others have two


def bytes_per_sample(rate):
    return 1 if rate == RATE_4BIT_SPS else 2


def vrt_packets(msg):
    """Split a message into (type, count, bytes) of whole VRT packets."""
    out, pos = [], 0
    while pos < len(msg):
        h = struct.unpack_from(">I", msg, pos)[0]
        n = (h & 0xFFFF) * 4
        out.append((h >> 28, h >> 16 & 15, msg[pos:pos + n]))
        pos += n
    return out


def normalize_url(url):
    """http://host/ or host -> ws://host/iq, http://host/zsdr-web/ -> ws://host/zsdr-web/iq (the iq of the page's
    directory); a ws:// URL of a file passes."""
    if url.startswith("http://"):
        url = "ws://" + url[7:]
    elif "://" not in url:
        url = "ws://" + url
    path = url.split("://", 1)[1].partition("/")[2]
    if path == "":
        return url.rstrip("/") + "/iq"
    return url + "iq" if path.endswith("/") else url


async def probe_async(url, secs=10, rate=2000000, hz=2437000000, log=None, recv_s=5):
    import websockets
    r = dict(msgs=0, bytes=0, samples=0, gaps=0, lost=0, ctx=0, packets=0, gap_at=[], loss_at=[], texts=[],
             msps=0.0, dt=0.0)
    async with websockets.connect(normalize_url(url), max_size=None, ping_interval=None) as ws:
        for c in ({"op": "rate", "sps": rate}, {"op": "tune", "hz": hz}, {"op": "gain", "db": "auto"}, {"op": "start"}):
            await ws.send(json.dumps(c))
        last = t0 = None
        end = time.time() + secs + 3
        while time.time() < end:
            m = await asyncio.wait_for(ws.recv(), recv_s)
            if isinstance(m, str):
                r["texts"].append(m)
                continue
            r["msgs"] += 1
            r["bytes"] += len(m)
            for typ, cnt, p in vrt_packets(m):
                if typ == 4:
                    r["ctx"] += 1
                    if log and (r["ctx"] <= 3 or r["ctx"] % 5 == 0):
                        log(f"ctx {len(p)} bytes")
                    continue
                now = time.time()
                if t0 is None:
                    t0 = now
                    continue
                idx, sec = r["packets"], round(now - t0, 3)
                r["packets"] += 1
                if last is not None and cnt != (last + 1) & 15:
                    r["gaps"] += 1
                    if len(r["gap_at"]) < MAX_EVENTS:
                        r["gap_at"].append([idx, sec])
                last = cnt
                tr = struct.unpack(">I", p[-4:])[0]
                if tr >> 24 & 1 and tr >> 12 & 1:
                    r["lost"] += 1
                    if len(r["loss_at"]) < MAX_EVENTS:
                        r["loss_at"].append([idx, sec])
                r["samples"] += (len(p) - 24) // bytes_per_sample(rate)
        r["dt"] = time.time() - t0
        r["msps"] = r["samples"] / r["dt"] / 1e6
    return r


def probe(url, secs=10, rate=2000000, **kw):
    """Run the probe; returns a dict with msps (MS/s), gaps, lost, ctx, packets, gap_at, loss_at, msgs, bytes."""
    return asyncio.run(probe_async(url, secs, rate, **kw))


def summary(r):
    return (f"msgs {r['msgs']} bytes {r['bytes']} rate {r['msps']:.3f} MS/s gaps {r['gaps']} lossflags {r['lost']} "
            f"ctx {r['ctx']} avg msg {r['bytes'] / max(r['msgs'], 1):.0f} B packets {r['packets']} "
            f"gapat {json.dumps(r['gap_at'])} lossat {json.dumps(r['loss_at'])}")


def main(argv):
    url = argv[1]
    secs = float(argv[2]) if len(argv) > 2 else 10
    rate = int(argv[3]) if len(argv) > 3 else 2000000
    recv_s = float(argv[4]) if len(argv) > 4 else 5
    r = probe(url, secs, rate, log=print, recv_s=recv_s)
    print("texts", r["texts"][:6])
    print(summary(r))


if __name__ == "__main__":
    main(sys.argv)
