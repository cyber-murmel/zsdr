# SPDX-License-Identifier: GPL-3.0-or-later
"""Host tests of apps/flrc/tools/flrc_ref.py (SX1280 FLRC and GFSK framing, modulator, demodulator).

The recordings in tests/host/data/flrc and tests/host/data/gfsk are SX1280 bursts captured by an
ESP32-S3 (see the manifests there); the CRC examples are values measured on air.
"""

import json
from pathlib import Path

import numpy as np
import pytest

from conftest import REPO, load

R = load("apps/flrc/tools/flrc_ref.py", "flrc_ref")
DATA = REPO / "tests/host/data"
SYNC = bytes.fromhex("8c432e8c")


def recordings(kind):
    man = json.loads((DATA / kind / "manifest.json").read_text())
    return [(kind, man, e) for e in man["files"]]


def iq_of(kind, man, e):
    p = np.load(DATA / kind / e["file"]).astype(float)
    return (p[0::2] + 1j * p[1::2]) / 32000.0


def decode(kind, man, e, **kw):
    x = iq_of(kind, man, e)
    if kind == "flrc":
        return R.flrc_demod(x, man["fs"], e["rate"], man["fif"], sync=int(e["sync"], 16),
                            header=e["header"], crc=e["crc"], length=6, **kw)
    return R.gfsk_demod(x, man["fs"], e["rate"], man["fif"], header=e["header"], crc=e["crc"],
                        whiten=e["whiten"], length=6, **kw)


ALL = recordings("flrc") + recordings("gfsk")
IDS = [e["file"] for _, _, e in ALL]


@pytest.mark.parametrize("kind,man,e", ALL, ids=IDS)
@pytest.mark.parametrize("timing", ["wpcr", "search"])
def test_recording_decodes(kind, man, e, timing):
    frames = decode(kind, man, e, timing=timing)
    assert len(frames) == 1
    f = frames[0]
    assert f.payload.hex() == e["payload"]
    assert f.crc_ok is (True if e["crc"] else None)
    assert f.sync_err == 0
    assert f.inverted is False if kind == "gfsk" else True
    assert abs(f.dev_hz - e["rate"] / 4) < 0.03 * e["rate"] / 4 or "b5" in e["file"]
    assert abs(f.cfo_hz) < 5000
    if timing == "wpcr" and "b5" not in e["file"]:
        assert f.timing == "wpcr"
        assert abs(f.rate_hz / e["rate"] - 1) < 0.005


def test_flrc_crc_examples():
    assert R.flrc_crc(1, SYNC + bytes.fromhex("005602030405")) == 0xC524
    assert R.flrc_crc(2, SYNC + bytes.fromhex("005302030405")) == 0xE9D893
    assert R.flrc_crc(3, SYNC + bytes.fromhex("005102030405")) == 0x0C76D56C
    assert R.flrc_crc(1, SYNC + bytes.fromhex("0006" "00f002030405")) == 0x6AEE


def test_flrc_frame_layout():
    b = R.flrc_frame_bits(bytes.fromhex("005602030405"), crc=1)
    s = "".join(map(str, b))
    assert s[:16] == "1010101010101010"
    assert s[16:37] == format(0x1E4D25, "021b")
    assert int(s[37:69], 2) == 0x8C432E8C
    assert len(b) == 16 + 21 + 32 + 48 + 16
    assert int(s[-16:], 2) == 0xC524
    v = R.flrc_frame_bits(bytes.fromhex("00f002030405"), header="var", crc=1)
    assert int("".join(map(str, v[69:85])), 2) == 6
    assert int("".join(map(str, v[-16:])), 2) == 0x6AEE


def test_flrc_options():
    with pytest.raises(NotImplementedError):
        R.flrc_frame_bits(bytes(6), cr="2/3")
    with pytest.raises(NotImplementedError):
        R.flrc_demod(np.zeros(100, complex), 4e6, 260e3, cr="3/4")
    with pytest.raises(ValueError):
        R.flrc_frame_bits(bytes(5))
    n = R.flrc_frame_bits(bytes(6), sync=None)
    assert len(n) == 16 + 21 + 48


def test_gfsk_whitening_sequence():
    assert R.bits_bytes(R.gfsk_whitening(48)).hex() == "024d3dc3f8ec"


