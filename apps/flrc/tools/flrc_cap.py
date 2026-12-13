#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Drive the flrc app over its CDC-ACM shell: send a packet from the SX1280, record it, decode it.

  flrc_cap.py cap [--sx MODE ARGS..] [--len N] [--out BASE] [--decode ...]
  flrc_cap.py decode FILE [--mode flrc|gfsk] [--rate BPS] [--fs HZ] [--fif HZ] [--sync HEX]
                          [--header fixed|var] [--crc N] [--length N] [--whiten]
  flrc_cap.py toa JOBS [--caps N]
  flrc_cap.py bits FILE [--rate BPS] [--fs HZ] [--fif HZ]
  flrc_cap.py pack RAW OUT [--rate BPS] [--decimate N] [--margin-us US]
  flrc_cap.py per [--mode flrc|gfsk] [--rate KBPS] [--bt B] [--h H] [--white] [--hdr var|fixed] [--len N]
                  [--n N] [--gap MS] [--power DBM] [--matrix] [--csv FILE]
  flrc_cap.py txper [--mode flrc|gfsk] [--rate KBPS] [--bt B] [--h H] [--white] [--hdr var|fixed] [--len N]
                    [--n N] [--gap MS] [--matrix] [--csv FILE]

`cap`: the TX board (T3-S3 with the SX1280, default serial 9C139EF10CA0) is configured with
`sflrc sx cfg MODE freq=2475 ARGS` and read back (`sflrc sx show`), the RX board (DevKitC, serial
90DA724F975C) is tuned (`sflrc tune 2475 20`), the SX1280 sends (`sflrc sx sendn 1000 LEN 0`: a big
endian sequence number, then the bytes 02 03 04 ...) and the receiver dumps 16380 samples at 16 MS/s
(`sflrc cap 16380 16 dump`, the signal at +4 MHz IF). The RF switch coordinator (C5, 3C:DC:75:8C:7E:60)
connects the T3-S3 to the DevKitC on load 5. The capture is saved as BASE.npy (complex64) and decoded
when --decode is given.

`decode` slices and decodes a .npy (complex) or .cs16 (int16 I/Q) file with flrc_ref.py; `bits`
prints the slicer bits (the discriminator decisions, before the MSK decoding); `toa` is the burst
duration matrix (a jobs file of `name|sx cfg args|len` lines, the durations by edge detection);
`pack` trims a raw capture to its burst plus a margin, mixes the IF away and decimates, and writes
the compact int16 form the host tests store.

`per` is the packet error rate of the live receiver (`sflrc rx start/frames/stats` on the DevKitC):
the SX1280 on the T3-S3 sends `sflrc sx sendn` frames (batches of 100, at most 1000 per call) at the
power its firmware is built for, which the tool reads back and refuses above --power (default -18 dBm,
never above +3). A frame is good when its CRC held and its length, CRC-32 and first bytes are those of
the counting payload of a new sequence number. --matrix runs six FLRC rates x BT x header x 6/64/117 B
and GFSK 250/1000/2000 kb/s x h x whitening and writes a CSV (a configuration the receiver refuses,
GFSK 2 Mb/s needs 8 MS/s, gets a row with its reason).

`txper` is the reverse: the S3 on the DevKitC transmits (`sflrc tx cfg ...`, `sflrc tx sendn N GAP LEN`)
and the SX1280 on the T3-S3 receives (`sflrc sx cfg ...`, `sflrc sx rxn N IDLE LEN`, which counts the
frames of a new sequence number whose CRC held and whose bytes are the counting payload). The S3 sends
the counting payload of `sx sendn` (a big endian sequence number, then byte k = k). A configuration
the S3 refuses (a signal too wide for its 5 MS/s stream, a frame too long for its prerender buffer) gets
a row with the reason. --matrix runs FLRC six rates x BT off/0.5/1.0 x header x 6/64/117 B and the
`per` GFSK set.
"""

import argparse
import glob
import importlib.util
import json
import os
import re
import sys
import time
import zlib

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "..", "scripts"))
from zsdr_host import capture, rfswitch, shell  # noqa: E402
from zsdr_host.shell import ToolError  # noqa: E402

FS = 16e6
IF_HZ = 4e6
TX_SERIAL = "9C139EF10CA0"
RX_SERIAL = "90DA724F975C"
SWITCH_SERIAL = "3C:DC:75:8C:7E:60"
FREQ_MHZ = 2475
RX_GAIN = 20
CAP_SAMPLES = 16380
CAP_MSPS = 16


def load_ref():
    spec = importlib.util.spec_from_file_location("flrc_ref", os.path.join(HERE, "flrc_ref.py"))
    mod = importlib.util.module_from_spec(spec)
    sys.modules.setdefault("flrc_ref", mod)
    spec.loader.exec_module(mod)
    return mod


def port_of(serial):
    p = glob.glob("/dev/serial/by-id/*%s*" % serial)
    if len(p) != 1:
        raise ToolError("%d ports match *%s*: pass the port" % (len(p), serial))
    return p[0]


def read_iq(path):
    """Complex samples of a .npy (complex, or int16 pairs) or .cs16 file."""
    if path.endswith(".npy"):
        x = np.load(path)
        if np.iscomplexobj(x):
            return x
    else:
        x = np.fromfile(path, dtype="<i2")
    return x[0::2].astype(float) + 1j * x[1::2].astype(float)


def dump_to_iq(lines):
    """The `sflrc cap ... dump` text: one 32 bit word per sample, I in the low 16 bits."""
    words = " ".join(l for l in lines if not l.startswith("cap:")).split()
    v = np.array([int(w, 16) for w in words if len(w) == 8], dtype=np.uint32)
    return (v & 0xFFFF).astype(np.uint16).astype(np.int16) + 1j * (v >> 16).astype(np.uint16).astype(np.int16)


def bursts_us(iq, fs=FS, start_db=10.0, stop_db=6.0):
    """Burst durations in us: flrc_ref.detect_bursts (adaptive floor, hysteresis) finds each burst,
    then the edges are refined to the -6 dB crossings of the 16 sample boxcar power against the
    burst's median level (sub-sample, linear interpolation). Bursts under 10 us are dropped."""
    R = load_ref()
    us = int(fs / 1e6)
    s = np.convolve(np.abs(iq) ** 2, np.ones(us) / us, mode="same")
    out = []
    for r0, r1 in R.detect_bursts(iq, us, start_db, stop_db, fast_sym=1.0, min_symbols=10):
        lo, hi = max(1, r0 - 4 * us), min(len(s) - 1, r1 + 4 * us)
        thr = np.median(s[r0:r1]) / 4
        seg = s[lo:hi] > thr
        idx = np.where(seg)[0]
        if not len(idx):
            continue
        i, j = lo + idx[0], lo + idx[-1]
        rr = i - 1 + (thr - s[i - 1]) / (s[i] - s[i - 1])
        ff = j + (s[j] - thr) / (s[j] - s[j + 1]) if j + 1 < len(s) else j
        out.append((ff - rr) / fs * 1e6)
    return out


