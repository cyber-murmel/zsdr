# SPDX-License-Identifier: GPL-3.0-or-later
"""End to end on a real board, JS page and Qt page the same way: headless Chromium loads the page that
apps/zsdr-web/tools/board_proxy.py serves from the local dist and takes the stream of the board at 2.5 MS/s with
the default settings (FFT 1024, 60 rows/s). Read through the hooks of window.zsdr only. Checks, over RUN_S seconds:
the waterfall gets 60 rows/s, the page discards no message (rx_discarded_messages stays 0: the page drops messages
when its workers fall behind), the stream has no gap or loss, and the load figures of the Qt page are no worse than
those of the JS page measured the same way. Skipped unless ZSDR_WEB_URL names the board (http://host/).

Environment: ZSDR_WEB_URL (the board), ZSDR_E2E_SECS (run length, default 60).
Working command (NixOS, from the repository root, inside the zsdr-qt shell; the board takes one client at a time):
  PW=$(nix-build '<nixpkgs>' -A playwright-driver.browsers --no-out-link)
  PLAYWRIGHT_BROWSERS_PATH=$PW PLAYWRIGHT_SKIP_VALIDATE_HOST_REQUIREMENTS=true ZSDR_WEB_URL=http://BOARD/ \\
    nix-shell web/zsdr-qt/shell.nix --run 'python3 -m pytest -q -s tests/host/test_zsdr_web_board_e2e.py'"""

import os
import socket
import subprocess
import sys
import time
from urllib.parse import urlparse

import pytest

from conftest import REPO
from host_load_probe import HOST_PROBE_INIT, describe, host_slowdown_between
from zsdr_web_dist import build_dist

pytest.importorskip("playwright")
pytest.importorskip("aiohttp")
from playwright.sync_api import sync_playwright  # noqa: E402

BOARD_URL = os.environ.get("ZSDR_WEB_URL", "")
pytestmark = pytest.mark.skipif(not BOARD_URL, reason="no board: set ZSDR_WEB_URL=http://<board>/")

APPS = ("zsdr-web", "zsdr-qt")
RUN_S = float(os.environ.get("ZSDR_E2E_SECS", "60"))
RATE_SPS = 2500000
ROWS_PER_S = 60
ROWS_TOLERANCE = 0.98          # of the wanted rows/s; the count and the clock are two reads, a row is 1/60 s
LOAD_TIMEOUT_MS = 90000        # the Qt app loads about 30 MB of wasm
SETTLE_S = 3                   # the first seconds after the first row are start-up work, not the steady state
PROXY_START_S = 20
PROXY_STOP_S = 5
LOAD_FIELDS = ("late_mean_ms", "late_max_ms")
LATE_SLACK_MS = 5              # Qt may be this much later than JS per thread before it counts as worse
GL_ARGS = ["--use-angle=swiftshader", "--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"]
VIEWPORTS = {"zsdr-web": None, "zsdr-qt": {"width": 960, "height": 800}}   # the Qt banner of gpu_check.js needs room
MEASURED = {}                  # app -> result, so the comparison test reuses the runs of the others


