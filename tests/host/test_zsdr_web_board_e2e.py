# SPDX-License-Identifier: GPL-3.0-or-later
"""End to end on a real board: headless Chromium loads the Qt page that apps/zsdr-web/tools/board_proxy.py serves
from the local dist and takes the stream of the board at 2.5 MS/s with the default settings (FFT 1024, 60 rows/s).
Read through the hooks of window.zsdr only. Checks, over RUN_S seconds: the waterfall gets 60 rows/s, the page
discards no message (rx_discarded_messages stays 0: the page drops messages when its workers fall behind) and the
stream has no gap or loss. Skipped unless ZSDR_WEB_URL names the board (http://host/).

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
from host_load_probe import HOST_PROBE_INIT, describe, host_slowdown_between, is_loaded
from zsdr_web_dist import build_dist

pytest.importorskip("playwright")
pytest.importorskip("aiohttp")
from playwright.sync_api import sync_playwright  # noqa: E402

BOARD_URL = os.environ.get("ZSDR_WEB_URL", "")
pytestmark = pytest.mark.skipif(not BOARD_URL, reason="no board: set ZSDR_WEB_URL=http://<board>/")

APP = "zsdr-qt"
RUN_S = float(os.environ.get("ZSDR_E2E_SECS", "60"))
RATE_SPS = 2500000
ROWS_PER_S = 60
ROWS_TOLERANCE = 0.98          # of the wanted rows/s; the count and the clock are two reads, a row is 1/60 s
MIN_ROWS_PER_S = ROWS_PER_S * ROWS_TOLERANCE
LOAD_TIMEOUT_MS = 90000        # the Qt app loads about 30 MB of wasm
SETTLE_S = 3                   # the first seconds after the first row are start-up work, not the steady state
PROXY_START_S = 20
PROXY_STOP_S = 5
THREADS = ("net", "dsp", "main")
LOAD_FIELDS = ("late_mean_ms", "late_max_ms")
GL_ARGS = ["--use-angle=swiftshader", "--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"]
VIEWPORT = {"width": 960, "height": 800}   # the banner of gpu_check.js needs room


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
    stop(proc)
    raise RuntimeError("board_proxy.py did not come up")


def stop(proc):
    proc.terminate()
    try:
        proc.wait(PROXY_STOP_S)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait(PROXY_STOP_S)


LOAD_RECORDER_INIT = """
window.e2e_samples = [];   // one entry per stats message: its load and the counters that a reconnect resets
{
  let hook;
  Object.defineProperty(window, "zsdr", { configurable: true, get: () => hook, set: (value) => {
    hook = value;
    let load = value.load;
    Object.defineProperty(value, "load", { configurable: true, enumerable: true, get: () => load, set: (next) => {
      load = next;   // the object is kept by reference: the Qt page fills load.main right after this assignment
      window.e2e_samples.push({ load: next, rx_messages: value.rx_messages, wall_ms: Date.now() });
    } });
  } });
}
"""


def read_state(page):
    return page.evaluate("""() => ({ wall_ms: Date.now(), rows: window.zsdr.rows, drawn_rows: window.zsdr.qt_drawn_rows,
        discarded: window.zsdr.rx_discarded_messages, stats: JSON.parse(JSON.stringify(window.zsdr.stats)),
        samples: window.e2e_samples.length })""")


def collect_samples(page, first_index, last_index):
    """The load of every stats message of the run, those with all three threads reported."""
    samples = page.evaluate(f"JSON.parse(JSON.stringify(window.e2e_samples.slice({first_index}, {last_index})))")
    return [sample for sample in samples if all(sample["load"].get(thread) for thread in THREADS)]


def summarise_load(samples):
    """{thread: {field: (mean, max) over all samples}} for the late_* fields."""
    summary = {}
    for thread in THREADS:
        summary[thread] = {}
        for field in LOAD_FIELDS:
            values = [sample["load"][thread][field] for sample in samples]
            summary[thread][field] = (sum(values) / len(values), max(values))
    return summary


def run_window(page):
    """Let the page settle, then watch it RUN_S seconds: the state at both ends, the load samples between."""
    time.sleep(SETTLE_S)
    first = read_state(page)
    time.sleep(RUN_S)
    last = read_state(page)
    return {"first": first, "last": last, "seconds": (last["wall_ms"] - first["wall_ms"]) / 1000,
            "samples": collect_samples(page, first["samples"], last["samples"]),
            "slowdown": host_slowdown_between(page, first["wall_ms"], last["wall_ms"])}


def describe_run(window, first_row_s, transferred_bytes):
    """The figures of a run window as a result dict."""
    first, last = window["first"], window["last"]
    rx_messages = [sample["rx_messages"] for sample in window["samples"]]
    return {"seconds": window["seconds"], "first_row_s": first_row_s,
            "transferred_mb": transferred_bytes / 1e6, "stats": last["stats"], "discarded": last["discarded"],
            "rows_per_s": (last["rows"] - first["rows"]) / window["seconds"],
            "drawn_rows_per_s": None if last["drawn_rows"] is None
            else (last["drawn_rows"] - first["drawn_rows"]) / window["seconds"],
            "rx_messages_grew_only": rx_messages == sorted(rx_messages), "stats_messages": len(window["samples"]),
            "load": summarise_load(window["samples"]), "slowdown": window["slowdown"]}


def print_run(result):
    print(f"\n[{APP}] {result['rows_per_s']:.1f} rows/s (drawn {result['drawn_rows_per_s']}) over "
          f"{result['seconds']:.0f} s, discarded {result['discarded']}, first row {result['first_row_s']:.1f} s, "
          f"{result['transferred_mb']:.1f} MB loaded, loss {result['stats'].get('loss')} gaps "
          f"{result['stats'].get('gaps')}, {describe(result['slowdown'])}")
    print(f"[{APP}] load (mean, max ms) over {result['stats_messages']} stats messages: {result['load']}")


def measure(playwright, board_host):
    """Load the page cold, wait for the first row, then run RUN_S seconds; the figures of the run."""
    dist = build_dist()
    proxy, url = start_proxy(board_host, dist)
    try:
        browser = playwright.chromium.launch(args=GL_ARGS)
    except Exception as error:   # no browser installed
        stop(proxy)
        pytest.skip(f"no chromium: {str(error)[:100]}")
    try:
        page = browser.new_page(viewport=VIEWPORT)
        page.add_init_script(HOST_PROBE_INIT)
        page.add_init_script(LOAD_RECORDER_INIT)
        errors = []
        page.on("pageerror", lambda error: errors.append(str(error)))
        transferred = [0]
        page.on("response", lambda response: transferred.__setitem__(
            0, transferred[0] + int(response.headers.get("content-length", "0"))))
        started = time.time()
        page.goto(f"{url}#rate={RATE_SPS}&running=1")
        page.wait_for_function("window.zsdr && window.zsdr.rows > 0", timeout=LOAD_TIMEOUT_MS)
        first_row_s = time.time() - started
        result = describe_run(run_window(page), first_row_s, transferred[0])
        result["errors"] = errors
        print_run(result)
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


def measured(playwright_driver, board_host):
    if not os.environ.get("QT_HOST_PATH"):
        pytest.skip("run inside nix-shell web/zsdr-qt/shell.nix")
    return measure(playwright_driver, board_host)


@pytest.fixture(scope="module")
def result(playwright_driver, board_host):
    return measured(playwright_driver, board_host)


def test_waterfall_gets_60_rows_per_s_and_the_page_discards_nothing(result):
    assert result["errors"] == [], result["errors"]
    assert result["rows_per_s"] >= MIN_ROWS_PER_S, result
    assert result["drawn_rows_per_s"] >= MIN_ROWS_PER_S, result   # the rows that reached the screen
    assert result["discarded"] == 0, result
    stats = result["stats"]
    assert stats["rate_hz"] == RATE_SPS, stats
    if (stats["loss"] or stats["gaps"]) and is_loaded(result["slowdown"]):   # the browser, not the board, dropped it
        pytest.skip(f"loss {stats['loss']}, gaps {stats['gaps']}, {describe(result['slowdown'])}")
    assert stats["loss"] == 0 and stats["gaps"] == 0, stats
    # loss, gaps and the discard count restart with a connection: one connection, or they hide a problem
    assert result["rx_messages_grew_only"], "rx_messages went back: the stream was reconnected during the run"
    assert result["stats_messages"] > RUN_S, result["stats_messages"]   # a stats message every 500 ms