def open_boards(a):
    sw = shell.open_serial_quiet(a.switch_port or port_of(SWITCH_SERIAL))
    try:
        path = rfswitch.select_switch(sw, "lora", 6, (5, 6), 5)
        print("switch", path)
    finally:
        sw.close()
    tx = shell.open_shell(a.tx_port or port_of(TX_SERIAL))
    rx = shell.open_shell(a.rx_port or port_of(RX_SERIAL))
    print("\n".join(rx.command("sflrc tune %d %d" % (FREQ_MHZ, RX_GAIN))))
    return tx, rx


def configure(tx, cfg):
    mode, *rest = cfg.split()
    out = tx.command("sflrc sx cfg %s freq=%d %s" % (mode, FREQ_MHZ, " ".join(rest)))
    if any(w in x for x in out for w in ("rror", "bad", "failed")):
        raise ToolError("config refused: %r" % out)
    return tx.command("sflrc sx show")


def capture_one(tx, rx, length):
    line = "sflrc sx sendn 1000 %d 0" % length
    tx.start(line)
    time.sleep(0.08)
    lines = rx.command("sflrc cap %d %d dump" % (CAP_SAMPLES, CAP_MSPS), timeout=30)
    iq = dump_to_iq(lines)
    tx.finish(line, timeout=120)
    return iq


def cmd_cap(a):
    tx, rx = open_boards(a)
    show = configure(tx, a.sx)
    print("\n".join(show))
    iq = capture_one(tx, rx, a.len)
    base = a.out or time.strftime("flrc_%Y%m%d_%H%M%S")
    np.save(base + ".npy", iq.astype(np.complex64))
    with open(base + ".json", "w") as f:
        json.dump({"sx": a.sx, "len": a.len, "show": show[-1] if show else "", "fs": FS, "fif": IF_HZ}, f, indent=1)
    print("%d samples: %s.npy" % (len(iq), base))
    if a.decode:
        print_frames(a, iq)
    return 0


def print_frames(a, iq):
    R = load_ref()
    mode = a.mode or ("gfsk" if a.sx.split()[0] == "gfsk" else "flrc") if hasattr(a, "sx") else a.mode
    crc, length = a.crc, a.length
    if hasattr(a, "sx"):        # what `cap --sx ... --len N` sent
        tok = dict(t.split("=", 1) for t in a.sx.split()[1:] if "=" in t)
        crc = int(tok.get("crc", crc))
        length = a.len or length
        a.header = tok.get("hdr", a.header)
        a.whiten = a.whiten or tok.get("wh") == "1"
    kw = dict(fif=a.fif, header=a.header, crc=crc, length=length)
    if mode == "gfsk":
        frames = R.gfsk_demod(iq, a.fs, a.rate, sync=bytes.fromhex(a.sync or "2dd42dd4"), whiten=a.whiten, **kw)
    else:
        sync = None if a.sync == "off" else int(a.sync or "8c432e8c", 16)
        frames = R.flrc_demod(iq, a.fs, a.rate, sync=sync, **kw)
    if not frames:
        print("no frame")
    for f in frames:
        print("payload %s crc_ok %s header %s sync_err %d cfo %.0f Hz dev %.0f Hz" %
              (f.payload.hex(), f.crc_ok, f.header, f.sync_err, f.cfo_hz, f.dev_hz))
    return 0 if frames else 1


def cmd_decode(a):
    return print_frames(a, read_iq(a.file))


def cmd_bits(a):
    R = load_ref()
    for b in R.slice_bursts(read_iq(a.file), a.fs, a.rate, a.fif):
        print("start %d, %d bits, cfo %.0f Hz, dev %.0f Hz" % (b.start, len(b.bits), b.cfo_hz, b.dev_hz))
        print("".join(map(str, b.bits)))
    return 0


