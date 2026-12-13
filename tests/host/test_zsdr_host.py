# SPDX-License-Identifier: GPL-3.0-or-later
"""scripts/zsdr_host: the host plumbing shared by lora_cap.py and (later) flrc_cap.py, no
hardware. The serial port is a fake that echoes like the Zephyr shell; the app's commands in
these tests use another root (`sflrc`) than lora_cap.py's, to show that the root is a parameter."""

import re
import sys

import pytest

from conftest import REPO

sys.path.insert(0, str(REPO / "scripts"))
from zsdr_host import capture, rfswitch, shell, txcal  # noqa: E402

PROMPT = "uart:~$ "


class FakePort:
    """Echoes what it is sent, answers lines from a table, then the prompt."""

    def __init__(self, answers=None, echo=True):
        self.answers = answers or {}
        self.echo = echo
        self.rx = b""
        self.tx = b""
        self.lines = []

    def write(self, data):
        self.tx += data
        while b"\r" in self.tx:
            line, self.tx = self.tx.split(b"\r", 1)
            text = line.decode()
            self.lines.append(text)
            out = (text if self.echo else "") + "\r\n"
            if text:
                out += self.answers.get(text, "")
            self.rx += (out + PROMPT).encode()

    def read(self, n):
        out, self.rx = self.rx[:n], self.rx[n:]
        return out

    @property
    def in_waiting(self):
        return len(self.rx)

    def reset_input_buffer(self):
        self.rx = b""


def test_shell_command_returns_output_lines_without_echo_and_prompt():
    port = FakePort({"sflrc show": "show: a=1 b=0x10\r\nsecond\r\n"})
    sh = shell.Shell(port, root="sflrc")
    assert sh.command("sflrc show") == ["show: a=1 b=0x10", "second"]
    assert port.lines == ["sflrc show"]


def test_shell_sync_and_missing_prompt():
    sh = shell.Shell(FakePort())
    sh.sync()
    port = FakePort(echo=False)
    with pytest.raises(shell.ToolError, match="no prompt"):
        shell.Shell(port).finish("x", timeout=0.2)


def test_shell_refuses_long_and_multiline():
    sh = shell.Shell(FakePort())
    for line in ("x" * (shell.LINE_MAX + 1), "a\nb", "é"):
        with pytest.raises(shell.ToolError, match="short"):
            sh.command(line)


def test_shell_transmit_lines_need_verification_and_are_not_repeated():
    tx = re.compile(r"^sflrc\s+send\b")
    port = FakePort()
    sh = shell.Shell(port, root="sflrc", transmits=tx)
    with pytest.raises(shell.ToolError, match="read back"):
        sh.command("sflrc send 01")
    assert port.lines == []
    sh.verified = True
    sh.command("sflrc send 01")
    # echo lost: a line that transmits raises, it is not sent a second time
    port = FakePort(echo=False)
    sh = shell.Shell(port, transmits=tx)
    sh.verified = True
    with pytest.raises(shell.ToolError, match="no prompt"):
        sh.command("sflrc send 01", timeout=0.2)
    assert port.lines == ["sflrc send 01"]


def test_shell_resyncs_a_line_that_does_not_transmit(monkeypatch):
    monkeypatch.setattr(shell.time, "sleep", lambda s: None)

    class Flaky(FakePort):
        first = True

        def write(self, data):
            if self.first and data == b"\r" and self.tx:
                self.first = False
                self.echo = False  # this one is answered without echo, then the port heals
                super().write(data)
                self.echo = True
                return
            super().write(data)

    port = Flaky({"sflrc show": "ok\r\n"})
    sh = shell.Shell(port, log=lambda s: None)
    out = sh.command("sflrc show", timeout=0.3)
    assert out == ["ok"]
    assert port.lines.count("sflrc show") == 2


def test_shell_wait_for_keeps_bytes_for_finish():
    port = FakePort({"sflrc cap 5": "cap: running\r\ncap: done\r\n"})
    sh = shell.Shell(port)
    sh.start("sflrc cap 5")
    sh.wait_for("cap: running", 1.0)
    assert sh.finish("sflrc cap 5") == ["cap: running", "cap: done"]
    sh.start("sflrc cap 5")
    port2 = FakePort()
    with pytest.raises(shell.ToolError, match="no 'zzz'"):
        s2 = shell.Shell(port2)
        s2.start("x")
        s2.wait_for("zzz", 0.1)


def test_parse_kv():
    lines = ["a: x=1 y=0x1F z=-3 w=-31.5", "b: x=9"]
    assert shell.parse_kv(lines, "a:") == {"x": 1, "y": 0x1F, "z": -3, "w": "-31.5"}
    assert shell.parse_kv(lines, "c:") == {}


