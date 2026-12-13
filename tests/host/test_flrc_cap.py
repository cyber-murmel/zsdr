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


def test_coded_lines():
    class A:
        rx_bt, fs, inv, rx_opts = "auto", 4, False, None
    c = dict(CFG, cr="3/4")
    assert "cr=3/4 pre=16" in fc.sx_cfg_line(c)
    assert fc.rx_start_line(c, A).endswith("len=64 cr=3/4 fs=4 inv=0")
    assert " cr=3/4 sync=" in fc.tx_cfg_line(c)
    assert fc.tx_cfg_line(dict(CFG, cr="1/1")) == fc.tx_cfg_line(CFG)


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


# ---- txper: the S3 transmits, the SX1280 counts ----

TXN = "TXN sent=100 of 100 len=64 late_or_dropped=0 ret=0"
SXRXN = "SXRXN n=100 ok=97 crc_bad=2 hdr_err=1 wrong=0 dup=0 rssi_dbm=-61 noise=36 timeout=0 ret=0"
TCFG = {"mode": "flrc", "rate_kbps": 650, "bt": "0.5", "h": None, "white": False, "hdr": "var", "len": 64}
TGFSK = {"mode": "gfsk", "rate_kbps": 250, "bt": "0.5", "h": "1.0", "white": True, "hdr": "fixed", "len": 20}


def test_parse_txn_and_sxrxn():
    assert fc.parse_txn(["noise", TXN]) == {"sent": 100, "count": 100, "len": 64, "late": 0, "ret": 0}
    assert fc.parse_txn(["TXN broken"]) is None
    r = fc.parse_sxrxn([SXRXN])
    assert (r["ok"], r["crc_bad"], r["hdr_err"], r["rssi_dbm"], r["timeout"]) == (97, 2, 1, -61, 0)
    assert r["noise"] == 36
    assert fc.parse_sxrxn(["SXRXN n=1"]) is None


def test_tx_cfg_line_flrc_and_gfsk():
    assert fc.tx_cfg_line(TCFG) == "sflrc tx cfg flrc 650 0.5 sync=8c432e8c hdr=var crc=1 pre=16 freq=2475"
    assert fc.tx_cfg_line(TGFSK) == ("sflrc tx cfg gfsk 250 1.0 0.5 white sync=2dd42dd4 hdr=fixed crc=2 "
                                     "pre=16 freq=2475 len=20")


def test_tx_cfg_line_matches_the_sx_side():
    """Both sides must agree on sync word, header kind and CRC code."""
    for c, crc in ((TCFG, "crc=1"), (TGFSK, "crc=2")):
        tx, sx = fc.tx_cfg_line(c), fc.sx_cfg_line(c)
        assert crc in tx and crc in sx
        assert ("sync=" + (fc.FLRC_SYNC if c["mode"] == "flrc" else fc.GFSK_SYNC)) in tx and "sync=" in sx


def test_tx_readback_matches():
    show = ["tx: mode=flrc rate_hz=650000 h_q12=0 bt_q8=128 hdr=1 len=6 crc=1 white=0 pre=16 "
            "sync=0x8c432e8c sync_len=4 ch_khz=2475000 cfo=0",
            "tx: lo_mhz=2474 if_hz=1000000 valid=1 residual_hz=none"]
    assert fc.tx_readback_matches(show, TCFG)
    for key, bad in (("bt", "off"), ("hdr", "fixed")):
        assert not fc.tx_readback_matches(show, dict(TCFG, **{key: bad}))
    for field in ("bt_q8=128", "crc=1", "pre=16", "sync=0x8c432e8c"):
        assert not fc.tx_readback_matches([show[0].replace(field, field[:-1] + "9"), show[1]], TCFG)
    fixed = [show[0].replace("hdr=1", "hdr=0").replace("len=6", "len=64"), show[1]]
    assert fc.tx_readback_matches(fixed, dict(TCFG, hdr="fixed", len=64))
    assert not fc.tx_readback_matches(fixed, dict(TCFG, hdr="fixed", len=20))
    assert not fc.tx_readback_matches(show, dict(TCFG, rate_kbps=260))
    assert not fc.tx_readback_matches(show, dict(TCFG, hdr="fixed"))
    assert not fc.tx_readback_matches(["tx: not configured"], TCFG)
    gfsk = ["tx: mode=gfsk rate_hz=250000 h_q12=4096 bt_q8=128 hdr=0 len=20 crc=2 white=1 pre=16 "
            "sync=0x2dd42dd4 sync_len=4", "tx: valid=1"]
    assert fc.tx_readback_matches(gfsk, TGFSK)
    assert not fc.tx_readback_matches(gfsk, dict(TGFSK, h="0.5"))


def test_txper_row_counts_and_refusal(tmp_path):
    row = fc.txper_row(TCFG, fc.parse_txn([TXN]), fc.parse_sxrxn([SXRXN]))
    assert (row["sent"], row["ok"], row["crc_bad"], row["missing"]) == (100, 97, 2, 1)
    assert row["per"] == pytest.approx(0.03) and row["rssi_dbm"] == -61
    assert "3.0%" in fc.format_txper_row(row)
    refused = fc.txper_row(TGFSK, None, None, "cfgfail: too wide")
    assert refused["sent"] == 0 and refused["per"] == 1.0 and refused["status"].startswith("cfgfail")
    path = tmp_path / "txper.csv"
    fc.capture.write_csv(str(path), [row, refused], fc.TXPER_COLUMNS)
    assert path.read_text().splitlines()[0].startswith("mode,rate_kbps")


