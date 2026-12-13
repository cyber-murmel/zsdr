# SPDX-License-Identifier: GPL-3.0-or-later
"""The RF switch, set through the MicroPython REPL of the C5 that owns it (rfswitch.py there)."""

import re
import time

from .shell import ANSI, ToolError

PATH_RE = re.compile(r"PATH \((\d+), (\d+)\)")


def switch_lines(dut, load):
    return ["import rfswitch",
            'print("PATH", rfswitch.select(dut="%s", load=%d))' % (dut, load),
            'print("PATH", rfswitch.path())']


def _read_until_prompt(ser, wait):
    """Bytes read until they end in the REPL prompt (">>>"), at most wait s: (bytes, found)."""
    buf = b""
    end = time.monotonic() + wait
    while time.monotonic() < end:
        buf += ser.read(4096)
        if ANSI.sub("", buf.decode(errors="replace")).rstrip().endswith(">>>"):
            return buf, True
    return buf, False


def select_switch(ser, dut, dut_port, loads, load, timeout=5.0, log=None, prompt_wait=0.5,
                  boot_wait=3.0):
    """Put the RF switch on the radio `dut` (port number dut_port) and an S3 (load port `load`,
    one of `loads`) through the C5's MicroPython REPL on ser, read the path back with a second
    call, and return it.

    A bare CR first: the REPL answers with a prompt within prompt_wait s. Only without one a
    Ctrl-C goes out, and if the chip had printed anything meanwhile (boot text) it gets up to
    boot_wait s to reach the prompt. Then plain REPL lines, one at a time (no raw REPL). Raises
    ToolError if there is no prompt, if either answer is not (dut_port, load) or the REPL does
    not answer.
    """
    if load not in loads:
        raise ToolError("RF switch load %r: only %s" % (load, tuple(loads)))
    want_path = (dut_port, load)
    log = log or (lambda s: None)
    ser.write(b"\r\n")
    buf, ok = _read_until_prompt(ser, prompt_wait)
    if not ok:
        ser.write(b"\x03")
        more, ok = _read_until_prompt(ser, boot_wait if buf else prompt_wait)
        buf += more
        if not ok:
            raise ToolError("RF switch REPL: no prompt (CR, then Ctrl-C); got %r" % buf[-200:])
    ser.reset_input_buffer()
    seen = []
    for line in switch_lines(dut, load):
        ser.write(line.encode() + b"\r\n")
        buf = b""
        end = time.monotonic() + timeout
        want = line.startswith("print")
        while time.monotonic() < end:
            buf += ser.read(4096)
            text = ANSI.sub("", buf.decode(errors="replace"))
            m = PATH_RE.search(text)
            if (want and m) or (not want and text.rstrip().endswith(">>>")):
                break
        else:
            raise ToolError("RF switch REPL: no answer to %r within %g s; got %r" %
                            (line, timeout, buf[-200:]))
        log("switch> %s" % line)
        if want:
            seen.append((int(m.group(1)), int(m.group(2))))
    if seen != [want_path, want_path]:
        raise ToolError("RF switch path is %s after select and read-back, wanted %s twice" %
                        (seen, want_path))
    return seen[-1]
