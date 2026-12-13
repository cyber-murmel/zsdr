# SPDX-License-Identifier: GPL-3.0-or-later
"""The crystal calibration of an S3 transmitter from a receiver's frequency error: the ppb
arithmetic and the `<root> cal` shell lines (`slora cal show`, `slora cal set N`)."""

import re

from .shell import ToolError

CAL_APPLIED = re.compile(r"^cal:\s+applied_ppb=(-?\d+)\b")
CAL_ERROR = re.compile(r"^cal:\s")
CAL_SOURCE = re.compile(r"^cal:\s+applied_ppb=-?\d+\s+source=(\w+)")


def parse_cal_applied(lines):
    """ppb of the `cal: applied_ppb=N ...` line of `<root> cal show`, None without one."""
    for line in lines:
        m = CAL_APPLIED.match(line.strip())
        if m:
            return int(m.group(1))
    return None


def new_ppb(old_ppb, mean_fei_hz, freq_mhz, sign, residual_hz=0):
    """The ppb to store: old_ppb plus the crystal's carrier error, in ppb of the carrier.

    The carrier error is sign * mean_fei_hz; the PLL's residual_hz (LO minus asked) is part of it
    and not the crystal's, so it is taken off."""
    err_hz = sign * mean_fei_hz - residual_hz
    return int(round(old_ppb + err_hz / (float(freq_mhz) * 1e6) * 1e9))


def stats(fei, freq_mhz):
    """(n, mean_hz, sd_hz, sd_ppb) of the FEI values (sample sd, 0 for one value)."""
    n = len(fei)
    mean = sum(fei) / n
    sd = (sum((v - mean) ** 2 for v in fei) / (n - 1)) ** 0.5 if n > 1 else 0.0
    return n, mean, sd, sd / (float(freq_mhz) * 1e6) * 1e9


def store(tx, root, new):
    """`<root> cal set`, then read `<root> cal show` back: ToolError on any `cal:` error line, a
    source other than stored or another value. (Replaces any temperature model: points=0.)"""
    saved = False
    for line in tx.command("%s cal set %d" % (root, new)):
        line = line.strip()
        if line.startswith("cal: saved "):
            saved = True
        elif CAL_ERROR.match(line):
            raise ToolError("`%s cal set %d` failed: %s" % (root, new, line))
    if not saved:
        raise ToolError("`%s cal set %d` gave no `cal: saved` line" % (root, new))
    lines = tx.command("%s cal show" % root)
    got = parse_cal_applied(lines)
    m = next((CAL_SOURCE.match(x.strip()) for x in lines if CAL_SOURCE.match(x.strip())), None)
    if got != new or m is None or m.group(1) != "stored":
        raise ToolError("`%s cal set %d` read back applied_ppb=%s source=%s, not stored" %
                        (root, new, got, m.group(1) if m else None))
