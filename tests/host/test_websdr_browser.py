# SPDX-License-Identifier: GPL-3.0-or-later
"""The websdr page in headless Chromium (Playwright) against the mock server, or against a real board
(WEBSDR_URL=http://esdr<MAC>.local/; then the tone check is skipped unless WEBSDR_TONE_HZ is set).
Reads window.websdrStats after about 5 s: MS/s and loss within the margins of websdr_margins.py (strict on the mock), the peak at the tone bin.
Skipped when playwright is not importable.

Working command (NixOS, from the repository root):
  PW=$(nix-build '<nixpkgs>' -A playwright-driver.browsers --no-out-link)
  PLAYWRIGHT_BROWSERS_PATH=$PW PLAYWRIGHT_SKIP_VALIDATE_HOST_REQUIREMENTS=true \\
    nix-shell -p 'python3.withPackages(p:[p.playwright p.pytest p.websockets p.numpy])' \\
    --run 'python3 -m pytest -q tests/host/test_websdr_browser.py'
"""

import os
import re
import subprocess
import sys
import time

import pytest

from conftest import REPO
import websdr_margins as wm

pytest.importorskip("playwright")
from playwright.sync_api import sync_playwright  # noqa: E402

RATE = 2500000
N = 1024


@pytest.fixture(scope="module")
def target():
    url = os.environ.get("WEBSDR_URL")
    if url:
        tone = os.environ.get("WEBSDR_TONE_HZ")
        yield url, float(tone) if tone else None
        return
    pytest.importorskip("websockets")
    p = subprocess.Popen([sys.executable, str(REPO / "apps/websdr/tools/mock_server.py"), "--port", "0",
                          "--rate", str(RATE)], stdout=subprocess.PIPE, text=True)
    port = re.search(r":(\d+)/", p.stdout.readline()).group(1)
    yield f"http://127.0.0.1:{port}/", 125000.0
    p.terminate()
    p.wait(5)


def test_page_receives(target):
    url, tone = target
    with sync_playwright() as pw:
        try:
            browser = pw.chromium.launch()
        except Exception as e:  # no browser installed
            pytest.skip(f"no chromium: {str(e)[:100]}")
        page = browser.new_page()
        errors = []
        page.on("pageerror", lambda e: errors.append(str(e)))
        page.goto(url)
        time.sleep(5)
        s = page.evaluate("JSON.parse(JSON.stringify(window.websdrStats))")
        shot = os.environ.get("WEBSDR_SHOT")
        if shot:
            page.screenshot(path=shot)
        browser.close()
    assert not errors, errors
    assert s["error"] is None
    rate = s["ctx"]["rateHz"]
    assert rate > 0
    margins = wm.BROWSER_BOARD if os.environ.get("WEBSDR_URL") else wm.MOCK
    fails = wm.check_stream(s, rate, 0, margins)  # the page counts no packets: only the absolute allowance applies
    assert not fails, (fails, s)
    assert s["rows"] > 20
    if tone is not None:
        n = s["fftN"]
        assert abs(s["peakBin"] - (n // 2 + round(tone / rate * n))) <= 1, s
