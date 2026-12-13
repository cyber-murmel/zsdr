#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Host reference for the SX1280 FLRC and GFSK packet modes (Python with numpy, no hardware).

The framing was measured on air (doc/apps/flrc-internals.md); this module is the executable form
of that description and the model a soft receiver or transmitter is checked against.

  bits        flrc_frame_bits (data domain), gfsk_frame_bits, crc_bits/crc_bytes, gfsk_whitening,
              msk_precode / msk_decode (FLRC's MSK precoding), parsers flrc_parse, gfsk_parse
  modulator   cpfsk_mod (any rate, any float samples per symbol, BT off / 0.5 / 1.0, CFO, IF, noise),
              flrc_modulate, gfsk_modulate
  demodulator slice_bursts (mix, boxcar low pass, discriminator, timing), flrc_demod, gfsk_demod:
              sync search with error tolerance, frames with CRC verdict, CFO and deviation

FLRC: frames of coding rate 1, 1/2 and 3/4 (fec_encode, fec_decode); parse and demod handle rate 1
only. CRC coverage with the sync word off is not measured (header and payload only here). GFSK: the CRC does not cover the sync word.
"""

import argparse
import dataclasses
import math
import sys
from typing import List, Optional

import numpy as np

# The FLRC bit rates in bit/s (coding rate 1: one bit per symbol) and the GFSK rates tested.
FLRC_RATES = (1300000, 1040000, 650000, 520000, 325000, 260000)
FLRC_PRE = 0x1E4D25            # fixed 21 bit preamble, MSB first
FLRC_PRE_BITS = 21
FLRC_SYNC = 0x8C432E8C         # default 32 bit sync word
FLRC_RAMP_US = 60.5            # TX ramp in the burst length: burst = bits / rate + this
GFSK_SYNC = bytes.fromhex("2dd42dd4")

# (width, polynomial) of the CRC codes; MSB first, not reflected, init all ones, xorout 0.
FLRC_CRC = {1: (16, 0x755B), 2: (24, 0x5D6DCB), 3: (32, 0xF4ACFB13)}
GFSK_CRC = {1: (8, 0x07), 2: (16, 0x1021)}

_erf = np.vectorize(math.erf)


# ---------------------------------------------------------------- bits and CRC

def int_bits(v: int, n: int) -> np.ndarray:
    """n bits of v, MSB first."""
    return np.array([(v >> (n - 1 - i)) & 1 for i in range(n)], dtype=np.uint8)


def bytes_bits(b: bytes) -> np.ndarray:
    return np.unpackbits(np.frombuffer(bytes(b), dtype=np.uint8)) if len(b) else np.zeros(0, np.uint8)


def bits_bytes(bits) -> bytes:
    """Pack bits MSB first; the length must be a multiple of 8."""
    bits = np.asarray(bits, dtype=np.uint8)
    if len(bits) % 8:
        raise ValueError("bit count %d is not a multiple of 8" % len(bits))
    return np.packbits(bits).tobytes()


def bits_int(bits) -> int:
    v = 0
    for x in bits:
        v = (v << 1) | int(x)
    return v


def crc_bits(bits, width: int, poly: int, init: Optional[int] = None) -> int:
    """Bitwise MSB first, not reflected CRC over a bit sequence; init defaults to all ones."""
    mask = (1 << width) - 1
    r = mask if init is None else init
    top = 1 << (width - 1)
    for x in bits:
        r = ((r << 1) ^ poly) & mask if (r & top) ^ (int(x) << (width - 1)) else (r << 1) & mask
    return r


def crc_bytes(data: bytes, width: int, poly: int, init: Optional[int] = None) -> int:
    return crc_bits(bytes_bits(data), width, poly, init)


def flrc_crc(code: int, data: bytes) -> int:
    """FLRC CRC value of code 1 (CRC16), 2 (CRC24) or 3 (CRC32) over data."""
    w, p = FLRC_CRC[code]
    return crc_bytes(data, w, p)


def gfsk_whitening(n: int) -> np.ndarray:
    """First n bits of the GFSK whitening stream (x^7 + x^4 + 1, seed 0000001): 02 4d 3d c3 f8 ec ..."""
    s = [0, 0, 0, 0, 0, 0, 1]
    while len(s) < n:
        s.append(s[-3] ^ s[-7])
    return np.array(s[:n], dtype=np.uint8)


# The alternation phase that the SX1280 uses, relative to the first AGC preamble bit, with the precoder state 0 before it (measured).
FLRC_ALT = 1
FLRC_INV = 0


def msk_decode(f, alt: int = FLRC_ALT, inv: int = FLRC_INV) -> np.ndarray:
    """Discriminator bits f (1 = positive frequency) to data: d_k = d_{k-1} ^ f_k ^ alt_k, then
    inverted when inv; alt_k = (k + alt) & 1. A coherent MSK receiver yields d directly."""
    f = np.asarray(f, dtype=np.uint8)
    a = (np.arange(len(f)) + alt) & 1
    return (np.bitwise_xor.accumulate(f ^ a.astype(np.uint8)) ^ inv).astype(np.uint8)


def msk_precode(d, alt: int = FLRC_ALT, inv: int = FLRC_INV) -> np.ndarray:
    """Inverse of msk_decode: data to the frequency bits f_k = d_k ^ d_{k-1} ^ alt_k (after undoing inv)."""
    x = np.asarray(d, dtype=np.uint8) ^ inv
    prev = np.concatenate(([0], x[:-1])).astype(np.uint8)
    a = ((np.arange(len(x)) + alt) & 1).astype(np.uint8)
    return (x ^ prev ^ a).astype(np.uint8)




# ---------------------------------------------------------------- frames

FEC_G = (0b1011011, 0b1111001)    # K = 7 taps, newest input bit first: 133 and 171 octal reversed
FEC_TAIL = 6                      # zero bits that flush the encoder after the last data bit
FEC_PUNCT = {"1/2": (1, 1), "3/4": (1, 1, 1, 0, 0, 1)}   # kept mother code bits, g1 g2 per input


def _cr(cr):
    if str(cr) not in ("1", "1/1"):
        raise NotImplementedError("FLRC coding rate %s: only CR 1 is measured" % cr)


def fec_encode(info, cr="1/2", tail: bool = True) -> np.ndarray:
    """The coded bits of FLRC coding rate 1/2 or 3/4 for info (everything after the sync word:
    header, payload, CRC): the K = 7 code (g1 = 133, g2 = 171 octal), six zero tail bits, no
    scrambling and no interleaver; 3/4 keeps g1 g2 g1 g2 g1 g2 of three inputs as 1 1 1 0 0 1."""
    mask = FEC_PUNCT[str(cr)]
    s = 0
    out = []
    for b in list(np.asarray(info, dtype=np.uint8)) + [0] * (FEC_TAIL if tail else 0):
        s = (s >> 1) | (int(b) << 6)
        out += [bin(s & g).count("1") & 1 for g in FEC_G]
    return np.array([x for i, x in enumerate(out) if mask[i % len(mask)]], np.uint8)


def _coded_pos(m: int, cr) -> int:
    """Index in the coded bits of mother code bit m (g1 of input m // 2 for even m), -1 when
    punctured."""
    mask = FEC_PUNCT[str(cr)]
    if not mask[m % len(mask)]:
        return -1
    return sum(mask) * (m // len(mask)) + sum(mask[: m % len(mask)])


def fec_decode(coded, n_info: int, cr="1/2") -> np.ndarray:
    """Hard decision Viterbi decoder for fec_encode (n_info data bits plus the tail); punctured
    positions count as erasures. Returns the n_info data bits."""
    mask = FEC_PUNCT[str(cr)]
    n = n_info + FEC_TAIL
    rx = np.full(2 * n, -1, np.int8)
    pos = [i for i in range(2 * n) if mask[i % len(mask)]]
    k = min(len(pos), len(coded))
    rx[pos[:k]] = np.asarray(coded[:k], np.int8)
    # state: the six older inputs; the newest input enters the register at bit 6
    metric = np.full(64, 1 << 30, np.int64)
    metric[0] = 0
    back = np.zeros((n, 64, 2), np.int16)
    for t in range(n):
        new = np.full(64, 1 << 30, np.int64)
        for st in range(64):
            if metric[st] >= 1 << 30:
                continue
            for b in (0, 1):
                r = (b << 6) | st
                ns = r >> 1
                cost = 0
                for j, g in enumerate(FEC_G):
                    x = rx[2 * t + j]
                    if x >= 0 and (bin(r & g).count("1") & 1) != x:
                        cost += 1
                m = metric[st] + cost
                if m < new[ns]:
                    new[ns] = m
                    back[t, ns] = (st, b)
        metric = new
    st = 0                                # the tail ends in state 0
    bits = np.zeros(n, np.uint8)
    for t in range(n - 1, -1, -1):
        st, bits[t] = back[t, st]
    return bits[:n_info]


def flrc_frame_bits(payload: bytes, agc_pre: int = 16, sync: Optional[int] = FLRC_SYNC,
                    header: str = "fixed", crc: int = 0, cr="1") -> np.ndarray:
    """Data domain bits (before the MSK precoding) of an FLRC frame: AGC preamble 1010..., the fixed
    21 bit preamble, the sync word (None: absent), the header ('var': 9 zero bits and the 7 bit
    length), the payload and the CRC (covers sync bytes, header and payload). Coding rate 1/2 and
    3/4 send header, payload and CRC through fec_encode (the AGC preamble, preamble and sync stay
    uncoded)."""
    if str(cr) not in FEC_PUNCT:
        _cr(cr)
    if not 8 <= agc_pre <= 32 or agc_pre % 4:
        raise ValueError("agc_pre is 8 to 32 in steps of 4")
    if not 6 <= len(payload) <= 127:
        raise ValueError("payload is 6 to 127 bytes")
    if crc not in (0, 1, 2, 3):
        raise ValueError("crc code 0 to 3")
    if header not in ("fixed", "var"):
        raise ValueError("header is 'fixed' or 'var'")
    covered = b"" if sync is None else sync.to_bytes(4, "big")
    if header == "var":
        covered += len(payload).to_bytes(2, "big")
    covered += bytes(payload)
    parts = [np.tile(np.array([1, 0], np.uint8), agc_pre // 2), int_bits(FLRC_PRE, FLRC_PRE_BITS)]
    if sync is not None:
        parts.append(int_bits(sync, 32))
    info = [bytes_bits(covered[(0 if sync is None else 4):])]
    if crc:
        w, p = FLRC_CRC[crc]
        info.append(int_bits(crc_bytes(covered, w, p), w))
    info = np.concatenate(info)
    if str(cr) not in FEC_PUNCT:
        parts.append(info)
    else:
        coded = fec_encode(info, cr)
        t0 = len(info) - FLRC_CRC[crc][0] if crc else None
        if crc and info[t0] and _coded_pos(2 * t0, cr) >= 0:
            coded[_coded_pos(2 * t0, cr)] ^= 1    # the radio's quirk, see flrc-internals.md
        parts.append(coded)
    return np.concatenate(parts)


def gfsk_frame_bits(payload: bytes, pre_bits: int = 16, sync: bytes = GFSK_SYNC,
                    header: str = "fixed", crc: int = 0, whiten: bool = False) -> np.ndarray:
    """Bits of a GFSK frame on air: preamble 0101..., sync (1 to 5 bytes), the header ('var': 8 bit
    length and one zero bit), payload, CRC over header and payload (not the sync), all of header,
    payload and CRC whitened when whiten."""
    if not 1 <= len(sync) <= 5:
        raise ValueError("sync is 1 to 5 bytes")
    if crc not in (0, 1, 2):
        raise ValueError("crc code 0 to 2")
    if header not in ("fixed", "var"):
        raise ValueError("header is 'fixed' or 'var'")
    body = []
    if header == "var":
        if len(payload) > 255:
            raise ValueError("payload is at most 255 bytes")
        body.append(int_bits(len(payload), 8))
        body.append(np.zeros(1, np.uint8))
    body.append(bytes_bits(payload))
    body = np.concatenate(body)
    if crc:
        w, p = GFSK_CRC[crc]
        body = np.concatenate([body, int_bits(crc_bits(body, w, p), w)])
    if whiten:
        body = body ^ gfsk_whitening(len(body))
    return np.concatenate([np.tile(np.array([0, 1], np.uint8), pre_bits // 2), bytes_bits(sync), body])


@dataclasses.dataclass
class Frame:
    """A decoded frame. crc_ok is None when the frame has no CRC. header: the 16 bit FLRC header
    value or the GFSK length byte (None for fixed). sync_bit: index of the marker in the sliced
    bit stream; sync_sample: its sample index in the input; sync_err: bit errors of the marker."""
    payload: bytes
    crc_ok: Optional[bool]
    header: Optional[int]
    length: int
    crc_rx: Optional[int]
    crc_calc: Optional[int]
    sync_bit: int
    sync_sample: float
    sync_err: int
    cfo_hz: float
    dev_hz: float
    inverted: bool = False
    rate_hz: float = 0.0
    timing: str = ""


def flrc_parse(d, sync: Optional[int] = FLRC_SYNC, header: str = "fixed", crc: int = 0,
               length: Optional[int] = None, cr="1"):
    """Parse the data bits that follow the fixed preamble and sync word. Returns (payload, header,
    crc_ok, crc_rx, crc_calc) or None when the bits are too few."""
    _cr(cr)
    d = np.asarray(d, dtype=np.uint8)
    pos = 0
    hdr = None
    if header == "var":
        if len(d) < 16:
            return None
        hdr = bits_int(d[:16])
        length = hdr & 0x7F
        pos = 16
    elif length is None:
        raise ValueError("a fixed header carries no length: pass length")
    w = FLRC_CRC[crc][0] if crc else 0
    if len(d) < pos + 8 * length + w:
        return None
    payload = bits_bytes(d[pos:pos + 8 * length])
    if not crc:
        return payload, hdr, None, None, None
    covered = (b"" if sync is None else sync.to_bytes(4, "big")) + bits_bytes(d[:pos + 8 * length])
    rx = bits_int(d[pos + 8 * length:pos + 8 * length + w])
    calc = flrc_crc(crc, covered)
    return payload, hdr, rx == calc, rx, calc


def gfsk_parse(d, header: str = "fixed", crc: int = 0, whiten: bool = False,
               length: Optional[int] = None):
    """Parse the bits that follow the sync word; same return as flrc_parse (header is the length byte)."""
    d = np.asarray(d, dtype=np.uint8)
    if whiten:
        d = d ^ gfsk_whitening(len(d))
    pos = 0
    hdr = None
    if header == "var":
        if len(d) < 9:
            return None
        hdr = bits_int(d[:8])
        length = hdr
        pos = 9
    elif length is None:
        raise ValueError("a fixed header carries no length: pass length")
    w = GFSK_CRC[crc][0] if crc else 0
    if len(d) < pos + 8 * length + w:
        return None
    payload = bits_bytes(d[pos:pos + 8 * length])
    if not crc:
        return payload, hdr, None, None, None
    cw, cp = GFSK_CRC[crc]
    rx = bits_int(d[pos + 8 * length:pos + 8 * length + w])
    calc = crc_bits(d[:pos + 8 * length], cw, cp)
    return payload, hdr, rx == calc, rx, calc


# ---------------------------------------------------------------- modulator

def _pulse_freq(a, sps: float, n: int, bt: Optional[float]) -> np.ndarray:
    """Frequency waveform (unit peak for a run of equal symbols) for symbols a (+-1) at sps samples
    per symbol, n samples long; bt None or 0 is a rectangular pulse, else a Gaussian of that BT."""
    t = (np.arange(n) + 0.5) / sps              # in symbols, at the middle of each sample interval
    k = np.minimum((t).astype(int), len(a) - 1)
    if not bt:
        return a[k].astype(float)
    sig = math.sqrt(math.log(2)) / (2 * math.pi * bt)
    f = np.zeros(n)
    w = 0.5 + 4 * sig
    for i, s in enumerate(a):
        lo = max(0, int(math.floor((i - w) * sps)))
        hi = min(n, int(math.ceil((i + 1 + w) * sps)) + 1)
        if hi <= lo:
            continue
        u = t[lo:hi] - (i + 0.5)
        f[lo:hi] += s * 0.5 * (_erf((u + 0.5) / (sig * math.sqrt(2))) - _erf((u - 0.5) / (sig * math.sqrt(2))))
    return f


def cpfsk_mod(bits, fs: float, rate: float, h: float = 0.5, bt: Optional[float] = None,
              cfo: float = 0.0, fif: float = 0.0, snr_db: Optional[float] = None,
              guard_us: float = 50.0, rng=None, invert: bool = False) -> np.ndarray:
    """Binary CPFSK of `bits` (1 = positive frequency, deviation h * rate / 2) as complex baseband at
    sample rate fs, preceded and followed by guard_us of nothing (noise if snr_db). cfo and fif shift
    the carrier; snr_db is the signal power over the noise power in a bandwidth equal to the bit rate."""
    sps = fs / rate
    a = 2.0 * np.asarray(bits, dtype=float) - 1.0
    if invert:
        a = -a
    n = int(round(len(a) * sps))
    f = _pulse_freq(a, sps, n, bt) * (h * rate / 2.0)
    w = f + cfo + fif                           # frequency during interval [n, n+1)
    ph = 2 * np.pi * (np.cumsum(w) - w) / fs
    x = np.exp(1j * ph)
    g = int(round(guard_us * 1e-6 * fs))
    x = np.concatenate([np.zeros(g, complex), x, np.zeros(g, complex)])
    if snr_db is not None:
        rng = rng or np.random.default_rng(1)
        sigma = math.sqrt(0.5 * (fs / rate) / 10 ** (snr_db / 10))
        x = x + sigma * (rng.standard_normal(len(x)) + 1j * rng.standard_normal(len(x)))
    return x


def flrc_modulate(payload: bytes, fs: float, rate: float, bt: Optional[float] = None, agc_pre: int = 16,
                  sync: Optional[int] = FLRC_SYNC, header: str = "fixed", crc: int = 0, cr="1",
                  **kw) -> np.ndarray:
    """An FLRC frame (flrc_frame_bits, MSK precoded, h = 0.5) as complex baseband; kw to cpfsk_mod."""
    d = flrc_frame_bits(payload, agc_pre, sync, header, crc, cr)
    return cpfsk_mod(msk_precode(d, FLRC_ALT, FLRC_INV), fs, rate, 0.5, bt, **kw)


def gfsk_modulate(payload: bytes, fs: float, rate: float, h: float = 0.5, bt: Optional[float] = None,
                  pre_bits: int = 16, sync: bytes = GFSK_SYNC, header: str = "fixed", crc: int = 0,
                  whiten: bool = False, **kw) -> np.ndarray:
    return cpfsk_mod(gfsk_frame_bits(payload, pre_bits, sync, header, crc, whiten), fs, rate, h, bt, **kw)


def burst_us(bits: int, rate: float) -> float:
    """Burst length in microseconds: bits / rate plus the TX ramp (measured: 60.5 us)."""
    return bits / rate * 1e6 + FLRC_RAMP_US


# ---------------------------------------------------------------- demodulator

@dataclasses.dataclass
class Burst:
    start: int          # first sample of the burst in the input
    f: np.ndarray       # frequency (Hz) at the symbol centres, CFO included
    pos: np.ndarray     # symbol centre positions in input samples
    cfo_hz: float
    dev_hz: float
    bits: np.ndarray    # slicer decisions, 1 = above the CFO
    rate_hz: float = 0.0    # symbol rate used (WPCR: measured on this burst)
    timing: str = ""        # "wpcr" or "search"


def _boxcar(x, n):
    n = max(1, int(n))
    return np.convolve(x, np.ones(n) / n, "same")


def detect_bursts(x, sps: float, start_db: float = 10.0, stop_db: float = 6.0,
                  fast_sym: float = 1.0, floor_sym: float = 128.0, min_symbols: int = 32):
    """Dynamic burst detector: |x|^2 through a fast single pole IIR (time constant fast_sym symbols)
    and a slow one for the noise floor (floor_sym symbols, frozen inside a burst, started at the 5th
    percentile of the fast power). A burst starts when fast/floor rises above start_db and ends when
    it falls below stop_db (hysteresis). The edges are then pulled in to where the one symbol boxcar
    power is above a quarter (-6 dB) of the burst's median, since the IIR lags the true edges. Returns
    [(first, last)] sample indices, bursts shorter than min_symbols symbols dropped."""
    p = np.abs(np.asarray(x)) ** 2
    if not len(p):
        return []
    af = 1.0 - math.exp(-1.0 / max(1.0, fast_sym * sps))
    asl = 1.0 - math.exp(-1.0 / max(1.0, floor_sym * sps))
    eps = 1e-12 * max(p.max(), 1e-300)
    fast = np.empty(len(p))
    acc = p[0]
    for i, v in enumerate(p):
        acc += af * (v - acc)
        fast[i] = acc
    floor = max(float(np.percentile(fast, 5)), eps)
    hi, lo = 10 ** (start_db / 10), 10 ** (stop_db / 10)
    out, on, first = [], False, 0
    for i, v in enumerate(fast):
        r = v / floor
        if not on:
            if r > hi:
                on, first = True, i
            else:
                floor = max(floor + asl * (v - floor), eps)
        elif r < lo:
            on = False
            if i - first >= min_symbols * sps:
                out.append((first, i))
    if on and len(fast) - first >= min_symbols * sps:
        out.append((first, len(fast) - 1))
    ps = _boxcar(p, int(sps))
    ref = []
    for a, b in out:
        idx = np.where(ps[a:b] > np.median(ps[a:b]) / 4)[0]
        if len(idx) and idx[-1] - idx[0] >= min_symbols * sps:
            ref.append((a + int(idx[0]), a + int(idx[-1])))
    return ref


def wpcr(f, sps: float, span: float = 0.05, min_peak: float = 4.0):
    """Whole packet clock recovery (Ossmann): the edges of the discriminator output (|diff(sign)|)
    form a pulse train; its zero padded FFT has a peak at the symbol rate, near 1/sps within +-span,
    and the bin's angle is the edge phase. Returns (sps_measured, first symbol centre) or None when the
    peak is not min_peak times the median of the band."""
    s = np.sign(f - np.mean(f))
    s[s == 0] = 1
    e = np.abs(np.diff(s)) / 2.0
    if e.sum() < 8:
        return None
    n = 1 << int(math.ceil(math.log2(len(e) * 8)))
    X = np.fft.rfft(e, n)
    k0, k1 = int(n / sps * (1 - span)), int(math.ceil(n / sps * (1 + span)))
    k1 = min(k1, len(X) - 2)
    mag = np.abs(X[k0:k1 + 1])
    i = int(np.argmax(mag))
    if i == 0 or i == len(mag) - 1 or mag[i] < min_peak * np.median(mag):
        return None
    a, b, c = np.log(mag[i - 1] + 1e-30), np.log(mag[i] + 1e-30), np.log(mag[i + 1] + 1e-30)
    d = 0.5 * (a - c) / (a - 2 * b + c) if (a - 2 * b + c) else 0.0
    k = k0 + i + d
    sps_m = n / k
    # angle of the pulse train's spectrum at the (fractional) peak: evaluate the DTFT there
    ph = np.angle(np.sum(e * np.exp(-2j * np.pi * (k / n) * np.arange(len(e)))))
    # e[i] = |s[i+1] - s[i]| sits at i + 0.5: the boundary phase is half a sample later
    edge = (-ph / (2 * np.pi)) % 1.0 * sps_m + 0.5    # first symbol boundary (f index, < sps + 0.5)
    return sps_m, edge + 0.5 * sps_m


def slice_bursts(iq, fs: float, rate: float, fif: float = 0.0, min_symbols: int = 32,
                 timing: str = "wpcr", start_db: float = 10.0, stop_db: float = 6.0) -> List[Burst]:
    """Mix by -fif, find the bursts (detect_bursts), take the instantaneous frequency of the boxcar
    low passed (0.8 symbol) signal, recover the symbol clock and slice. timing 'wpcr' measures rate and
    phase per burst (falls back to 'search' when the clock peak is weak); 'search' keeps the nominal
    rate and picks the phase with the largest mean |f|."""
    iq = np.asarray(iq, dtype=complex)
    sps = fs / rate
    x = iq * np.exp(-2j * np.pi * fif / fs * np.arange(len(iq))) if fif else iq
    y = _boxcar(x, int(round(sps * 0.8)) | 1)
    out = []
    for r0, r1 in detect_bursts(y, sps, start_db, stop_db, min_symbols=min_symbols):
        yy = y[r0:r1]
        f = np.angle(yy[1:] * np.conj(yy[:-1])) * fs / (2 * np.pi)
        ax = np.arange(len(f))
        sps_b, how, pos = sps, "search", None
        if timing == "wpcr":
            w = wpcr(f, sps)
            if w:
                sps_b, c = w
                pos = c % sps_b + np.arange(0, len(f), sps_b)
                pos = pos[pos < len(f) - 1]
                how = "wpcr"
        if pos is None:
            best = None
            for q in np.arange(0, sps, 0.25):
                cand = q + np.arange(0, len(f) - q - 1, sps)
                m = np.mean(np.abs(np.interp(cand, ax, f)))
                if best is None or m > best[0]:
                    best = (m, cand)
            pos = best[1]
        fv = np.interp(pos, ax, f)
        mid = float(np.mean(fv))
        for _ in range(2):
            up, lo = fv[fv > mid], fv[fv <= mid]
            if len(up) and len(lo):
                mid = (np.median(up) + np.median(lo)) / 2
        up, lo = fv[fv > mid], fv[fv <= mid]
        dev = (np.median(up) - np.median(lo)) / 2 if len(up) and len(lo) else 0.0
        out.append(Burst(int(r0), fv, pos + r0 + 0.5, float(mid), float(dev), (fv > mid).astype(np.uint8),
                         fs / sps_b, how))
    return out


def _find(d, marker, max_err):
    """Best (position, errors) of marker in bits d, or None above max_err."""
    n, m = len(d), len(marker)
    if n < m:
        return None
    c = np.correlate(2.0 * d - 1.0, 2.0 * marker - 1.0, "valid")
    err = (m - c) / 2
    i = int(np.argmin(err))
    return (i, int(round(err[i]))) if err[i] <= max_err else None


def flrc_demod(iq, fs: float, rate: float, fif: float = 0.0, sync: Optional[int] = FLRC_SYNC,
               header: str = "fixed", crc: int = 0, length: Optional[int] = None, cr="1",
               max_err: int = 3, timing: str = "wpcr") -> List[Frame]:
    """Decode the FLRC frames in complex samples iq (sample rate fs, bit rate `rate`, signal at fif).
    The marker (21 bit preamble and sync word) is searched in the MSK decoded stream for the four
    alternation/inversion combinations, with up to max_err bit errors."""
    _cr(cr)
    marker = int_bits(FLRC_PRE, FLRC_PRE_BITS)
    if sync is not None:
        marker = np.concatenate([marker, int_bits(sync, 32)])
    frames = []
    for b in slice_bursts(iq, fs, rate, fif, timing=timing):
        best = None
        for alt in (0, 1):
            for inv in (0, 1):
                d = msk_decode(b.bits, alt, inv)
                hit = _find(d, marker, max_err)
                if hit and (best is None or hit[1] < best[0][1]):
                    best = (hit, d)
        if best is None:
            continue
        (i, err), d = best
        r = flrc_parse(d[i + len(marker):], sync, header, crc, length, cr)
        if r is None:
            continue
        payload, hdr, ok, rx, calc = r
        frames.append(Frame(payload, ok, hdr, len(payload), rx, calc, i, float(b.pos[i]), err,
                            b.cfo_hz, b.dev_hz, rate_hz=b.rate_hz, timing=b.timing))
    return frames


def gfsk_demod(iq, fs: float, rate: float, fif: float = 0.0, sync: bytes = GFSK_SYNC,
               header: str = "fixed", crc: int = 0, whiten: bool = False,
               length: Optional[int] = None, max_err: int = 3, timing: str = "wpcr") -> List[Frame]:
    """Decode the GFSK frames in iq: marker is the last four preamble bits (0101) and the sync word,
    searched in both polarities (inverted=True when the frequency sign was flipped)."""
    marker = np.concatenate([np.array([0, 1, 0, 1], np.uint8), bytes_bits(sync)])
    frames = []
    for b in slice_bursts(iq, fs, rate, fif, timing=timing):
        best = None
        for inv in (0, 1):
            d = b.bits ^ inv
            hit = _find(d, marker, max_err)
            if hit and (best is None or hit[1] < best[0][1]):
                best = (hit, d, inv)
        if best is None:
            continue
        (i, err), d, inv = best
        r = gfsk_parse(d[i + len(marker):], header, crc, whiten, length)
        if r is None:
            continue
        payload, hdr, ok, rx, calc = r
        frames.append(Frame(payload, ok, hdr, len(payload), rx, calc, i, float(b.pos[i]), err,
                            b.cfo_hz, b.dev_hz, bool(inv), b.rate_hz, b.timing))
    return frames


# ---------------------------------------------------------------- CLI

def _main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    g = sub.add_parser("bits", help="print the data bits of a frame")
    g.add_argument("mode", choices=("flrc", "gfsk"))
    g.add_argument("hex")
    g.add_argument("--crc", type=int, default=0)
    g.add_argument("--header", default="fixed")
    g.add_argument("--whiten", action="store_true")
    a = ap.parse_args(argv)
    p = bytes.fromhex(a.hex)
    b = (flrc_frame_bits(p, header=a.header, crc=a.crc) if a.mode == "flrc"
         else gfsk_frame_bits(p, header=a.header, crc=a.crc, whiten=a.whiten))
    print("".join(map(str, b)))


if __name__ == "__main__":
    sys.exit(_main())