def cmd_toa(a):
    jobs = [l.strip().split("|") for l in open(a.jobs) if l.strip() and not l.startswith("#")]
    tx, rx = open_boards(a)
    res = {}
    for name, cfg, ln in jobs:
        try:
            show = configure(tx, cfg)
        except ToolError as e:
            print(name, e)
            continue
        durs = []
        for c in range(a.caps):
            iq = capture_one(tx, rx, int(ln))
            durs += bursts_us(iq)
            if a.save:
                np.save("raw_%s_%d.npy" % (name, c), iq)
        d = np.array(durs)
        res[name] = dict(cfg=cfg, len=int(ln), show=show[-1], durs=[round(x, 3) for x in durs])
        print("%-14s len=%3s n=%2d med=%8.2f us sd=%.2f" %
              (name, ln, len(d), np.median(d) if len(d) else -1, d.std() if len(d) else -1), flush=True)
    with open(a.jobs + ".json", "w") as f:
        json.dump(res, f, indent=1)
    return 0


def cmd_pack(a):
    """Raw capture to the stored form: mixed to baseband, boxcar decimated, trimmed, int16 I/Q."""
    iq = read_iq(a.raw)
    x = iq * np.exp(-2j * np.pi * a.fif / a.fs * np.arange(len(iq)))
    n = len(x) // a.decimate * a.decimate
    x = x[:n].reshape(-1, a.decimate).mean(axis=1)
    fs = a.fs / a.decimate
    bursts = load_ref().detect_bursts(x, fs / a.rate)
    if not bursts:
        raise ToolError("no burst in %s" % a.raw)
    m = int(a.margin_us * 1e-6 * fs)
    print("bursts (samples): %s" % bursts)
    x = x[max(0, bursts[0][0] - m):bursts[0][1] + m]
    q = np.round(x / np.abs(x).max() * 32000)
    pairs = np.empty(2 * len(q), dtype="<i2")
    pairs[0::2], pairs[1::2] = q.real, q.imag
    np.save(a.out, pairs)
    print("%s: %d samples at %g S/s, %d bytes" % (a.out, len(q), fs, pairs.nbytes))
    return 0


SX_TRANSMITS = re.compile(r"^\s*sflrc\s+sx\s+(send|sendn)\b")


# ----------------------------------------------------------------------------------------------
# Packet error rate of the live receiver (`sflrc rx`) against the SX1280 (`sflrc sx sendn`)
# ----------------------------------------------------------------------------------------------

SX_MAX_DBM = 3  # the rated input of the external power amplifier: never above
SX_DEFAULT_DBM = -18
MAX_N = 1000  # frames of one `sx sendn` call
BATCH = 100  # frames per sendn: under the receiver's queue (CONFIG_APP_RX_FRAMES, 128)
SETTLE_S = 0.5
FLRC_SYNC = "8c432e8c"
GFSK_SYNC = "2dd42dd4"
FLRC_RATES = (260, 325, 520, 650, 1040, 1300)
# The SX1280's GFSK rate and the receiver bandwidth that goes with it (`sx cfg gfsk rate=`).
GFSK_SX_RATES = {125: "125_300", 250: "250_600", 400: "400_600", 500: "500_600", 800: "800_1200",
                 1000: "1000_1200", 1600: "1600_2400", 2000: "2000_2400"}
FRAME_LINE = re.compile(r"^FRAME\s+n=(\d+)\s+len=(\d+)\s+crc=(ok|bad|none)\s+rssi_cdb=(-?\d+)"
                        r"\s+cfo_hz=(-?\d+)\s+ppm=(-?\d+)\s+slot=(\d+)\s+serr=(\d+)\s+chk=([0-9a-fA-F]{8})"
                        r"\s+data=([0-9a-fA-F]*)(?:\s+smask=([0-9a-fA-F]+))?$")
S3_CR = {"1/1": "1", "3/4": "3/4", "1/2": "1/2"}  # the SX1280 spelling to the S3 shell
PER_COLUMNS = ["mode", "rate_kbps", "cr", "bt", "h", "white", "hdr", "len", "sent", "ok", "crc_bad", "missing",
               "per", "rssi_cdb", "cfo_hz", "ppm", "cyc_per_sample", "rt_pct", "gaps", "ring_full",
               "q_drop", "status"]


def parse_rx_frames(lines):
    """The `sflrc rx frames` lines: a dict per FRAME line (n, len, crc 'ok'|'bad'|'none', rssi_cdb,
    cfo_hz, ppm, slot, serr, chk (int), head (bytes, the first 16 payload bytes)); others are skipped."""
    out = []
    for line in lines:
        m = FRAME_LINE.match(line.strip())
        if m and len(m.group(10)) % 2 == 0:
            n, ln, crc, rssi, cfo, ppm, slot, serr = m.groups()[:8]
            out.append({"n": int(n), "len": int(ln), "crc": crc, "rssi_cdb": int(rssi), "cfo_hz": int(cfo),
                        "ppm": int(ppm), "slot": int(slot), "serr": int(serr), "chk": int(m.group(9), 16),
                        "head": bytes.fromhex(m.group(10))})
    return out


def seq_payload(seq, length):
    """The payload `sflrc sx sendn` sends: a big endian sequence number, then byte i = i."""
    return bytes([seq >> 8 & 0xFF, seq & 0xFF]) + bytes(k & 0xFF for k in range(2, length))


def frame_key(length, payload):
    """What a received frame shows of its payload: its length, the CRC-32 and the first 16 bytes."""
    return (length, zlib.crc32(payload) & 0xFFFFFFFF, bytes(payload[:16]))