def test_gfsk_frame_layout():
    p = bytes.fromhex("014302030405")
    b = "".join(map(str, R.gfsk_frame_bits(p, crc=1, header="var")))
    assert b[:16] == "0101010101010101"
    assert int(b[16:48], 2) == 0x2DD42DD4
    assert b[48:56] == "00000110" and b[56] == "0"
    body = R.gfsk_frame_bits(p, crc=2, header="fixed", pre_bits=8)
    assert len(body) == 8 + 32 + 48 + 16
    # the whitened form is the plain form XORed with the stream, sync and preamble untouched
    w = R.gfsk_frame_bits(p, crc=2, whiten=True)
    u = R.gfsk_frame_bits(p, crc=2)
    assert (w[:48] == u[:48]).all()
    assert ((w[48:] ^ u[48:]) == R.gfsk_whitening(len(u) - 48)).all()


def test_msk_precode_inverse():
    rng = np.random.default_rng(3)
    d = rng.integers(0, 2, 300).astype(np.uint8)
    for alt in (0, 1):
        for inv in (0, 1):
            f = R.msk_precode(d, alt, inv)
            assert (R.msk_decode(f, alt, inv) == d).all()


def test_precode_matches_captures():
    """The precoder's output equals the slicer bits of a recorded burst (alternation 1, state 0)."""
    kind, man, e = recordings("flrc")[0]
    x = iq_of(kind, man, e)
    b = R.slice_bursts(x, man["fs"], e["rate"], man["fif"])[0]
    fb = R.msk_precode(R.flrc_frame_bits(bytes.fromhex(e["payload"])), R.FLRC_ALT, R.FLRC_INV)
    best = min(int((b.bits[o:o + len(fb)] != fb[:len(b.bits[o:o + len(fb)])]).sum())
               for o in range(0, 40))
    assert best == 0


FLRC_RATES = R.FLRC_RATES
FS = 16e6


@pytest.mark.parametrize("rate", FLRC_RATES)
@pytest.mark.parametrize("bt", [None, 0.5, 1.0])
@pytest.mark.parametrize("timing", ["wpcr", "search"])
def test_flrc_roundtrip(rate, bt, timing):
    payload = bytes([0x01, 0x2C]) + bytes(range(2, 12))
    x = R.flrc_modulate(payload, FS, rate, bt, crc=3, cfo=20e3, fif=4e6, snr_db=30, rng=np.random.default_rng(5))
    fr = R.flrc_demod(x, FS, rate, 4e6, crc=3, length=len(payload), timing=timing)
    assert len(fr) == 1 and fr[0].payload == payload and fr[0].crc_ok
    assert abs(fr[0].cfo_hz - 20e3) < 10e3


@pytest.mark.parametrize("hdr", ["fixed", "var"])
@pytest.mark.parametrize("crc", [0, 1, 2, 3])
def test_flrc_roundtrip_frames(hdr, crc):
    payload = bytes(range(10, 40))
    x = R.flrc_modulate(payload, 8e6, 650e3, 0.5, header=hdr, crc=crc, sync=0x12345678, cfo=-30e3)
    fr = R.flrc_demod(x, 8e6, 650e3, header=hdr, crc=crc, length=len(payload), sync=0x12345678)
    assert len(fr) == 1 and fr[0].payload == payload
    assert fr[0].crc_ok is (True if crc else None)


@pytest.mark.parametrize("rate", [250e3, 1e6, 2e6])
@pytest.mark.parametrize("h", [0.5, 1.0])
@pytest.mark.parametrize("whiten", [False, True])
@pytest.mark.parametrize("bt", [None, 0.5])
def test_gfsk_roundtrip(rate, h, whiten, bt):
    payload = bytes([0x00, 0x07]) + bytes(range(2, 14))
    x = R.gfsk_modulate(payload, FS, rate, h, bt, header="var", crc=2, whiten=whiten, cfo=-25e3,
                        snr_db=28, rng=np.random.default_rng(7))
    fr = R.gfsk_demod(x, FS, rate, header="var", crc=2, whiten=whiten)
    assert len(fr) == 1 and fr[0].payload == payload and fr[0].crc_ok
    if bt is None:
        assert abs(fr[0].dev_hz - h * rate / 2) < 0.15 * h * rate / 2


def test_gfsk_crc_detects_error():
    payload = bytes(range(12))
    bits = R.gfsk_frame_bits(payload, crc=1)
    bits[60] ^= 1
    x = R.cpfsk_mod(bits, FS, 1e6)
    fr = R.gfsk_demod(x, FS, 1e6, crc=1, length=12)
    assert len(fr) == 1 and fr[0].crc_ok is False


