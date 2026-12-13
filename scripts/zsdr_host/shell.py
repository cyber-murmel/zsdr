# SPDX-License-Identifier: GPL-3.0-or-later
"""The shell of an S3 app over its USB CDC-ACM port: open, one line out, output lines back up to
the prompt, timeouts. The port is any pyserial-like object (read, write, reset_input_buffer,
in_waiting), so tests use a fake."""

import re
import time

PROMPT = r"uart:~\$ $"
LINE_MAX = 200  # the apps' shells take 255; one short line
ANSI = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")
KV = re.compile(r"(\w+)=(\S+)")


class ToolError(Exception):
    """Something that stops the run: a bad frame, a timeout, a configuration mismatch."""


def squash(s):
    return re.sub(r"\s+", "", s)


def parse_kv(lines, prefix):
    """key=value pairs of the lines that start with prefix (numbers as int), merged."""
    out = {}
    for line in lines:
        if line.startswith(prefix):
            for k, v in KV.findall(line):
                if re.fullmatch(r"0x[0-9a-fA-F]+", v):
                    out[k] = int(v, 16)
                elif re.fullmatch(r"-?\d+", v):
                    out[k] = int(v)
                else:
                    out[k] = v
    return out


class Shell:
    """The shell over a pyserial-like port (read, write, reset_input_buffer).

    root is the app's shell command (`slora`, `sflrc`), for the subclass's own lines. transmits is
    a compiled regex of the lines that put something on air: such a line is refused until
    `verified` is set (the configuration was read back) and is never repeated after a resync.
    """

    def __init__(self, ser, prompt=PROMPT, log=None, root="", transmits=None):
        self.ser = ser
        self.prompt = re.compile(prompt)
        self.log = log or (lambda s: None)
        self.root = root
        self.transmits = transmits
        self.verified = False
        self._held = b""

    def _transmits(self, line):
        return bool(self.transmits and self.transmits.match(line))

    def _read_to_prompt(self, timeout, need=None, pre=b""):
        """Read until the text ends in the prompt, and holds the echo (squashed) in need."""
        buf = pre
        end = time.monotonic() + timeout
        while True:
            text = ANSI.sub("", buf.decode(errors="replace")).replace("\r", "")
            if self.prompt.search(text) and (need is None or need in squash(text)):
                return buf
            if time.monotonic() >= end:
                break
            buf += self.ser.read(4096)
        raise ToolError("no prompt (after the echo of %r) within %g s; got %r" %
                        (need, timeout, buf[-200:]))

    def sync(self, timeout=5.0):
        """An empty line, to find the prompt and drop what came before."""
        self.ser.write(b"\r")
        self._read_to_prompt(timeout)

    def command(self, line, timeout=10.0, check_echo=True):
        """Send one line and return the output lines (the echo and the prompt left out).

        A line that does not transmit is sent once more after a resync (an empty line, read to
        the prompt) when the echo or the prompt did not come: the shell can lose a character or
        be busy with the line before. A line that transmits is never repeated.
        """
        try:
            self.start(line)
            return self.finish(line, timeout, check_echo)
        except ToolError as e:
            if self._transmits(line) or str(e).startswith(("not one short", "refusing")):
                raise
            self.log("resync after: %s" % e)
            self._held = b""
            time.sleep(0.3)
            self.ser.reset_input_buffer()
            self.sync()
            self.start(line)
            return self.finish(line, timeout, check_echo)

    def start(self, line):
        """Send one line without waiting for its output; finish() collects it."""
        if len(line) > LINE_MAX or not line.isascii() or "\r" in line or "\n" in line:
            raise ToolError("not one short ASCII line: %r" % line[:60])
        if self._transmits(line) and not self.verified:
            raise ToolError("refusing to send before the configuration was read back: " + line)
        self.ser.reset_input_buffer()
        data = line.encode()
        for i in range(0, len(data), 32):
            self.ser.write(data[i:i + 32])
            time.sleep(0.002)
        self.ser.write(b"\r")

    def wait_for(self, text, timeout):
        """Read until text appears in the output of the line start() sent; the bytes read are
        kept for finish(). Raises ToolError on timeout."""
        buf = self._held
        end = time.monotonic() + timeout
        while text not in ANSI.sub("", buf.decode(errors="replace")):
            if time.monotonic() >= end:
                self._held = buf
                raise ToolError("no %r within %g s; got %r" % (text, timeout, buf[-200:]))
            # Return as soon as anything arrives: read(4096) waits out the whole port timeout
            # (0.1 s) and the send would follow the capture start that much late.
            buf += self.ser.read(max(1, self.ser.in_waiting))
        self._held = buf

    def finish(self, line, timeout=10.0, check_echo=True):
        """The output lines of the line start() sent (the echo and the prompt left out)."""
        raw = self._read_to_prompt(timeout, squash(line) if check_echo else None, self._held)
        self._held = b""
        text = ANSI.sub("", raw.decode(errors="replace")).replace("\r", "")
        lines = text.split("\n")
        want, acc, k = squash(line), "", 0
        while k < len(lines) and len(acc) < len(want):
            acc += squash(lines[k])
            k += 1
        if check_echo and not acc.endswith(want):
            raise ToolError("echo mismatch: sent %r, got %r" % (line, "".join(lines[:k])[:120]))
        out = [ln.strip() for ln in lines[k:]]
        if out and self.prompt.search(out[-1] + " "):
            out.pop()
        out = [ln for ln in out if ln]
        self.log("> %s" % line)
        for ln in out:
            self.log("  %s" % ln)
        return out


def open_shell(port, prompt=PROMPT, log=None, cls=Shell, **kw):
    """Open the port (115200, 0.1 s read timeout), sync to the prompt, return cls(ser, ...)."""
    import serial  # pyserial, only here so the framing code needs none

    ser = serial.Serial(port, 115200, timeout=0.1, rtscts=False, dsrdtr=False)
    sh = cls(ser, prompt, log, **kw)
    sh.sync()
    return sh


def open_serial_quiet(port):
    """A serial port opened without DTR and RTS: built unopened, both set low, then opened, so
    that a USB-Serial-JTAG chip sees no DTR-low/RTS-high glitch and is not reset."""
    import serial  # pyserial

    ser = serial.Serial()
    ser.port, ser.baudrate, ser.timeout = port, 115200, 0.1
    ser.rtscts = ser.dsrdtr = False
    ser.dtr = False
    ser.rts = False
    ser.open()
    return ser