def free_port():
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def start_proxy(board_host, dist):
    """board_proxy.py serving `dist` in front of the board; returns (process, url of the page)."""
    port = free_port()
    proc = subprocess.Popen([sys.executable, str(REPO / "apps/zsdr-web/tools/board_proxy.py"), board_host,
                             "--port", str(port), "--www", str(dist)], stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    deadline = time.time() + PROXY_START_S
    while time.time() < deadline:
        try:
            socket.create_connection(("127.0.0.1", port), 1).close()
            return proc, f"http://127.0.0.1:{port}/"
        except OSError:
            time.sleep(0.2)
    proc.terminate()
    raise RuntimeError("board_proxy.py did not come up")


def stop(proc):
    proc.terminate()
    try:
        proc.wait(PROXY_STOP_S)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait(PROXY_STOP_S)


def read_state(page):
    return page.evaluate("""() => ({ wall_ms: Date.now(), rows: window.zsdr.rows,
        discarded: window.zsdr.rx_discarded_messages, stats: JSON.parse(JSON.stringify(window.zsdr.stats)),
        load: JSON.parse(JSON.stringify(window.zsdr.load)) })""")


def measure(playwright, app, board_host):
    """Load the page cold, wait for the first row, then run RUN_S seconds; the figures of the run."""
    dist = build_dist(app)
    proxy, url = start_proxy(board_host, dist)
    try:
        browser = playwright.chromium.launch(args=GL_ARGS)
    except Exception as error:   # no browser installed
        stop(proxy)
        pytest.skip(f"no chromium: {str(error)[:100]}")
    try:
        page = browser.new_page(viewport=VIEWPORTS[app])
        page.add_init_script(HOST_PROBE_INIT)
        errors = []
        page.on("pageerror", lambda error: errors.append(str(error)))
        transferred = [0]
        page.on("response", lambda response: transferred.__setitem__(
            0, transferred[0] + int(response.headers.get("content-length", "0"))))
        started = time.time()
        page.goto(f"{url}#rate={RATE_SPS}&running=1")
        page.wait_for_function("window.zsdr && window.zsdr.rows > 0", timeout=LOAD_TIMEOUT_MS)
        first_row_s = time.time() - started
        time.sleep(SETTLE_S)
        first = read_state(page)
        time.sleep(RUN_S)
        last = read_state(page)
        slowdown = host_slowdown_between(page, first["wall_ms"], last["wall_ms"])
        seconds = (last["wall_ms"] - first["wall_ms"]) / 1000
        result = {"app": app, "rows_per_s": (last["rows"] - first["rows"]) / seconds, "seconds": seconds,
                  "discarded": last["discarded"], "stats": last["stats"], "load": last["load"],
                  "first_row_s": first_row_s, "transferred_mb": transferred[0] / 1e6, "errors": errors,
                  "host": describe(slowdown)}
        print(f"\n[{app}] {result['rows_per_s']:.1f} rows/s over {seconds:.0f} s, discarded {result['discarded']}, "
              f"first row {first_row_s:.1f} s, {result['transferred_mb']:.1f} MB loaded, "
              f"loss {last['stats'].get('loss')} gaps {last['stats'].get('gaps')}, {result['host']}\n"
              f"[{app}] load {result['load']}")
        return result
    finally:
        browser.close()
        stop(proxy)


@pytest.fixture(scope="module")
def playwright_driver():
    with sync_playwright() as pw:
        yield pw


@pytest.fixture(scope="module")
def board_host():
    return urlparse(BOARD_URL).hostname


def measured(playwright_driver, app, board_host):
    if app == "zsdr-qt" and not os.environ.get("QT_HOST_PATH"):
        pytest.skip("run inside nix-shell web/zsdr-qt/shell.nix")
    if app not in MEASURED:
        MEASURED[app] = measure(playwright_driver, app, board_host)
    return MEASURED[app]


@pytest.mark.parametrize("app", APPS)
def test_waterfall_gets_60_rows_per_s_and_the_page_discards_nothing(playwright_driver, board_host, app):
    result = measured(playwright_driver, app, board_host)
    assert result["errors"] == [], result["errors"]
    assert result["rows_per_s"] >= ROWS_PER_S * ROWS_TOLERANCE, result
    assert result["discarded"] == 0, result
    stats = result["stats"]
    assert stats["rate_hz"] == RATE_SPS, stats
    assert stats["loss"] == 0 and stats["gaps"] == 0, stats


def test_qt_load_is_no_worse_than_the_js_page(playwright_driver, board_host):
    js = measured(playwright_driver, "zsdr-web", board_host)
    qt = measured(playwright_driver, "zsdr-qt", board_host)
    assert qt["first_row_s"] <= js["first_row_s"] + 15, (js["first_row_s"], qt["first_row_s"])   # 30 MB of wasm
    for thread in ("net", "dsp", "main"):
        for field in LOAD_FIELDS:
            assert qt["load"][thread][field] <= js["load"][thread][field] + LATE_SLACK_MS, (
                thread, field, js["load"][thread], qt["load"][thread], js["host"], qt["host"])