def test_txper_matrix_covers_all_bt_and_rates():
    m = fc.txper_matrix()
    flrc = [c for c in m if c["mode"] == "flrc"]
    assert {c["bt"] for c in flrc} == {"off", "0.5", "1.0"}
    assert {c["rate_kbps"] for c in flrc} == set(fc.FLRC_RATES)
    assert max(c["len"] for c in m) <= 255 and len(m) == len(fc.per_matrix()) + len(fc.FLRC_RATES)


def test_parser_has_txper_and_refuses_bad_args():
    a = fc.build_parser().parse_args(["txper", "--mode", "gfsk", "--rate", "250", "--h", "1.0", "--white",
                                      "--bt", "off", "--n", "10", "--csv", "x.csv"])
    assert a.cmd == "txper" and a.mode == "gfsk" and a.white and a.bt == "off" and a.n == 10
    with pytest.raises(fc.ToolError):
        fc.cmd_txper(fc.build_parser().parse_args(["txper", "--n", "1001"]))
    with pytest.raises(fc.ToolError):
        fc.cmd_txper(fc.build_parser().parse_args(["txper", "--len", "1"]))
    with pytest.raises(SystemExit):
        fc.build_parser().parse_args(["txper", "--bt", "2.0"])


class FakeShell:
    """A scripted board: command() answers by the first matching prefix, start()/finish() are the sx rxn."""
    def __init__(self, answers):
        self.answers, self.sent, self.verified = answers, [], False

    def command(self, line, timeout=10.0):
        self.sent.append(line)
        return next((v for k, v in self.answers if line.startswith(k)), [])

    def start(self, line):
        self.sent.append("start " + line)

    def finish(self, line, timeout=10.0):
        return [SXRXN]


def test_txper_one_runs_and_refuses(monkeypatch):
    monkeypatch.setattr(fc.time, "sleep", lambda s: None)
    a = fc.build_parser().parse_args(["txper"])
    show = ["tx: mode=flrc rate_hz=650000 h_q12=0 bt_q8=128 hdr=1 len=6 crc=1 white=0 pre=16 "
            "sync=0x8c432e8c sync_len=4", "tx: valid=1"]
    tx = FakeShell([("sflrc tx show", show), ("sflrc tx sendn", [TXN])])
    sx = FakeShell([])
    row = fc.txper_one(tx, sx, a, TCFG)
    assert tx.verified and row["ok"] == 97 and row["status"] == "ok"
    assert tx.sent[-1] == "sflrc tx sendn 100 30 64" and sx.sent[-1] == "start sflrc sx rxn 100 1000 64 15000"
    tx2 = FakeShell([("sflrc tx cfg", ["tx: signal too wide"]), ("sflrc tx show", show)])
    row = fc.txper_one(tx2, FakeShell([]), a, dict(TCFG, rate_kbps=1300))
    assert row["status"].startswith("cfgfail") and not tx2.verified
    assert not any("sendn" in s for s in tx2.sent)


def test_txper_status_flags_timeouts_late_and_silence():
    txn = {"sent": 100, "count": 100, "len": 64, "late": 0, "ret": 0}
    rxn = fc.parse_sxrxn([SXRXN])
    assert fc.txper_status(txn, dict(rxn, ok=98, timeout=0)) == "ok"
    assert fc.txper_status(txn, dict(rxn, timeout=1)) == "ok"  # idled out after the last frame
    assert fc.txper_status(txn, dict(rxn, ok=100, crc_bad=0, timeout=1)) == "ok"
    assert fc.txper_status(dict(txn, late=3), dict(rxn, timeout=0)) == "late"
    silent = dict(rxn, ok=0, crc_bad=0, hdr_err=0, wrong=0, dup=0, timeout=1)
    assert fc.txper_status(txn, silent) == "no frames+timeout"
    assert fc.txper_status(txn, dict(silent, wrong=5)) == "timeout"
    assert fc.txper_status(dict(txn, ret=-5), dict(rxn, timeout=0)).startswith("tx ret=-5")
    row = fc.txper_row(TCFG, dict(txn, late=3), rxn, "late")
    assert row["late"] == 3 and " 3 " in fc.format_txper_row(row)


def test_txper_status_timeout_only_when_nothing_arrived():
    txn = {"sent": 100, "count": 100, "len": 64, "late": 0, "ret": 0}
    rxn = fc.parse_sxrxn([SXRXN])
    assert fc.txper_status(txn, dict(rxn, ok=3, crc_bad=0, timeout=1)) == "ok"
    assert fc.txper_status(txn, dict(rxn, ok=0, crc_bad=1, timeout=1)) == "ok"
    assert fc.txper_status(txn, dict(rxn, ok=0, crc_bad=0, noise=40, timeout=1)) == "timeout"
    assert fc.txper_status(txn, dict(rxn, ok=0, crc_bad=0, timeout=0)) == "ok"


def test_txper_refuses_len_below_three():
    args = fc.build_parser().parse_args(["txper", "--len", "2"])
    with pytest.raises(fc.ToolError):
        fc.cmd_txper(args)