def count_frames(frames, sent):
    """(good, crc_bad) of one sendn run of `sent` frames: good are the frames with a good CRC whose
    length, checksum and head are those of the counting payload of their (new) sequence number."""
    shown = [{"crc": f["crc"] == "ok", "len": f["len"], "payload": (f["len"], f["chk"], f["head"])}
             for f in frames]
    good, _ = capture.count_ok(shown, sent, lambda p: int.from_bytes(p[2][:2], "big"),
                               lambda seq, length: frame_key(length, seq_payload(seq, length)))
    return len(good), sum(1 for f in frames if f["crc"] == "bad")


def sx_cfg_line(c, freq_mhz=FREQ_MHZ):
    """`sflrc sx cfg ...` of a configuration dict (mode, rate_kbps, bt, h, white, hdr, len)."""
    if c["mode"] == "flrc":
        line = "sflrc sx cfg flrc freq=%d rate=%d cr=%s pre=16 bt=%s sync=%s hdr=%s crc=1 len=%d" % (
            freq_mhz, c["rate_kbps"], c.get("cr", "1/1"), c["bt"], FLRC_SYNC, c["hdr"], c["len"])
    else:
        if c["rate_kbps"] not in GFSK_SX_RATES:
            raise ToolError("gfsk rate: one of %s kb/s" % " ".join(map(str, GFSK_SX_RATES)))
        line = "sflrc sx cfg gfsk freq=%d rate=%s mi=%s bt=%s pre=16 sync=%s hdr=%s crc=2 len=%d wh=%d" % (
            freq_mhz, GFSK_SX_RATES[c["rate_kbps"]], c["h"], c["bt"], GFSK_SYNC, c["hdr"], c["len"],
            1 if c["white"] else 0)
    return line


def rx_start_line(c, a):
    """`sflrc rx start ...` of a configuration dict."""
    bt = a.rx_bt
    if c["mode"] == "flrc":
        line = "sflrc rx start flrc %d %s sync=%s" % (c["rate_kbps"], bt, FLRC_SYNC)
    else:
        line = "sflrc rx start gfsk %d %s %s%s sync=%s" % (c["rate_kbps"], c["h"], bt,
                                                          " white" if c["white"] else "", GFSK_SYNC)
    if c["hdr"] == "fixed":
        line += " len=%d" % c["len"]
    else:
        line += " hdr=var"
    if c.get("cr", "1/1") != "1/1":
        line += " cr=%s" % S3_CR[c["cr"]]
    if a.fs:
        line += " fs=%d" % a.fs
    line += " inv=%d" % (1 if a.inv else 0)
    if a.rx_opts:
        line += " " + a.rx_opts
    return line


def sx_power_dbm(show):
    """power_dbm of the `sflrc sx show` lines, None when it is not there."""
    return shell.parse_kv(show, "sx:").get("power_dbm")


def check_power(show, limit):
    """Refuse a SX1280 that sends above `limit` dBm (never above SX_MAX_DBM): the power is built into
    its firmware (CONFIG_APP_SX_POWER_DBM), the host can only check it."""
    if limit > SX_MAX_DBM:
        raise ToolError("--power %d: never above %+d dBm" % (limit, SX_MAX_DBM))
    dbm = sx_power_dbm(show)
    if dbm is None:
        raise ToolError("the SX1280 shows no power_dbm: not ready? %r" % show)
    if dbm > limit:
        raise ToolError("the SX1280 sends at %+d dBm, above --power %+d" % (dbm, limit))
    return dbm


def airtime_ms(c):
    """A generous airtime of one frame: payload, CRC, header, sync and preamble bytes at the rate."""
    return (c["len"] + 16) * 8.0 / c["rate_kbps"]


def per_row(c, sent, ok, crc_bad, frames, stats, status="ok"):
    """The result of one configuration."""
    def mean(key):
        return capture.mean([f[key] for f in frames if f["crc"] == "ok"])
    return {"mode": c["mode"], "rate_kbps": c["rate_kbps"], "cr": c.get("cr", "1/1"), "bt": c["bt"],
            "h": c["h"] if c["mode"] == "gfsk" else None, "white": int(c["white"]) if c["mode"] == "gfsk" else None,
            "hdr": c["hdr"], "len": c["len"], "sent": sent, "ok": ok, "crc_bad": crc_bad,
            "missing": sent - ok - crc_bad, "per": capture.per(ok, sent), "rssi_cdb": mean("rssi_cdb"),
            "cfo_hz": mean("cfo_hz"), "ppm": mean("ppm"),
            "cyc_per_sample": stats.get("cyc_per_sample_x100", 0) / 100.0,
            "rt_pct": stats.get("rt_pct_x10", 0) / 10.0, "gaps": stats.get("gaps"),
            "ring_full": stats.get("ring_full"), "q_drop": stats.get("q_drop"), "status": status}


def format_row(r, header=False):
    def num(v, spec):
        return "-" if v is None else spec % v
    if header:
        return "%-4s %6s %4s %4s %5s %5s %4s %5s %5s %7s %6s %7s %8s %6s %8s %5s %s" % (
            "mode", "kb/s", "bt", "h", "white", "hdr", "len", "sent", "ok", "CRCbad", "PER", "rssi_dB",
            "cfo_Hz", "ppm", "cyc/smp", "%RT", "status")
    return "%-4s %6d %4s %4s %5s %5s %4d %5d %5d %7d %5.1f%% %7s %8s %6s %8.1f %5.1f %s" % (
        r["mode"], r["rate_kbps"], r["bt"], r["h"] if r["h"] is not None else "-",
        r["white"] if r["white"] is not None else "-", r["hdr"], r["len"], r["sent"], r["ok"], r["crc_bad"],
        100.0 * r["per"], num(None if r["rssi_cdb"] is None else r["rssi_cdb"] / 100.0, "%.1f"), num(r["cfo_hz"], "%.0f"),
        num(r["ppm"], "%.1f"), r["cyc_per_sample"], r["rt_pct"], r["status"])