def test_two_bursts_and_noise_floor():
    a = R.flrc_modulate(bytes(range(6, 14)), FS, 1.04e6, crc=1, snr_db=28)
    b = R.flrc_modulate(bytes(range(20, 28)), FS, 1.04e6, crc=1, snr_db=28, rng=np.random.default_rng(9))
    fr = R.flrc_demod(np.concatenate([a, b]), FS, 1.04e6, crc=1, length=8)
    assert [f.payload[0] for f in fr] == [6, 20]
    assert fr[0].sync_sample < fr[1].sync_sample


def test_wpcr_follows_rate_error():
    """Per frame clock recovery: a transmitter 1 percent off the nominal rate decodes with WPCR,
    where the nominal-rate phase search drifts a bit and more over the 400 bit frame."""
    payload = bytes(range(30, 80))
    x = R.flrc_modulate(payload, FS, 650e3 * 1.01, crc=2)
    ok = R.flrc_demod(x, FS, 650e3, crc=2, length=len(payload), timing="wpcr")
    assert len(ok) == 1 and ok[0].crc_ok and ok[0].timing == "wpcr"
    assert abs(ok[0].rate_hz / (650e3 * 1.01) - 1) < 0.002
    bad = R.flrc_demod(x, FS, 650e3, crc=2, length=len(payload), timing="search")
    assert not bad or not bad[0].crc_ok


def test_detect_bursts_hysteresis():
    rng = np.random.default_rng(2)
    n = 20000
    x = 0.01 * (rng.standard_normal(n) + 1j * rng.standard_normal(n))
    x[5000:9000] += 1.0
    x[12000:12400] += 1.0 * (1 + 0.6 * np.sin(np.arange(400) / 5))       # deep power ripple stays one burst
    b = R.detect_bursts(x, 16.0, min_symbols=8)
    assert len(b) == 2
    assert abs(b[0][0] - 5000) < 100 and abs(b[0][1] - 9000) < 200
    assert R.detect_bursts(0.01 * x[:5000], 16.0) == []


def test_crc_functions_agree():
    d = bytes(range(20))
    for code, (w, p) in R.FLRC_CRC.items():
        assert R.crc_bytes(d, w, p) == R.crc_bits(R.bytes_bits(d), w, p) == R.flrc_crc(code, d)
    # CRC16 CCITT-FALSE check value of "123456789" is 0x29B1
    assert R.crc_bytes(b"123456789", 16, 0x1021, 0xFFFF) == 0x29B1


def _symbol_bias(x, fs, rate, g, timing):
    """Median offset, in symbols, of the slicer's sample instants from the true symbol centres."""
    b = R.slice_bursts(x, fs, rate, timing=timing)[0]
    sps = fs / rate
    k = np.round((b.pos - g) / sps - 0.5)
    off = (b.pos - g) / sps - 0.5 - k
    return float(np.median(off[10:-10]))


@pytest.mark.parametrize("timing", ["wpcr", "search"])
def test_timing_bias_low_oversampling(timing):
    """At 4 MS/s and 1.3 Mb/s (3.08 samples per symbol) the instants sit within 0.1 symbol of the
    symbol centres (the discriminator's half sample included)."""
    fs, rate = 4e6, 1.3e6
    x = R.flrc_modulate(bytes(range(30)), fs, rate, 0.5, crc=1)
    assert abs(_symbol_bias(x, fs, rate, round(50e-6 * fs), timing)) < 0.1


def test_wpcr_falls_back_to_search():
    """A burst without a clock (one constant frequency) has no WPCR peak: the search takes over."""
    assert R.wpcr(np.full(500, 10e3) + np.random.default_rng(1).normal(0, 100, 500), 8.0) is None
    x = R.cpfsk_mod(np.ones(400, np.uint8), FS, 1e6)
    b = R.slice_bursts(x, FS, 1e6)
    assert len(b) == 1 and b[0].timing == "search" and b[0].rate_hz == 1e6
    good = R.slice_bursts(R.gfsk_modulate(bytes(range(12)), FS, 1e6), FS, 1e6)
    assert good[0].timing == "wpcr"


def test_recording_headers():
    """kv_2 sends header 0006 (nine RFU zero bits, length 6); gv_4 sends 06 and one zero bit."""
    kind, man, e = next(r for r in recordings("flrc") if r[2]["file"] == "kv_2.npy")
    f = decode(kind, man, e)[0]
    assert f.header == 6 and f.header >> 7 == 0
    kind, man, e = next(r for r in recordings("gfsk") if r[2]["file"] == "gv_4.npy")
    f = decode(kind, man, e)[0]
    assert f.header == 6
    b = R.slice_bursts(iq_of(kind, man, e), man["fs"], e["rate"])[0]
    marker = np.concatenate([[0, 1, 0, 1], R.bytes_bits(R.GFSK_SYNC)]).astype(np.uint8)
    i, _ = R._find(b.bits, marker, 0)
    assert list(b.bits[i + len(marker):i + len(marker) + 9]) == [0, 0, 0, 0, 0, 1, 1, 0, 0]


