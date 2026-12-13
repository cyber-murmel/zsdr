# SPDX-License-Identifier: GPL-3.0-or-later
"""Board console of the websdr fault tests: Zephyr shell commands over SSH (exec = shell command, see
doc/dev/network-services.md). WEBSDR_SSH names the target ([user@]host); unset means no console."""

import os
import re
import subprocess
import time

SSH = os.environ.get("WEBSDR_SSH")
SLOTS = 256  # NSLOT in apps/websdr/src/ring.c
RING_LINE = re.compile(r"ring (on|off), free slots (\d+), inflight (\d+) B")


def shell(cmd, timeout=15):
    """Run one shell command on the board, return its output."""
    out = subprocess.run(["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=5", SSH, cmd], capture_output=True,
                         text=True, timeout=timeout, check=True)
    return out.stdout


def ring_state(text):
    """(free slots, inflight bytes) of a `ring` output, None while the ring is not attached."""
    m = RING_LINE.search(text)
    return (int(m.group(2)), int(m.group(3))) if m else None


def wait_idle(settle_s=5.0):
    """Poll `ring` until all slots are free and nothing is in flight; return the last output and whether it got so."""
    deadline = time.time() + settle_s
    while True:
        text = shell("ring")
        state = ring_state(text)
        if state is None and "ring not attached" in text:
            return text, True
        if state == (SLOTS, 0):
            return text, True
        if time.time() > deadline:
            return text, False
        time.sleep(0.5)