def per_matrix():
    """The configurations of --matrix: FLRC six rates x BT 0.5/1.0 x fixed/variable header x 6/64/117
    bytes, GFSK 250/1000/2000 kb/s x h 0.5/1.0 x whitening off/on (variable header, 64 bytes)."""
    out = []
    for rate in FLRC_RATES:
        for bt in ("0.5", "1.0"):
            for hdr in ("fixed", "var"):
                for ln in (6, 64, 117):
                    out.append({"mode": "flrc", "rate_kbps": rate, "bt": bt, "h": None, "white": False,
                                "hdr": hdr, "len": ln})
    for rate in (250, 1000, 2000):
        for h in ("0.5", "1.0"):
            for white in (False, True):
                out.append({"mode": "gfsk", "rate_kbps": rate, "bt": "0.5", "h": h, "white": white,
                            "hdr": "var", "len": 64})
    return out


def per_one(tx, rx, a, c, log=print):
    """One configuration: configure both sides, send `a.n` frames in batches, count. Returns the row."""
    show = tx.command(sx_cfg_line(c))
    if any(w in x for x in show for w in ("rror", "bad ", "failed", "refused")):
        raise ToolError("the SX1280 refused the configuration: %r" % show)
    show = tx.command("sflrc sx show")
    check_power(show, a.power)
    tx.verified = True
    rx.command("sflrc rx stop")
    start = rx.command(rx_start_line(c, a), timeout=15)
    if not any(x.startswith("rx: running") for x in start):
        return per_row(c, 0, 0, 0, [], {}, "rx refused: " + " ".join(start)[:60])
    time.sleep(SETTLE_S)
    frames_all, sent, ok, crc_bad = [], 0, 0, 0
    try:
        while sent < a.n:
            batch = min(BATCH, a.n - sent)
            rx.command("sflrc rx frames clear")
            out = tx.command("sflrc sx sendn %d %d %d" % (batch, c["len"], a.gap),
                             timeout=batch * (a.gap + airtime_ms(c) + 100) / 1000.0 + 20)
            if not any(" ret=0" in ln for ln in out):
                raise ToolError("the send failed: " + " | ".join(out))
            time.sleep(a.gap / 1000.0 + 0.2)
            frames = parse_rx_frames(rx.command("sflrc rx frames", timeout=20))
            good, bad = count_frames(frames, batch)
            frames_all += frames
            sent, ok, crc_bad = sent + batch, ok + good, crc_bad + bad
        stats = shell.parse_kv(rx.command("sflrc rx stats"), "stats:")
    finally:
        rx.command("sflrc rx stop")
    return per_row(c, sent, ok, crc_bad, frames_all, stats)


def open_per_boards(a):
    sw = shell.open_serial_quiet(a.switch_port or port_of(SWITCH_SERIAL))
    try:
        print("switch", rfswitch.select_switch(sw, "lora", 6, (5, 6), 5))
    finally:
        sw.close()
    tx = shell.open_shell(a.tx_port or port_of(TX_SERIAL), root="sflrc", transmits=SX_TRANSMITS)
    rx = shell.open_shell(a.rx_port or port_of(RX_SERIAL))
    print("\n".join(rx.command("sflrc tune %d %d" % (FREQ_MHZ, a.gain))))
    return tx, rx


def cmd_per(a):
    if not 1 <= a.n <= MAX_N:
        raise ToolError("--n: 1 to %d frames" % MAX_N)
    if a.matrix:
        configs = per_matrix()
    else:
        configs = [{"mode": a.mode, "rate_kbps": a.rate, "bt": a.bt, "h": a.h, "white": a.white,
                    "hdr": a.hdr, "len": a.len, "cr": a.cr}]
    if a.power > SX_MAX_DBM:
        raise ToolError("--power %d: never above %+d dBm" % (a.power, SX_MAX_DBM))
    tx, rx = open_per_boards(a)
    print(format_row(None, header=True))
    rows = []
    for c in configs:
        row = per_one(tx, rx, a, c)
        rows.append(row)
        print(format_row(row), flush=True)
    path = a.csv or (time.strftime("flrc_per_%Y%m%d_%H%M%S.csv") if a.matrix else None)
    if path:
        capture.write_csv(path, rows, PER_COLUMNS)
        print("wrote %s" % path)
    return 0