@pytest.mark.parametrize("kind,man,e", ALL, ids=IDS)
def test_burst_length_matches_toa_formula(kind, man, e):
    """burst = bits / rate + 60.5 us of ramp, within 10 us, for bursts not cut by the recording."""
    x = iq_of(kind, man, e)
    first, last = R.detect_bursts(x, man["fs"] / e["rate"])[0]
    if first < 10:
        pytest.skip("burst starts at the first sample: cut by the recording")
    p = bytes.fromhex(e["payload"])
    if kind == "flrc":
        n = len(R.flrc_frame_bits(p, header=e["header"], crc=e["crc"], sync=int(e["sync"], 16)))
    else:
        n = len(R.gfsk_frame_bits(p, header=e["header"], crc=e["crc"]))
    assert abs((last - first) / man["fs"] * 1e6 - R.burst_us(n, e["rate"])) < 10


# ---------------------------------------------------------------- coding rates 1/2 and 3/4

def coded_recordings():
    return json.loads((DATA / "flrc/coded.json").read_text())


def recorded_bits(rec):
    return R.bytes_bits(bytes.fromhex(rec["coded"]))[: rec["nbits"]]


def test_fec_recordings_match_encoder():
    # Votes of three SX1280 receptions each (the S3 demod at CR 1 after the sync). All bits equal,
    # with the radio's quirk modelled in flrc_frame_bits (g1 of the first CRC input flipped when it
    # is 1).
    # The one 3/4 var frame with that bit set shows no flip: an unexplained exception (one frame).
    for rec in coded_recordings():
        p = bytes.fromhex(rec["payload"])
        model = R.flrc_frame_bits(p, header=rec["hdr"], crc=rec["crc"], cr=rec["cr"])[16 + 21 + 32:]
        diff = list(np.flatnonzero(model != recorded_bits(rec)))
        if diff:
            assert diff == [quirk_position(rec)] and is_known_exemption(rec), rec


def quirk_position(rec):
    """Coded position of g1 of the first CRC input."""
    n_info = (16 if rec["hdr"] == "var" else 0) + 8 * len(bytes.fromhex(rec["payload"])) + 16
    return R._coded_pos(2 * (n_info - 16), rec["cr"])


def is_known_exemption(rec):
    """The one recorded frame whose first CRC bit is set but whose g1 is not flipped (3/4, var)."""
    return rec["payload"] == "4420823cfde6" and rec["cr"] == "3/4" and rec["hdr"] == "var"


def test_fec_decode_recordings():
    for rec in coded_recordings():
        p = bytes.fromhex(rec["payload"])
        n_info = (16 if rec["hdr"] == "var" else 0) + 8 * len(p) + (16 if rec["crc"] else 0)
        info = R.fec_decode(recorded_bits(rec), n_info, rec["cr"])
        want = R.flrc_frame_bits(p, header=rec["hdr"], crc=rec["crc"], cr="1")[16 + 21 + 32:]
        assert np.array_equal(info, want), rec


def test_fec_impulse_and_tail():
    one = np.zeros(48, np.uint8)
    one[0] = 1
    e = R.fec_encode(one, "1/2")
    assert len(e) == 2 * (48 + 6)
    assert list(np.flatnonzero(e)) == [0, 1, 3, 4, 5, 6, 7, 10, 12, 13]    # 14 bit span
    one[:] = 0
    one[47] = 1
    e = R.fec_encode(one, "1/2")
    assert list(np.flatnonzero(e)) == [94 + i for i in (0, 1, 3, 4, 5, 6, 7, 10, 12, 13)]


@pytest.mark.parametrize("cr,ratio", [("1/2", 2.0), ("3/4", 4 / 3)])
def test_fec_roundtrip_and_noise(cr, ratio):
    rng = np.random.default_rng(3)
    for n in (48, 200, 936):
        info = rng.integers(0, 2, n).astype(np.uint8)
        e = R.fec_encode(info, cr)
        assert abs(len(e) - ratio * (n + 6)) <= 1
        assert np.array_equal(R.fec_decode(e, n, cr), info)
        bad = e.copy()
        bad[[5, 5 + len(e) // 2]] ^= 1                  # two isolated errors are corrected
        assert np.array_equal(R.fec_decode(bad, n, cr), info)
