#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Drive the flrc app over its CDC-ACM shell: send a packet from the SX1280, record it, decode it.

  flrc_cap.py cap [--sx MODE ARGS..] [--len N] [--out BASE] [--decode ...]
  flrc_cap.py decode FILE [--mode flrc|gfsk] [--rate BPS] [--fs HZ] [--fif HZ] [--sync HEX]
                          [--header fixed|var] [--crc N] [--length N] [--whiten]
  flrc_cap.py toa JOBS [--caps N]
  flrc_cap.py bits FILE [--rate BPS] [--fs HZ] [--fif HZ]
  flrc_cap.py pack RAW OUT [--rate BPS] [--decimate N] [--margin-us US]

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
"""

import argparse
import glob
import importlib.util
import json
import os
import sys
import time

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "..", "scripts"))
from zsdr_host import rfswitch, shell  # noqa: E402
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
    return ap


def main(argv=None):
    a = build_parser().parse_args(argv)
    try:
        return {"cap": cmd_cap, "decode": cmd_decode, "bits": cmd_bits, "toa": cmd_toa,
                "pack": cmd_pack}[a.cmd](a)
    except ToolError as e:
        print("flrc_cap: %s" % e, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