def per_args(p):
    p.add_argument("--mode", choices=("flrc", "gfsk"), default="flrc")
    p.add_argument("--rate", type=int, default=260, help="kb/s (flrc: %s)" % " ".join(map(str, FLRC_RATES)))
    p.add_argument("--bt", default="0.5", choices=("off", "0.5", "1.0"), help="the SX1280's BT")
    p.add_argument("--h", default="0.5", help="gfsk modulation index")
    p.add_argument("--white", action="store_true", help="gfsk whitening")
    p.add_argument("--cr", default="1/1", choices=tuple(S3_CR), help="FLRC coding rate (1/1 uncoded)")
    p.add_argument("--hdr", default="var", choices=("var", "fixed"))
    p.add_argument("--len", type=int, default=64, help="payload bytes (2 to 255)")
    p.add_argument("--n", type=int, default=100, help="frames per configuration, at most %d" % MAX_N)
    p.add_argument("--gap", type=int, default=30, help="ms between frames")
    p.add_argument("--power", type=int, default=SX_DEFAULT_DBM,
                   help="the SX1280 power in dBm that is allowed (default %d, never above %d): the "
                        "firmware sets it, the tool refuses a board that sends more" % (SX_DEFAULT_DBM, SX_MAX_DBM))
    p.add_argument("--gain", type=int, default=RX_GAIN, help="`sflrc tune` gain")
    p.add_argument("--rx-bt", default="auto", help="the receiver's filter BT (default auto)")
    p.add_argument("--fs", type=int, choices=(2, 4), help="the receiver's sample rate in MS/s")
    p.add_argument("--inv", action="store_true", help="receiver: inverted IQ")
    p.add_argument("--rx-opts", help="more `sflrc rx start` options")
    p.add_argument("--matrix", action="store_true",
                   help="FLRC 6 rates x BT x header x 6/64/117 B, GFSK 0.25/1/2 Mb/s x h x whitening")
    p.add_argument("--csv", help="write the rows here (--matrix: flrc_per_DATE.csv)")



# ----------------------------------------------------------------------------------------------
# Packet error rate of the SX1280 receiving (`sflrc sx rxn`) the S3 transmitter (`sflrc tx sendn`)
# ----------------------------------------------------------------------------------------------

TX_TRANSMITS = re.compile(r"^\s*sflrc\s+tx\s+(send|sendn|dac)\b")
TXN_LINE = re.compile(r"^TXN\s+sent=(\d+)\s+of\s+(\d+)\s+len=(\d+)\s+late_or_dropped=(\d+)\s+ret=(-?\d+)$")
SXRXN_LINE = re.compile(r"^SXRXN\s+n=(\d+)\s+ok=(\d+)\s+crc_bad=(\d+)\s+hdr_err=(\d+)\s+wrong=(\d+)\s+dup=(\d+)"
                        r"\s+rssi_dbm=(-?\d+)\s+noise=(\d+)\s+timeout=(\d+)\s+ret=(-?\d+)$")

TXPER_COLUMNS = ["mode", "rate_kbps", "cr", "bt", "h", "white", "hdr", "len", "sent", "ok", "crc_bad", "missing",
                 "per", "hdr_err", "wrong", "dup", "noise", "late", "rssi_dbm", "status"]
SXRXN_IDLE_MS = 1000  # the SX1280 gives up after this long without a frame
SXRXN_FIRST_MS = 15000  # ... and before the first one, which waits for the S3's radio and stream to start
TX_BT_Q8 = {"off": 0, "0.5": 128, "1.0": 256}  # the transmit filter of `sflrc tx show` (bt * 256)
TX_PRE_BITS = 16
GFSK_H_Q12 = {"0.5": 2048, "1.0": 4096}  # the modulation index of `sflrc tx show` (h * 4096)
TX_CRC = {"flrc": 1, "gfsk": 2}


def parse_txn(lines):
    """The `TXN` line of `sflrc tx sendn` as a dict (sent, count, len, late, ret), None when absent."""
    for ln in lines:
        m = TXN_LINE.match(ln)
        if m:
            return dict(zip(("sent", "count", "len", "late", "ret"), map(int, m.groups())))
    return None


def parse_sxrxn(lines):
    """The `SXRXN` line of `sflrc sx rxn` as a dict, None when absent."""
    keys = ("n", "ok", "crc_bad", "hdr_err", "wrong", "dup", "rssi_dbm", "noise", "timeout", "ret")
    for ln in lines:
        m = SXRXN_LINE.match(ln)
        if m:
            return dict(zip(keys, map(int, m.groups())))
    return None


def tx_cfg_line(c, freq_mhz=FREQ_MHZ):
    """`sflrc tx cfg ...` of a configuration dict: the same signal as sx_cfg_line (sync, header, CRC)."""
    if c["mode"] == "flrc":
        head = "sflrc tx cfg flrc %d %s" % (c["rate_kbps"], c["bt"])
        sync = FLRC_SYNC
    else:
        head = "sflrc tx cfg gfsk %d %s %s%s" % (c["rate_kbps"], c["h"], c["bt"], " white" if c["white"] else "")
        sync = GFSK_SYNC
    if c.get("cr", "1/1") != "1/1":
        head += " cr=%s" % S3_CR[c["cr"]]
    line = "%s sync=%s hdr=%s crc=%d pre=%d freq=%d" % (head, sync, c["hdr"], TX_CRC[c["mode"]], TX_PRE_BITS,
                                                      freq_mhz)
    return line + (" len=%d" % c["len"] if c["hdr"] == "fixed" else "")


def tx_readback_matches(show, c):
    """True when the `sflrc tx show` lines are the configuration c (a refused `tx cfg` keeps the old one)."""
    kv = shell.parse_kv(show, "tx:")
    want_h = GFSK_H_Q12.get(c["h"], 0) if c["mode"] == "gfsk" else 0
    fixed = c["hdr"] == "fixed"
    sync = int(FLRC_SYNC if c["mode"] == "flrc" else GFSK_SYNC, 16)
    return (kv.get("mode") == c["mode"] and kv.get("rate_hz") == c["rate_kbps"] * 1000 and
            kv.get("h_q12") == want_h and kv.get("bt_q8") == TX_BT_Q8[c["bt"]] and
            kv.get("hdr") == (0 if fixed else 1) and (not fixed or kv.get("len") == c["len"]) and
            kv.get("crc") == TX_CRC[c["mode"]] and kv.get("pre") == TX_PRE_BITS and
            kv.get("sync") == sync and kv.get("sync_len") == len(FLRC_SYNC) // 2 and
            kv.get("white") == (1 if c["white"] else 0) and kv.get("valid") == 1)


