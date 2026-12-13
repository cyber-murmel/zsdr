#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Test vectors of tests/unit/flrc_tx (lib/flrc/flrc_tx.c), from the reference flrc_ref.py.

  flrc_tx_vectors.py [OUT.h]     written to tests/unit/flrc_tx/src/tx_vectors.h

Bits: the on-air bit sequence of whole frames (flrc_ref.flrc_frame_bits + msk_precode, or
gfsk_frame_bits); the C framers must match bit for bit.

IQ: the C modulator (lib/gfsk/gfsk_modx.c) is not a twin of flrc_ref.cpfsk_mod: it evaluates the
phase at the exact sample times t = s Rb / Fs - pad (symbols; pad carrier symbols of lead, one
without a ramp), with a Gaussian frequency pulse truncated to three symbols and renormalised,
and a cosine table of 4096 entries, while cpfsk_mod rounds the symbol edges to samples and
integrates the frequency at sample midpoints. So the IQ reference here is `model_iq`, an exact
float evaluation of the header comment's model; it is checked against cpfsk_mod (integer samples
per symbol: rectangular pulse within 0.01 rad, Gaussian within 0.05 rad after removing the constant that
cpfsk_mod's lost precursor of the first bit leaves, printed) and the test
compares the C output with it within the tolerance stated in main.c (a few 1e-3 of the amplitude).
"""
import math
import os
import random
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import flrc_ref as R  # noqa: E402  pylint: disable=wrong-import-position

OUT = os.path.join(HERE, "..", "..", "..", "tests", "unit", "flrc_tx", "src", "tx_vectors.h")

# mode, rate, h, pre, sync, header, crc, whiten, payload length
FRAMES = [
    (0, 1300000, 0.5, 16, "8c432e8c", "fixed", 0, False, 6),
    (0, 1040000, 0.5, 16, "8c432e8c", "var", 1, False, 20),
    (0, 650000, 0.5, 8, "8c432e8c", "var", 2, False, 64),
    (0, 520000, 0.5, 32, "0f0f0f0f", "fixed", 3, False, 117),
    (0, 325000, 0.5, 24, "12345678", "var", 3, False, 127),
    (0, 260000, 0.5, 12, None, "var", 2, False, 10),
    (1, 250000, 0.5, 16, "2dd42dd4", "fixed", 0, False, 6),
    (1, 1000000, 0.5, 16, "2dd42dd4", "var", 1, True, 20),
    (1, 2000000, 1.0, 8, "2dd42d", "var", 2, True, 64),
    (1, 1000000, 1.0, 16, "2dd42dd4a5", "fixed", 2, False, 117),
    (1, 500000, 0.75, 4, "d391", "var", 0, True, 255),
    (1, 2000000, 0.5, 32, "55", "var", 2, False, 6),
]
# IQ cases: frame index, out_hz, bt (0: off), if_hz, ramp samples, amp. The first frames are short.
IQ = [
    (0, 4000000, 0.0, 0, 0, 16000),
    (0, 4000000, 0.5, 0, 0, 16000),
    (0, 4000000, 1.0, 120000, 0, 12000),
    (5, 4000000, 0.5, 0, 0, 16000),
    (6, 4000000, 0.0, 0, 0, 16000),
    (6, 5000000, 0.5, -50000, 8, 16000),
    (11, 8000000, 0.5, 0, 0, 16000),
    (11, 5000000, 1.0, 0, 0, 16000),
    (7, 4000000, 0.5, 0, 0, 16000),
]


def payload_of(i, n):
    rnd = random.Random(1000 + i)
    return bytes(rnd.getrandbits(8) for _ in range(n))


def frame_bits(fr, p):
    mode, _rate, _h, pre, sync, header, crc, whiten, _n = fr
    if mode == 0:
        sy = None if sync is None else int(sync, 16)
        return R.msk_precode(R.flrc_frame_bits(p, pre, sy, header, crc))
    return R.gfsk_frame_bits(p, pre, bytes.fromhex(sync), header, crc, whiten)


def phase_pulse(x, bt):
    """q(x) of gfsk_modx.c: 0 at x = -1 (or 0 for the rectangle), 1 at x = 2 (1)."""
    x = np.asarray(x, float)
    if not bt:
        return np.clip(x, 0.0, 1.0)
    sig = math.sqrt(math.log(2)) / (2 * math.pi * bt)

    def cdf(v):
        return 0.5 * np.array([math.erfc(-t / math.sqrt(2)) for t in np.ravel(v)]).reshape(np.shape(v))

    def cint(level):
        z = level / sig
        return level * cdf(z) + sig * np.exp(-0.5 * z * z) / math.sqrt(2 * math.pi)

    def raw(c):
        return cint(c + 0.5) - cint(c - 0.5)

    lo, hi = raw(-1.5), raw(1.5)
    q = (raw(np.clip(x, -1.0, 2.0) - 0.5) - lo) / (hi - lo)
    return q


def model_iq(bits, fs, rate, h, bt, if_hz, ramp, amp):
    """Complex samples (rounded to int16 I/Q) of the modulator model of gfsk_modx.h."""
    n = len(bits)
    pad = max(1, -(-ramp * rate // fs))
    total = -(-((n + 2 * pad) * fs) // rate)
    b = 2.0 * np.asarray(bits, float) - 1.0
    s = np.arange(total)
    t = s * rate / fs - pad                      # in symbols, the bit j spans [j, j + 1)
    ph = np.zeros(total)
    for j in range(n):
        ph += b[j] * phase_pulse(t - j, bt)
    ph = math.pi * h * ph + 2 * math.pi * if_hz * s / fs
    w = np.full(total, float(amp))
    if ramp:
        r = min(ramp, total // 2)
        i = np.arange(r)
        wr = 0.5 * (1 - np.cos(np.pi * i / r))
        w[:r] *= wr
        w[total - r:] *= wr[::-1]
    return np.round(w * np.exp(1j * ph)), ph


def crosscheck():
    """Phase difference of model_iq and flrc_ref.cpfsk_mod (integer samples per symbol)."""
    out = []
    # frame 0 (1.3 Mb/s) needs a common multiple: 52 MS/s is 40 samples per symbol, compared at every 13th
    for fi, fs, bt, _if, _ramp, _amp in ((0, 52000000, 0.0, 0, 0, 1), (0, 52000000, 0.5, 0, 0, 1),
                                         (6, 4000000, 0.0, 0, 0, 1), (6, 4000000, 0.5, 0, 0, 1),
                                         (11, 8000000, 0.5, 0, 0, 1)):
        fr = FRAMES[fi]
        bits = frame_bits(fr, payload_of(fi, fr[8]))
        sps = fs // fr[1]
        assert sps * fr[1] == fs, "frame %d: %d Hz is not an integer multiple of the bit rate" % (fi, fs)
        _m, ph = model_iq(bits, fs, fr[1], fr[2], bt, 0, 0, 1)
        ref = R.cpfsk_mod(bits, fs, fr[1], fr[2], bt or None, guard_us=0)
        k = fs // fr[1]                          # one symbol of lead
        rp = np.unwrap(np.angle(ref))
        mp = ph[k:k + len(rp)]
        n = min(len(rp), len(mp)) - 2 * k        # the Gaussian tail of the last bits differs
        d = rp[:n] - mp[:n]
        if fs == 52000000:
            d = d[::13]                          # 4 MS/s of a 52 MS/s comparison
        if bt:                                   # cpfsk_mod drops the pulse's part before sample 0
            d = d - np.median(d)
        err = np.max(np.abs(np.angle(np.exp(1j * d))))
        out.append((fi, fs, bt, err))
        lim = 0.05 if bt else 0.01
        assert err < lim, "model vs cpfsk_mod: frame %d bt %g: %g rad" % (fi, bt, err)
    return out


def arr(name, vals, ctype="uint8_t", fmt="0x%02x", per=12):
    s = "static const %s %s[] = {\n" % (ctype, name)
    for i in range(0, len(vals), per):
        s += "\t" + ", ".join(fmt % v for v in vals[i:i + per]) + ",\n"
    return s + "};\n\n"


def main(argv):
    out = ["/* SPDX-License-Identifier: GPL-3.0-or-later */\n"
           "/* Generated by apps/flrc/tools/flrc_tx_vectors.py from flrc_ref.py: do not edit. */\n\n"]
    pay, bits = [], []
    for i, fr in enumerate(FRAMES):
        p = payload_of(i, fr[8])
        bb = frame_bits(fr, p)
        pay += list(p)
        bits += list(R.bits_bytes(np.concatenate([bb, np.zeros(-len(bb) % 8, np.uint8)])))
    out.append("struct tx_frame {\n\tuint8_t mode, pre, sync_len, sync[5], header, crc, whiten, len;\n"
               "\tuint32_t rate;\n\tuint16_t h_q12;\n\tuint16_t pay_off, nbits;\n\tuint16_t bits_off; /* byte offset */\n};\n\n")
    # bits_off in bytes: recompute
    out.append(arr("tx_pay", pay))
    out.append(arr("tx_bits", bits))
    rows2, off = [], 0
    for i, fr in enumerate(FRAMES):
        bb = frame_bits(fr, payload_of(i, fr[8]))
        sy = bytes.fromhex(fr[4]) if fr[4] else b""
        rows2.append("\t{%d, %d, %d, {%s}, %d, %d, %d, %d, %d, %d, %d, %d, %d},\n" % (
            fr[0], fr[3], len(sy), ", ".join("0x%02x" % b for b in sy.ljust(5, b"\0")), fr[5] == "var",
            fr[6], fr[7], fr[8], fr[1], int(round(fr[2] * 4096)), sum(f[8] for f in FRAMES[:i]),
            len(bb), off))
        off += (len(bb) + 7) // 8
    out.append("static const struct tx_frame tx_frames[] = {\n" + "".join(rows2) + "};\n\n")
    out.append("struct tx_iq {\n\tuint8_t frame;\n\tuint32_t out_hz;\n\tuint16_t bt_q8;\n\tint32_t if_hz;\n"
               "\tuint16_t ramp;\n\tint16_t amp;\n\tuint32_t nsamp, off; /* off: index in tx_iq_data, interleaved I, Q */\n};\n\n")
    data, rows = [], []
    for fi, fs, bt, if_hz, ramp, amp in IQ:
        fr = FRAMES[fi]
        bb = frame_bits(fr, payload_of(fi, fr[8]))
        x, _ = model_iq(bb, fs, fr[1], fr[2], bt, if_hz, ramp, amp)
        rows.append("\t{%d, %d, %d, %d, %d, %d, %d, %d},\n" % (
            fi, fs, int(round(bt * 256)), if_hz, ramp, amp, len(x), len(data)))
        for v in x:
            data += [int(v.real), int(v.imag)]
    out.append(arr("tx_iq_data", data, "int16_t", "%d", 16))
    out.append("static const struct tx_iq tx_iqs[] = {\n" + "".join(rows) + "};\n")
    path = argv[1] if len(argv) > 1 else OUT
    with open(path, "w") as f:
        f.write("".join(out))
    for fi, fs, bt, err in crosscheck():
        print("model vs flrc_ref.cpfsk_mod: frame %d fs %d bt %g: max phase difference %.4f rad" % (fi, fs, bt, err))
    print("wrote %s (%d frames, %d IQ cases, %d IQ values)" % (path, len(FRAMES), len(IQ), len(data)))


if __name__ == "__main__":
    main(sys.argv)
