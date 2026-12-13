# SPDX-License-Identifier: GPL-3.0-or-later
"""Board console of the zsdr-web fault tests: the Zephyr shell on UART0 of the board, a CP2102N on the ROC. One
console lives for the whole pytest session (Console), because opening the port POWERON-resets the board.
ZSDR_WEB_CONSOLE=roc enables it; zsdr_web_uart_console.py is copied to the ROC and run there over ssh."""

import os
import re
import select
import socket
import subprocess
import time
from pathlib import Path
from urllib.parse import urlparse

ENABLED = os.environ.get("ZSDR_WEB_CONSOLE") == "roc"
ROC = os.environ.get("ZSDR_WEB_ROC", "nixos@roc-rk3328-cc.local")
REMOTE_SCRIPT = "/tmp/zsdr_web_uart_console.py"
APP = Path(__file__).resolve().parents[2] / "apps/zsdr-web"
# The line of cmd_ring() in apps/zsdr-web/src/ring.c (since 0a3fa2c4, which split "free slots" in cells and spill
# slots).
RING_LINE = re.compile(r"ring (on|off), free cells (\d+), free spill slots (\d+), inflight (\d+) B, "
                       r"headers free (\d+), MAC frames (-?\d+)")
READY_S = 90.0
NET_S = 90.0
SSH = ["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=5"]


class Console:
    """Long-lived shell session: one reset at open, then commands without touching the port again."""

    def __init__(self, url):
        here = Path(__file__).parent / "zsdr_web_uart_console.py"
        subprocess.run(["scp", "-q", "-o", "BatchMode=yes", str(here), f"{ROC}:{REMOTE_SCRIPT}"], check=True,
                       timeout=30)
        self.proc = subprocess.Popen(SSH + [ROC, f"python3 {REMOTE_SCRIPT}"], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, text=False)
        self.buf = b""
        self.read_until(b"READY\n", READY_S)
        self.wait_net(url)

    def read_until(self, marker, timeout):
        """Text up to marker; the marker is consumed."""
        end = time.time() + timeout
        fd = self.proc.stdout.fileno()
        while marker not in self.buf:
            left = end - time.time()
            if left <= 0 or not select.select([fd], [], [], left)[0]:
                raise TimeoutError(f"no {marker!r} from the console in {timeout} s, got {self.buf[-200:]!r}")
            chunk = os.read(fd, 4096)
            if not chunk:
                raise ConnectionError("console ssh closed")
            self.buf += chunk
        text, _, self.buf = self.buf.partition(marker)
        return text.decode("utf-8", "replace")

    @staticmethod
    def wait_net(url):
        """Wait until the board accepts TCP connections on its URL after the reset."""
        u = urlparse(url if "://" in url else "http://" + url)
        end = time.time() + NET_S
        while True:
            try:
                socket.create_connection((u.hostname, u.port or 80), 2).close()
                return
            except OSError:
                if time.time() > end:
                    raise
                time.sleep(1)

    def shell(self, cmd):
        self.proc.stdin.write(cmd.encode() + b"\n")
        self.proc.stdin.flush()
        return self.read_until(b"\nEND\n", 20)

    def close(self):
        self.proc.stdin.close()
        self.proc.wait(timeout=10)


def kconfig_default(symbol):
    """The default of an int symbol in apps/zsdr-web/Kconfig, which no board configuration overrides."""
    m = re.search(rf"^config {symbol}\n(?:\t.*\n)*?\tdefault (\d+)", (APP / "Kconfig").read_text(), re.M)
    return int(m.group(1))


# What idle_state() takes as given: nothing in apps/zsdr-web sets them, so the Kconfig defaults are the build's values.
IDLE_ASSUMES = ("ZSDR_WEB_STAGING", "ZSDR_WEB_STAGING_CELLS", "ZSDR_WEB_SPILL", "ZSDR_WEB_SPILL_SLOTS")


def config_overrides():
    """(file, symbol) of every place under apps/zsdr-web that sets a symbol of IDLE_ASSUMES."""
    found = []
    for path in sorted(APP.rglob("*")):
        if path.is_file() and path.suffix in (".conf", ".overlay", ".yaml", ".cmake", ".txt", ".defconfig"):
            text = path.read_text(errors="replace")
            found += [(path.relative_to(APP), sym) for sym in IDLE_ASSUMES if re.search(rf"\b{sym}\b", text)]
    return found


def idle_state():
    """What an idle `ring` shows: (free cells, free spill slots, inflight bytes, free headers, MAC frames), taken from
    the firmware's own constants: the Kconfig defaults of the cells and the spill slots, NHDR of ring.c."""
    nhdr = int(re.search(r"^#define NHDR\s+(\d+)U", (APP / "src/ring.c").read_text(), re.M).group(1))
    return kconfig_default("ZSDR_WEB_STAGING_CELLS"), kconfig_default("ZSDR_WEB_SPILL_SLOTS"), 0, nhdr, 0


def ring_state(text):
    """(free cells, free spill slots, inflight bytes, free headers, MAC frames) of a `ring` output, None while the
    ring is not attached."""
    m = RING_LINE.search(text)
    return tuple(int(g) for g in m.groups()[1:]) if m else None


def wait_idle(console, settle_s=5.0):
    """Poll `ring` until all cells, spill slots and headers are free and nothing is in flight or held by the MAC; return
    the last output and whether it got so."""
    deadline = time.time() + settle_s
    while True:
        text = console.shell("ring")
        state = ring_state(text)
        if state is None and "ring not attached" in text:
            return text, True
        if state == idle_state():
            return text, True
        if time.time() > deadline:
            return text, False
        time.sleep(0.5)