def txper_matrix():
    """per_matrix() plus FLRC without the transmit filter (bt off): the S3 sends all of BT off/0.5/1.0."""
    extra = [{"mode": "flrc", "rate_kbps": r, "bt": "off", "h": None, "white": False, "hdr": "var", "len": 64}
             for r in FLRC_RATES]
    return per_matrix() + extra


def txper_status(txn, rx):
    """"ok", or what went wrong with a run, joined by "+": a transmit or receive error, no frame at all, TX
    underruns (late), nothing of the TX arrived before the receiver gave up (timeout). Lost frames are not a
    status: the receiver idles out after the last frame, the missing and per columns show them."""
    problems = []
    if txn["ret"] != 0 or rx["ret"] != 0:
        problems.append("tx ret=%d sx ret=%d" % (txn["ret"], rx["ret"]))
    if rx["ok"] + rx["crc_bad"] + rx["hdr_err"] + rx["wrong"] + rx["dup"] == 0:
        problems.append("no frames")
    if txn["late"] != 0:
        problems.append("late")
    if rx["timeout"] == 1 and rx["ok"] + rx["crc_bad"] == 0:
        problems.append("timeout")
    return "+".join(problems) or "ok"


def txper_row(c, txn, rx, status="ok"):
    """The result of one configuration: txn from parse_txn (None: nothing was sent), rx from parse_sxrxn."""
    sent = txn["sent"] if txn else 0
    rx = rx or {"ok": 0, "crc_bad": 0, "hdr_err": 0, "wrong": 0, "dup": 0, "noise": 0, "rssi_dbm": None}
    return {"mode": c["mode"], "rate_kbps": c["rate_kbps"], "cr": c.get("cr", "1/1"), "bt": c["bt"],
            "h": c["h"] if c["mode"] == "gfsk" else None, "white": int(c["white"]) if c["mode"] == "gfsk" else None,
            "hdr": c["hdr"], "len": c["len"], "sent": sent, "ok": rx["ok"], "crc_bad": rx["crc_bad"],
            "missing": max(0, sent - rx["ok"] - rx["crc_bad"]), "per": capture.per(rx["ok"], sent),
            "hdr_err": rx["hdr_err"], "wrong": rx["wrong"], "dup": rx["dup"], "noise": rx["noise"],
            "late": txn["late"] if txn else 0, "rssi_dbm": rx["rssi_dbm"] if rx["ok"] else None,
            "status": status}


def format_txper_row(r, header=False):
    if header:
        return "%-4s %6s %4s %4s %5s %5s %4s %5s %5s %7s %5s %6s %4s %7s %s" % (
            "mode", "kb/s", "bt", "h", "white", "hdr", "len", "sent", "ok", "CRCbad", "noise", "PER", "late", "rssi_dBm",
            "status")
    return "%-4s %6d %4s %4s %5s %5s %4d %5d %5d %7d %5d %5.1f%% %4d %7s %s" % (
        r["mode"], r["rate_kbps"], r["bt"], r["h"] if r["h"] is not None else "-",
        r["white"] if r["white"] is not None else "-", r["hdr"], r["len"], r["sent"], r["ok"], r["crc_bad"],
        r["noise"], 100.0 * r["per"], r["late"], "-" if r["rssi_dbm"] is None else r["rssi_dbm"], r["status"])


def txper_one(tx, sx, a, c, log=print):
    """One configuration: the S3 (tx) and the SX1280 (sx) are set to the same signal, the S3 sends `a.n`
    frames and the SX1280 counts them. Returns the row; a configuration the S3 refuses gets its reason."""
    cfg_out = tx.command(tx_cfg_line(c))
    if not tx_readback_matches(tx.command("sflrc tx show"), c):
        return txper_row(c, None, None, "cfgfail: " + " ".join(cfg_out)[:80])
    tx.verified = True
    out = sx.command(sx_cfg_line(c))
    if any(w in x for x in out for w in ("rror", "bad ", "failed", "refused")):
        raise ToolError("the SX1280 refused the configuration: %r" % out)
    sx.command("sflrc sx show")
    line = "sflrc sx rxn %d %d %d %d" % (a.n, SXRXN_IDLE_MS, c["len"], SXRXN_FIRST_MS)
    sx.start(line)
    time.sleep(SETTLE_S)
    send_s = a.n * (a.gap + airtime_ms(c) + 20) / 1000.0
    try:
        sent = tx.command("sflrc tx sendn %d %d %d" % (a.n, a.gap, c["len"]), timeout=send_s + 20)
    finally:
        got = sx.finish(line, timeout=SXRXN_FIRST_MS / 1000.0 + 10)
    txn, rxn = parse_txn(sent), parse_sxrxn(got)
    if txn is None or rxn is None:
        raise ToolError("no result line: tx %r, sx %r" % (sent, got))
    return txper_row(c, txn, rxn, txper_status(txn, rxn))


