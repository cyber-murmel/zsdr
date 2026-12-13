# SPDX-License-Identifier: GPL-3.0-or-later
"""Host tests of the `per` subcommand of apps/flrc/tools/flrc_cap.py (no hardware): the parsing of the
`sflrc rx frames` lines, the counting of good frames, the command lines and the power guard."""

import zlib

import pytest

from conftest import load

fc = load("apps/flrc/tools/flrc_cap.py", "flrc_cap")


def frame_line(n, payload, crc="ok", length=None, rssi=-4500, cfo=1200, ppm=3, slot=0, serr=0):
    chk = zlib.crc32(payload) & 0xFFFFFFFF
    return ("FRAME n=%d len=%d crc=%s rssi_cdb=%d cfo_hz=%d ppm=%d slot=%d serr=%d chk=%08x data=%s" % (
        n, length if length is not None else len(payload), crc, rssi, cfo, ppm, slot, serr, chk,
        payload[:16].hex()))


def test_seq_payload_is_what_sendn_sends():
    assert fc.seq_payload(0x0102, 6) == bytes([1, 2, 2, 3, 4, 5])
    assert len(fc.seq_payload(5, 117)) == 117


def test_parse_frame_line():
    p = fc.seq_payload(7, 64)
    f, = fc.parse_rx_frames(["frames: printed=1 q_drop=0", frame_line(3, p, rssi=-4321, cfo=-250)])
    assert (f["n"], f["len"], f["crc"], f["rssi_cdb"], f["cfo_hz"]) == (3, 64, "ok", -4321, -250)
    assert f["head"] == p[:16] and f["chk"] == zlib.crc32(p)


def test_parse_skips_other_lines():
    assert fc.parse_rx_frames(["rx: running", "FRAME garbage", "frames: printed=0 q_drop=0", ""]) == []


@pytest.mark.parametrize("length", [6, 64, 117])
def test_count_good_bad_and_duplicates(length):
    lines = [frame_line(i, fc.seq_payload(i, length)) for i in (0, 1, 2)]
    lines.append(frame_line(3, fc.seq_payload(1, length)))  # a duplicate of seq 1
    lines.append(frame_line(4, fc.seq_payload(4, length), crc="bad"))
    lines.append(frame_line(5, fc.seq_payload(5, length), crc="none"))
    bad = bytearray(fc.seq_payload(6, length))
    bad[length - 1] ^= 0x55  # corrupt, but the CRC reported ok: not counted
    lines.append(frame_line(6, fc.seq_payload(6, length)[:length], length=length).replace(
        "chk=%08x" % zlib.crc32(fc.seq_payload(6, length)), "chk=%08x" % zlib.crc32(bytes(bad))))
    ok, crc_bad = fc.count_frames(fc.parse_rx_frames(lines), 10)
    assert (ok, crc_bad) == (3, 1)


def test_count_rejects_sequence_beyond_sent_and_wrong_length():
    lines = [frame_line(0, fc.seq_payload(50, 64)), frame_line(1, fc.seq_payload(1, 64), length=63)]
    assert fc.count_frames(fc.parse_rx_frames(lines), 10) == (0, 0)


CFG = {"mode": "flrc", "rate_kbps": 1300, "bt": "0.5", "h": None, "white": False, "hdr": "fixed", "len": 64}
GCFG = {"mode": "gfsk", "rate_kbps": 1000, "bt": "0.5", "h": "1.0", "white": True, "hdr": "var", "len": 6}


def test_sx_cfg_lines():
    assert fc.sx_cfg_line(CFG) == ("sflrc sx cfg flrc freq=2475 rate=1300 cr=1/1 pre=16 bt=0.5 "
                                   "sync=8c432e8c hdr=fixed crc=1 len=64")
    g = fc.sx_cfg_line(GCFG)
    assert "rate=1000_1200 mi=1.0" in g and g.endswith("hdr=var crc=2 len=6 wh=1")
    with pytest.raises(fc.ToolError):
        fc.sx_cfg_line(dict(GCFG, rate_kbps=300))


def test_rx_start_lines():
    class A:
        rx_bt, fs, inv, rx_opts = "auto", 4, False, None
    assert fc.rx_start_line(CFG, A) == "sflrc rx start flrc 1300 auto sync=8c432e8c len=64 fs=4 inv=0"
    assert fc.rx_start_line(GCFG, A) == ("sflrc rx start gfsk 1000 1.0 auto white sync=2dd42dd4 hdr=var "
                                         "fs=4 inv=0")


def test_power_guard():
    show = ["sx: ready=1 mode=flrc chip_mode=2 freq_khz=2475000 power_dbm=-18 crc_errors=0 header_errors=0"]
    assert fc.check_power(show, -18) == -18
    with pytest.raises(fc.ToolError):
        fc.check_power(show, 4)  # the limit itself may not exceed +3
    with pytest.raises(fc.ToolError):
        fc.check_power(["sx: ready=1 power_dbm=0"], -18)
    with pytest.raises(fc.ToolError):
        fc.check_power(["sx: ready=0 chip_mode=1"], -18)


def test_matrix_covers_the_plan():
    m = fc.per_matrix()
    flrc = [c for c in m if c["mode"] == "flrc"]
    assert {c["rate_kbps"] for c in flrc} == set(fc.FLRC_RATES)
    assert {c["len"] for c in flrc} == {6, 64, 117} and {c["hdr"] for c in flrc} == {"fixed", "var"}
    gfsk = [c for c in m if c["mode"] == "gfsk"]
    assert {c["rate_kbps"] for c in gfsk} == {250, 1000, 2000} and {c["white"] for c in gfsk} == {False, True}
    assert {c["h"] for c in gfsk} == {"0.5", "1.0"}
    for c in m:
        fc.sx_cfg_line(c)


def test_row_and_csv(tmp_path):
    frames = fc.parse_rx_frames([frame_line(i, fc.seq_payload(i, 6)) for i in range(8)])
    row = fc.per_row(CFG, 10, 8, 1, frames, {"cyc_per_sample_x100": 2550, "rt_pct_x10": 421})
    assert row["missing"] == 1 and row["per"] == pytest.approx(0.2) and row["cyc_per_sample"] == 25.5
    assert row["rssi_cdb"] == -4500 and row["rt_pct"] == 42.1
    assert "20.0%" in fc.format_row(row)
    path = tmp_path / "per.csv"
    fc.capture.write_csv(str(path), [row], fc.PER_COLUMNS)
    assert path.read_text().splitlines()[0].startswith("mode,rate_kbps")


def test_parser_has_per():
    a = fc.build_parser().parse_args(["per", "--matrix", "--csv", "x.csv", "--n", "10"])
    assert a.cmd == "per" and a.matrix and a.power == -18 and a.n == 10
    with pytest.raises(fc.ToolError):
        fc.cmd_per(fc.build_parser().parse_args(["per", "--n", "1001"]))
    with pytest.raises(fc.ToolError):
        fc.cmd_per(fc.build_parser().parse_args(["per", "--power", "4"]))
