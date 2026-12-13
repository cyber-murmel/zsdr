# SPDX-License-Identifier: GPL-3.0-or-later
"""Acceptance margins of the zsdr-web stream checks (doc/dev/zsdr-web.md, "Acceptance margins").

Rate passes when |measured - requested| <= max(rel * requested, abs_sps). Loss flags and stream counter
gaps are counted separately; each may reach abs_events + rel_events * packets."""

from collections import namedtuple

Margins = namedtuple("Margins", "rate_rel rate_abs_sps loss_abs loss_rel gap_abs gap_rel")

# Board: the rate window of a 60 s run is steady, so 1 % is tight enough to see a regression.
RATE_REL_TOL = 0.01
# Board: at 1.25 MS/s 1 % is only 12.5 kS/s; 10 kS/s keeps a floor for a short window and the first packet.
RATE_ABS_TOL_SPS = 10000
# Mock and browser: a 5 s window with timer jitter, so the old 5 % stays.
RATE_REL_TOL_BROWSER = 0.05
# Board: one loss event per run is a stream startup effect (user decision 2026-12-10), two leave headroom.
LOSS_ABS = 2
# Board: about 2 events per 184k packets, the 60 s 2 MS/s run.
LOSS_REL = 1e-5

BOARD = Margins(RATE_REL_TOL, RATE_ABS_TOL_SPS, LOSS_ABS, LOSS_REL, LOSS_ABS, LOSS_REL)
# Mock: synthetic and deterministic, any loss or gap is a bug, so both stay exact.
MOCK = Margins(RATE_REL_TOL_BROWSER, 0, 0, 0.0, 0, 0.0)
# Board seen through the browser page: loose rate (5 s window), board loss allowance.
BROWSER_BOARD = Margins(RATE_REL_TOL_BROWSER, RATE_ABS_TOL_SPS, LOSS_ABS, LOSS_REL, LOSS_ABS, LOSS_REL)


def allowed(abs_events, rel_events, packets):
    """Events allowed in a run of `packets` data packets."""
    return abs_events + rel_events * packets


def check_stream(stats, requested_sps, packets, margins):
    """Failure strings (empty when the stream passes). stats has msps (MS/s), lost, gaps."""
    fails = []
    measured = stats["msps"] * 1e6
    tol = max(margins.rate_rel * requested_sps, margins.rate_abs_sps)
    if abs(measured - requested_sps) > tol:
        fails.append(f"rate {measured:.0f} S/s, requested {requested_sps:.0f}, tolerance {tol:.0f}")
    for key, a, r in (("lost", margins.loss_abs, margins.loss_rel), ("gaps", margins.gap_abs, margins.gap_rel)):
        lim = allowed(a, r, packets)
        if stats[key] > lim:
            fails.append(f"{key} {stats[key]} over {lim:.2f} allowed in {packets} packets")
    return fails