def open_txper_boards(a):
    """(tx, sx): the S3 transmitter on the DevKitC and the SX1280 receiver on the T3-S3."""
    sw = shell.open_serial_quiet(a.switch_port or port_of(SWITCH_SERIAL))
    try:
        print("switch", rfswitch.select_switch(sw, "lora", 6, (5, 6), 5))
    finally:
        sw.close()
    tx = shell.open_shell(a.rx_port or port_of(RX_SERIAL), root="sflrc", transmits=TX_TRANSMITS)
    sx = shell.open_shell(a.tx_port or port_of(TX_SERIAL), root="sflrc")
    return tx, sx


def cmd_txper(a):
    if not 1 <= a.n <= MAX_N:
        raise ToolError("--n: 1 to %d frames" % MAX_N)
    if a.matrix:
        configs = txper_matrix()
    else:
        configs = [{"mode": a.mode, "rate_kbps": a.rate, "bt": a.bt, "h": a.h, "white": a.white,
                    "hdr": a.hdr, "len": a.len, "cr": a.cr}]
    for c in configs:
        if not 3 <= c["len"] <= 255:
            raise ToolError("--len: 3 to 255 bytes")
    tx, sx = open_txper_boards(a)
    print(format_txper_row(None, header=True))
    rows = []
    for c in configs:
        row = txper_one(tx, sx, a, c)
        rows.append(row)
        print(format_txper_row(row), flush=True)
    path = a.csv or (time.strftime("flrc_txper_%Y%m%d_%H%M%S.csv") if a.matrix else None)
    if path:
        capture.write_csv(path, rows, TXPER_COLUMNS)
        print("wrote %s" % path)
    return 0


def txper_args(p):
    p.add_argument("--mode", choices=("flrc", "gfsk"), default="flrc")
    p.add_argument("--rate", type=int, default=260, help="kb/s (flrc: %s)" % " ".join(map(str, FLRC_RATES)))
    p.add_argument("--bt", default="0.5", choices=("off", "0.5", "1.0"), help="the BT of both sides")
    p.add_argument("--h", default="0.5", choices=("0.5", "1.0"), help="gfsk modulation index")
    p.add_argument("--white", action="store_true", help="gfsk whitening")
    p.add_argument("--cr", default="1/1", choices=tuple(S3_CR), help="FLRC coding rate (1/1 uncoded)")
    p.add_argument("--hdr", default="var", choices=("var", "fixed"))
    p.add_argument("--len", type=int, default=64, help="payload bytes (3 to 255)")
    p.add_argument("--n", type=int, default=100, help="frames per configuration, at most %d" % MAX_N)
    p.add_argument("--gap", type=int, default=30, help="ms between frames")
    p.add_argument("--matrix", action="store_true",
                   help="FLRC 6 rates x BT x header x 6/64/117 B, GFSK 0.25/1/2 Mb/s x h x whitening")
    p.add_argument("--csv", help="write the rows here (--matrix: flrc_txper_DATE.csv)")


def build_parser():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--tx-port")
    ap.add_argument("--rx-port")
    ap.add_argument("--switch-port")
    sub = ap.add_subparsers(dest="cmd", required=True)

    def dec_args(p):
        p.add_argument("--mode", choices=("flrc", "gfsk"))
        p.add_argument("--rate", type=float, default=260e3)
        p.add_argument("--fs", type=float, default=FS)
        p.add_argument("--fif", type=float, default=IF_HZ)
        p.add_argument("--sync", help="hex sync word (flrc: 8 digits or 'off')")
        p.add_argument("--header", default="fixed", choices=("fixed", "var"))
        p.add_argument("--crc", type=int, default=1, help="CRC code (default 1: what `cap` sends)")
        p.add_argument("--length", type=int, default=6)
        p.add_argument("--whiten", action="store_true")

    c = sub.add_parser("cap")
    c.add_argument("--sx", default="flrc rate=260 cr=1/1 pre=16 bt=off hdr=fixed crc=1 len=6",
                   help="the `sflrc sx cfg` mode and arguments (freq is added)")
    c.add_argument("--len", type=int, default=6)
    c.add_argument("--out")
    c.add_argument("--decode", action="store_true")
    dec_args(c)
    d = sub.add_parser("decode")
    d.add_argument("file")
    dec_args(d)
    b = sub.add_parser("bits")
    b.add_argument("file")
    b.add_argument("--rate", type=float, default=260e3)
    b.add_argument("--fs", type=float, default=FS)
    b.add_argument("--fif", type=float, default=IF_HZ)
    t = sub.add_parser("toa")
    t.add_argument("jobs")
    t.add_argument("--caps", type=int, default=5)
    t.add_argument("--save", action="store_true", help="keep each raw capture as raw_NAME_K.npy")
    k = sub.add_parser("pack")
    k.add_argument("raw")
    k.add_argument("out")
    k.add_argument("--fs", type=float, default=FS)
    k.add_argument("--fif", type=float, default=IF_HZ)
    k.add_argument("--rate", type=float, default=260e3)
    k.add_argument("--decimate", type=int, default=4)
    k.add_argument("--margin-us", type=float, default=50.0)
    pr = sub.add_parser("per", help="packet error rate of the live receiver")
    per_args(pr)
    tp = sub.add_parser("txper", help="packet error rate of the S3 transmitter, received by the SX1280")
    txper_args(tp)
    return ap


def main(argv=None):
    a = build_parser().parse_args(argv)
    try:
        return {"cap": cmd_cap, "decode": cmd_decode, "bits": cmd_bits, "toa": cmd_toa,
                "pack": cmd_pack, "per": cmd_per, "txper": cmd_txper}[a.cmd](a)
    except ToolError as e:
        print("flrc_cap: %s" % e, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
