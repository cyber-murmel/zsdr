# SPDX-License-Identifier: GPL-3.0-or-later
"""Stream check of a real board: delivered rate, loss flags and counter gaps within the acceptance margins of
zsdr_web_margins.py. Skipped unless ZSDR_WEB_URL names the board (http://host/ or ws://host/iq).
ZSDR_WEB_SECS sets the duration per rate (default 60 s). Loss positions print with -s or on failure."""

import os
import sys

import pytest

from conftest import REPO
import zsdr_web_margins as wm

pytest.importorskip("websockets")
sys.path.insert(0, str(REPO / "apps/zsdr-web/tools"))
import ws_probe  # noqa: E402

URL = os.environ.get("ZSDR_WEB_URL")
SECS = float(os.environ.get("ZSDR_WEB_SECS", "60"))


@pytest.mark.skipif(not URL, reason="no board: set ZSDR_WEB_URL=http://<board>/")
@pytest.mark.parametrize("msps", [1.25, 2.0, 2.5])
def test_stream_within_margins(msps):
    rate = round(msps * 1e6)
    r = ws_probe.probe(URL, SECS, rate)
    print(ws_probe.summary(r))
    fails = wm.check_stream({"msps": r["msps"], "lost": r["lost"], "gaps": r["gaps"]}, rate, r["packets"], wm.BOARD)
    assert not fails, f"{fails}; lossat {r['loss_at']} gapat {r['gap_at']}"
