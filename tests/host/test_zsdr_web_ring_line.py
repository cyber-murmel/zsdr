# SPDX-License-Identifier: GPL-3.0-or-later
"""The `ring` line of the zsdr-web firmware as the fault tests' idle check reads it (no board needed)."""

import zsdr_web_board as wb

IDLE = "ring off, free cells 36, free spill slots 64, inflight 0 B, headers free 72, MAC frames 0"
BUSY = "ring on, free cells 20, free spill slots 60, inflight 12032 B, headers free 50, MAC frames 3"


class FakeConsole:
    def __init__(self, *outputs):
        self.outputs = list(outputs)

    def shell(self, cmd):
        assert cmd == "ring"
        return self.outputs.pop(0) if len(self.outputs) > 1 else self.outputs[0]


def test_the_idle_line_parses_to_the_firmware_totals():
    assert wb.ring_state(IDLE) == wb.idle_state() == (36, 64, 0, 72, 0)


def test_a_busy_line_parses_and_is_not_idle():
    assert wb.ring_state(BUSY) == (20, 60, 12032, 50, 3)
    assert wb.ring_state(BUSY) != wb.idle_state()


def test_an_unattached_ring_has_no_state():
    assert wb.ring_state("ring not attached") is None


def test_wait_idle_returns_once_the_line_is_idle():
    text, idle = wb.wait_idle(FakeConsole(BUSY, IDLE), settle_s=5.0)
    assert idle and wb.ring_state(text) == wb.idle_state()


def test_wait_idle_gives_up_on_a_busy_line():
    _, idle = wb.wait_idle(FakeConsole(BUSY), settle_s=0.0)
    assert not idle


def test_no_configuration_overrides_what_the_idle_totals_assume():
    found = wb.config_overrides()
    assert not found, (f"{found} set a symbol that idle_state() of zsdr_web_board.py reads from the Kconfig default: "
                       "update idle_state()")