def test_json_and_capture_round_trip(tmp_path):
    meta = {"b": [1, 2], "a": {"x": None}}
    capture.write_json(str(tmp_path / "m.json"), meta)
    assert capture.read_json(str(tmp_path / "m.json")) == meta
    assert (tmp_path / "m.json").read_text().endswith("}\n")
    path = capture.write_capture(str(tmp_path / "run"), b"\x01\x02", {"k": 1})
    assert path == str(tmp_path / "run.cs16")
    assert (tmp_path / "run.cs16").read_bytes() == b"\x01\x02"
    assert capture.read_json(str(tmp_path / "run.json")) == {"k": 1, "cs16": "run.cs16"}


def test_write_csv_blanks_none_and_ignores_extra_keys(tmp_path):
    path = tmp_path / "r.csv"
    capture.write_csv(str(path), [{"a": 1, "b": None, "zz": 5}, {"a": 2, "b": 3}], ["a", "b"])
    assert path.read_text().splitlines() == ["a,b", "1,", "2,3"]


def seq_payload(seq, length):
    return bytes([seq & 0xFF]) + bytes(range(1, length))


def frame(seq, crc=True, length=4, payload=None):
    p = seq_payload(seq, length) if payload is None else payload
    return {"crc": crc, "payload": p, "len": len(p)}


def test_count_ok_counts_each_sequence_number_once():
    frames = [frame(0), frame(1), frame(1), frame(2, crc=False), frame(9),
              frame(3, payload=b"\x03\x09\x09\x09")]
    good, bad = capture.count_ok(frames, 5, lambda p: p[0], seq_payload)
    assert [f["payload"][0] for f in good] == [0, 1] and bad == 1
    assert capture.per(len(good), 5) == pytest.approx(0.6)


def test_count_ok_fixed_payload_up_to_sent():
    fixed = b"\xaa\xbb"
    frames = [frame(0, payload=fixed)] * 4 + [frame(0, payload=b"\x00\x00")]
    good, bad = capture.count_ok(frames, 3, lambda p: 0, None, fixed)
    assert len(good) == 3 and bad == 0


def test_per_and_mean_edge_cases():
    assert capture.per(0, 0) == 1.0 and capture.per(10, 10) == 0.0
    assert capture.mean([]) is None and capture.mean([1, 2]) == 1.5


def test_txcal_arithmetic():
    # carrier 53.5 kHz high at 2475 MHz, FEI -53500, sign -1
    assert txcal.new_ppb(0, -53500, 2475, -1) == 21616
    assert txcal.new_ppb(100, 0, 2475, -1, residual_hz=0) == 100
    n, mean, sd, sd_ppb = txcal.stats([10, 20, 30], 2500)
    assert (n, mean, sd) == (3, 20.0, 10.0) and sd_ppb == pytest.approx(4.0)
    assert txcal.stats([5], 2500)[2] == 0.0
    assert txcal.parse_cal_applied(["x", "cal: applied_ppb=-12 source=stored"]) == -12
    assert txcal.parse_cal_applied(["cal: none"]) is None


def test_txcal_store_uses_the_root_and_reads_back():
    port = FakePort({"sflrc cal set 500": "cal: saved 500\r\n",
                     "sflrc cal show": "cal: applied_ppb=500 source=stored\r\n"})
    txcal.store(shell.Shell(port), "sflrc", 500)
    assert port.lines == ["sflrc cal set 500", "sflrc cal show"]
    port = FakePort({"sflrc cal set 500": "cal: saved 500\r\n",
                     "sflrc cal show": "cal: applied_ppb=500 source=model\r\n"})
    with pytest.raises(shell.ToolError, match="not stored"):
        txcal.store(shell.Shell(port), "sflrc", 500)
    port = FakePort({"sflrc cal set 500": "cal: error -5\r\n"})
    with pytest.raises(shell.ToolError, match="failed"):
        txcal.store(shell.Shell(port), "sflrc", 500)


class Repl:
    """The C5's REPL: a prompt, and the path the select call asked for."""

    def __init__(self, dut_port=6, answer_load=None):
        self.rx = b">>> "
        self.dut_port, self.answer_load = dut_port, answer_load
        self.load = None

    def write(self, data):
        text = data.decode()
        m = re.search(r"load=(\d+)", text)
        if m:
            self.load = int(m.group(1))
        out = text
        if text.startswith("print"):
            ld = self.answer_load if self.answer_load is not None else self.load
            out += "PATH (%d, %d)\r\n" % (self.dut_port, ld)
        self.rx += (out + ">>> ").encode()

    def read(self, n):
        out, self.rx = self.rx[:n], self.rx[n:]
        return out

    def reset_input_buffer(self):
        self.rx = b""


def test_select_switch_uses_dut_and_load_parameters():
    assert rfswitch.select_switch(Repl(dut_port=3), "flrc", 3, (1, 2), 2) == (3, 2)
    assert 'dut="flrc"' in rfswitch.switch_lines("flrc", 2)[1]


def test_select_switch_refuses_a_load_and_a_wrong_path():
    with pytest.raises(shell.ToolError, match="load 9"):
        rfswitch.select_switch(Repl(), "flrc", 3, (1, 2), 9)
    with pytest.raises(shell.ToolError, match="RF switch path"):
        rfswitch.select_switch(Repl(dut_port=4), "flrc", 3, (1, 2), 2)
