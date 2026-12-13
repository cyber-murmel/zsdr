# SPDX-License-Identifier: GPL-3.0-or-later
"""Soak test of zsdr-web and zsdr-qt against a real board: static files, page loads, reloads, control churn,
several tabs, abrupt client death and a long run per rate. Skipped unless ZSDR_WEB_URL names the board (http://host/).
Each test records a compact summary in the results JSON (ZSDR_SOAK_RESULTS, default the system temp dir); the
hard assertions are about stability (no error, no hang, recovery), loss numbers are data.

Environment (seconds unless noted; every duration and count is multiplied by ZSDR_SOAK, default 1):
  ZSDR_WEB_URL      http://<board>/ (the page and /info, /iq come from there)
  ZSDR_SOAK           multiplier for the repeat counts and the long-run duration
  ZSDR_FILE_ROUNDS    rounds of the static file checks (3)       ZSDR_COLD_LOADS    cold loads (3)
  ZSDR_RELOADS        reloads while streaming (5)                ZSDR_CHURN_STEPS   control changes (12)
  ZSDR_RATE_SECS      browser run per rate (20)                  ZSDR_PROBE_SECS    plain websocket run per rate (5)
  ZSDR_ROW_WAIT_S     time allowed until rows advance (15)       ZSDR_RECOVER_S     time allowed for recovery (30)
  ZSDR_RATES          comma list of rates in MS/s (2,10,20,40)   ZSDR_BOARD_HOST    ping target (host of the URL)
  ZSDR_PAGE_URL      load the zsdr-web page from here (board_proxy.py serving the local dist) instead of the board;
                     the zsdr-qt page always comes from a board_proxy.py of its own in front of the board

Working command (NixOS, from the repository root; the dist is built when clang and wasm-ld are present):
  PW=$(nix-build '<nixpkgs>' -A playwright-driver.browsers --no-out-link)
  PLAYWRIGHT_BROWSERS_PATH=$PW PLAYWRIGHT_SKIP_VALIDATE_HOST_REQUIREMENTS=true ZSDR_WEB_URL=http://BOARD/ \\
    nix-shell -p 'python3.withPackages(p:[p.playwright p.pytest p.aiohttp p.websockets])' --run \\
    'python3 -m pytest -q tests/host/test_zsdr_web_board.py'
The headless browser renders with software GL, so at high rates the host is a bottleneck of its own: every
long run records the host CPU load and the page's DSP load, to tell browser loss from board loss."""

import gzip
import http.client
import json
import os
import random
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from urllib.parse import urlparse

import pytest

from conftest import REPO
from zsdr_web_cdp import CdpBrowser
from zsdr_web_dist import build_dist

pytest.importorskip("playwright")
pytest.importorskip("websockets")
from playwright.sync_api import Error as PlaywrightError  # noqa: E402
from playwright.sync_api import sync_playwright  # noqa: E402

sys.path.insert(0, str(REPO / "apps/zsdr-web/tools"))
import install_www  # noqa: E402
# the helpers that both pages share with the other browser tests: the Qt page is driven through window.zsdr
from test_zsdr_web_board_e2e import start_proxy, stop  # noqa: E402
from test_zsdr_web_browser import APPS, LOAD_TIMEOUT_MS, VIEWPORTS, select_rate, tune_mhz  # noqa: E402
from test_zsdr_web_stability import select_fft, select_gain  # noqa: E402

BOARD_URL = os.environ.get("ZSDR_WEB_URL", "")
PAGE_URL = os.environ.get("ZSDR_PAGE_URL", BOARD_URL)
# ^ where the page is loaded from (apps/zsdr-web/tools/board_proxy.py)
pytestmark = [pytest.mark.skipif(not BOARD_URL, reason="no board: set ZSDR_WEB_URL=http://<board>/"),
              pytest.mark.usefixtures("dist_built")]

GL_ARGS = ["--use-angle=swiftshader", "--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"]
SOAK = float(os.environ.get("ZSDR_SOAK", "1"))
FILE_ROUNDS = max(1, round(float(os.environ.get("ZSDR_FILE_ROUNDS", "3")) * SOAK))
COLD_LOADS = max(1, round(float(os.environ.get("ZSDR_COLD_LOADS", "3")) * SOAK))
RELOADS = max(1, round(float(os.environ.get("ZSDR_RELOADS", "5")) * SOAK))
CHURN_STEPS = max(1, round(float(os.environ.get("ZSDR_CHURN_STEPS", "12")) * SOAK))
RATE_SECS = float(os.environ.get("ZSDR_RATE_SECS", "20")) * SOAK
PROBE_SECS = float(os.environ.get("ZSDR_PROBE_SECS", "5"))
ROW_WAIT_S = float(os.environ.get("ZSDR_ROW_WAIT_S", "15"))
RECOVER_S = float(os.environ.get("ZSDR_RECOVER_S", "30"))
RATES_MSPS = [float(r) for r in os.environ.get("ZSDR_RATES", "2,10,20,40").split(",")]
RESULTS_PATH = Path(os.environ.get("ZSDR_SOAK_RESULTS", Path(tempfile.gettempdir()) / "zsdr_web_board_results.json"))
HTTP_TIMEOUT_S = 10
PARALLEL_CLIENTS = 6
ROWS_PER_S_MIN = 5            # a stream that is alive delivers rows at this rate at the very least
STOP_SETTLE_S = 3
CHURN_PAUSE_S = 1.5
PAGE_HASH = "#rate=2000000&fft=1024&rps=60&window=1&running=1"
ROWS_RUN_CHECK_S = 3
PAGE_CALL_TIMEOUT_S = 20
QT_LOAD_SLACK_S = 15          # the Qt app loads about 30 MB of wasm: its first rows come this much later


# ---- results -------------------------------------------------------------------------------------------------

_results = {}


def record(name, data):
    """Keep the summary of a test; written after every test so that a crashed run still leaves its data."""
    _results[name] = data
    RESULTS_PATH.write_text(json.dumps(_results, indent=1, sort_keys=True, default=str))


# ---- board -------------------------------------------------------------------------------------------------

def board_host():
    return os.environ.get("ZSDR_BOARD_HOST") or urlparse(BOARD_URL).hostname


def board_ping_ok():
    result = subprocess.run(["ping", "-c", "1", "-W", "2", board_host()], capture_output=True)
    return result.returncode == 0


def fetch_info():
    connection = http.client.HTTPConnection(urlparse(BOARD_URL).netloc, timeout=HTTP_TIMEOUT_S)
    try:
        connection.request("GET", "/info")
        response = connection.getresponse()
        body = response.read()
        assert response.status == 200, response.status
        return json.loads(body)
    finally:
        connection.close()


def board_alive():
    """Liveness: the board answers a ping and /info with JSON."""
    try:
        return board_ping_ok() and "rates" in fetch_info()
    except (OSError, http.client.HTTPException, AssertionError, ValueError):
        return False


def wait_board_alive(timeout_s=RECOVER_S):
    """Seconds until the board is alive again, None when it is not within timeout_s."""
    start = time.time()
    while time.time() - start < timeout_s:
        if board_alive():
            return round(time.time() - start, 1)
        time.sleep(1)
    return None


@pytest.fixture(scope="module")
def dist():
    return build_dist("zsdr-web")


@pytest.fixture(scope="module")
def info():
    assert board_alive(), "the board does not answer a ping and /info before the test"
    return fetch_info()


@pytest.fixture(autouse=True)
def board_survives(info):
    """Every test ends with a live board; a dead board is reported by the test that killed it."""
    yield
    assert wait_board_alive() is not None, "the board does not answer ping and /info after the test"


# ---- host load ---------------------------------------------------------------------------------------------

def read_cpu_times():
    fields = [int(v) for v in Path("/proc/stat").read_text().splitlines()[0].split()[1:]]
    idle = fields[3] + fields[4]
    return sum(fields), idle


class HostLoad:
    """Mean host CPU busy percent over a window (all cores), to tell browser loss from board loss."""

    def __enter__(self):
        self.start = read_cpu_times()
        return self

    def __exit__(self, *exc):
        total, idle = read_cpu_times()
        span = total - self.start[0]
        self.busy_percent = round(100 * (1 - (idle - self.start[1]) / span), 1) if span else 0.0


# ---- static files -----------------------------------------------------------------------------------------

@pytest.fixture(scope="module")
def expected_files(dist):
    """path -> (plain bytes, gz bytes or None): what install_www puts on the stick."""
    with tempfile.TemporaryDirectory() as staged:
        install_www.install(dist, staged)
        files = {}
        for plain in sorted(p for p in Path(staged).rglob("*") if p.is_file() and p.suffix != ".gz"):
            relative = plain.relative_to(staged).as_posix()
            gz = plain.with_name(plain.name + ".gz")
            files[relative] = (plain.read_bytes(), gz.read_bytes() if gz.exists() else None)
        return files


def get_file(connection, path, accept_gzip):
    """(status, headers, body) of one GET on a kept-alive connection."""
    connection.request("GET", "/" + path, headers={"Accept-Encoding": "gzip" if accept_gzip else "identity"})
    response = connection.getresponse()
    return response.status, dict(response.getheaders()), response.read()


def check_file(connection, path, plain, gz, accept_gzip):
    """Empty string when the answer is byte-exact, else what differed."""
    status, headers, body = get_file(connection, path, accept_gzip)
    if status != 200:
        return f"{path} gzip={accept_gzip}: HTTP {status}"
    encoded = headers.get("Content-Encoding") == "gzip"
    expected = gz if (accept_gzip and encoded) else plain
    if accept_gzip and gz is not None and not encoded:
        return f"{path}: gz copy exists but the answer is not gzip"
    if body != expected:
        return f"{path} gzip={accept_gzip}: {len(body)} B received, {len(expected)} B expected, encoded={encoded}"
    return ""


def open_connection():
    return http.client.HTTPConnection(urlparse(BOARD_URL).netloc, timeout=HTTP_TIMEOUT_S)


def fetch_all_on_one_connection(expected_files):
    """Differences of one pass over every file, plain and gzip, on one kept-alive connection."""
    problems = []
    connection = open_connection()
    try:
        for path, (plain, gz) in expected_files.items():
            for accept_gzip in (False, True):
                problems.append(check_file(connection, path, plain, gz, accept_gzip))
    except (OSError, http.client.HTTPException) as error:
        problems.append(f"connection broke: {type(error).__name__}: {error}")
    finally:
        connection.close()
    return [p for p in problems if p]


def test_static_files_exact_over_one_kept_alive_connection(expected_files):
    problems = []
    for _ in range(FILE_ROUNDS):
        problems += fetch_all_on_one_connection(expected_files)
    record("static_one_connection", {"files": len(expected_files), "rounds": FILE_ROUNDS, "problems": problems})
    assert not problems, problems[:10]


def test_static_files_exact_with_parallel_clients(expected_files):
    with ThreadPoolExecutor(PARALLEL_CLIENTS) as pool:
        futures = [pool.submit(fetch_all_on_one_connection, expected_files) for _ in range(PARALLEL_CLIENTS)]
        problems = [p for future in futures for p in future.result()]
    record("static_parallel", {"clients": PARALLEL_CLIENTS, "problems": problems})
    assert not problems, problems[:10]


# ---- browser helpers --------------------------------------------------------------------------------------

class Tab:
    """A page with everything that went wrong collected: page errors, console errors, failed requests."""

    def __init__(self, context, app, url):
        self.page = context.new_page()
        self.page.app = app   # the helpers shared with the other browser tests read it
        self.app = app
        self.url = url
        self.first_rows_wait_s = ROW_WAIT_S + tab_first_rows_slack(app)
        self.page.set_default_timeout(PAGE_CALL_TIMEOUT_S * 1000)   # a hung page must fail the call, not the run
        self.problems = []
        self.page.on("pageerror", lambda error: self.problems.append(f"pageerror: {error}"))
        self.page.on("console", self.on_console)
        if hasattr(self.page, "route"):   # Playwright's page; the CDP page reports failed loads as log entries
            self.page.on("requestfailed", lambda r: self.problems.append(f"requestfailed: {r.url} {r.failure}"))
            self.page.on("response", self.on_response)

    def on_console(self, message):
        if message.type == "error" and "favicon" not in message.text:   # the board serves no favicon: 404 is no fault
            self.problems.append(f"console error: {message.text[:200]}")

    def on_response(self, response):
        if response.status >= 400:
            self.problems.append(f"HTTP {response.status}: {response.url}")

    def open(self, hash_=PAGE_HASH):
        self.page.goto(self.url + hash_, wait_until="load", timeout=int(self.first_rows_wait_s * 1000))

    def wait_first_rows(self, timeout_s=None):
        """Seconds until rows flow after a load; the Qt page has more to load first."""
        return self.wait_rows_advance(timeout_s or self.first_rows_wait_s)

    def stats(self):
        return self.page.evaluate("window.zsdr && window.zsdr.stats ? JSON.parse(JSON.stringify(window.zsdr.stats)) : null")

    def rows(self):
        try:
            return self.page.evaluate("window.zsdr ? window.zsdr.rows : -1")
        except PlaywrightError:  # a refused load can still be navigating to its error page
            return -1

    def wait_rows_advance(self, timeout_s=ROW_WAIT_S, minimum_rows=ROWS_PER_S_MIN):
        """Seconds until `minimum_rows` more rows arrived, None on timeout."""
        start_rows = max(self.rows(), 0)
        start = time.time()
        while time.time() - start < timeout_s:
            if self.rows() - start_rows >= minimum_rows:
                return round(time.time() - start, 2)
            time.sleep(0.2)
        return None

    def wait_stats(self, timeout_s=3):
        """The worker posts stats about once a second; a snapshot taken before the first one is empty."""
        end = time.time() + timeout_s
        while time.time() < end and not self.stats():
            time.sleep(0.2)

    def stream_snapshot(self):
        """Counters worth recording: loss, gaps, dropped frames, DSP load, delivered rate, connection text."""
        self.wait_stats()
        s = self.stats() or {}
        keys = ("packets", "samples", "gaps", "loss", "parse_errors", "frames_analysed", "frames_dropped",
                "rows_lost", "epoch", "rate_hz", "contexts", "failed")
        data = {k: s.get(k) for k in keys}
        data.update(self.page.evaluate("""window.zsdr ? ({rows: window.zsdr.rows, busy: window.zsdr.busy,
            msps: window.zsdr.msps, dropped: window.zsdr.batches_dropped, oversize: window.zsdr.batches_oversize,
            status: %s}) : ({page: 'no window.zsdr'})""" % STATUS_TEXT[self.app]))
        return data

    def close(self):
        self.page.close()


def tab_first_rows_slack(app):
    return QT_LOAD_SLACK_S if app == "zsdr-qt" else 0


# What the page says in its status bar, and what its controls offer, as a JS expression in the page.
STATUS_TEXT = {"zsdr-web": "document.getElementById('status').innerText.replace(/\\s+/g, ' ').slice(0, 200)",
               "zsdr-qt": "[window.zsdr.qt_status_fields, window.zsdr.qt_status].join(' ').slice(0, 200)"}
CONTROLS_OFFERED = {
    "zsdr-web": """({rates: document.querySelectorAll('#rate option').length,
        gains: document.querySelectorAll('#gain option').length, board: document.getElementById('board').innerText})""",
    "zsdr-qt": """({rates: window.zsdr.qt_rates.length, gains: window.zsdr.qt_gains.length,
        board: window.zsdr.qt_board_name})"""}


@pytest.fixture(params=APPS)
def app(request):
    if request.param == "zsdr-qt" and shutil.which("qt-cmake") is None:
        pytest.skip("qt-cmake of Qt for wasm is not on PATH: run inside nix-shell web/zsdr-qt/shell.nix")
    return request.param


@pytest.fixture(scope="module")
def proxies():
    """app -> the board_proxy.py that serves the Qt dist in front of the board, started on first use."""
    running = {}
    yield running
    for proc, _ in running.values():
        stop(proc)


@pytest.fixture
def page_url(app, proxies):
    """Where the page of `app` loads from: as before for zsdr-web, a proxy of the Qt dist for zsdr-qt."""
    if app == "zsdr-web":
        return PAGE_URL
    if app not in proxies:
        proxies[app] = start_proxy(urlparse(BOARD_URL).hostname, build_dist(app))
    return proxies[app][1]


@pytest.fixture
def playwright_session():
    with sync_playwright() as pw:
        yield pw


@pytest.fixture
def browser(playwright_session):
    try:
        launched = playwright_session.chromium.launch(args=GL_ARGS)
    except Exception as error:   # no browser installed
        pytest.skip(f"no chromium: {str(error)[:100]}")
    yield launched
    try:
        launched.close()
    except PlaywrightError:   # the driver may be dead already
        pass


@pytest.fixture
def tab(browser, app, page_url):
    context = browser.new_context(viewport=VIEWPORTS[app])
    opened = Tab(context, app, page_url)
    yield opened
    context.close()


# ---- scenario 2: cold loads ------------------------------------------------------------------------------

def test_page_cold_load_fills_controls_and_streams(browser, info, app, page_url):
    loads = []
    for _ in range(COLD_LOADS):
        context = browser.new_context(viewport=VIEWPORTS[app])
        cold = Tab(context, app, page_url)
        start = time.time()
        cold.open()
        first_rows_s = cold.wait_first_rows()
        controls = cold.page.evaluate(CONTROLS_OFFERED[app])
        loads.append({"load_to_rows_s": first_rows_s and round(time.time() - start, 2), "controls": controls,
                      "problems": cold.problems[:], "snapshot": cold.stream_snapshot()})
        context.close()
    record(f"cold_load_{app}", loads)
    for load in loads:
        assert not load["problems"], load["problems"]
        assert load["load_to_rows_s"] is not None, f"no rows after the load: {load}"
        assert load["controls"]["rates"] == len(info["rates"]) and load["controls"]["gains"] == len(info["gains"]), load
        assert load["controls"]["board"], load


# ---- scenario 3: reload loop -----------------------------------------------------------------------------

def test_reload_loop_while_streaming(tab):
    tab.open()
    assert tab.wait_first_rows() is not None, "no rows before the first reload"
    reloads = []
    for _ in range(RELOADS):
        tab.page.reload(wait_until="load", timeout=int(tab.first_rows_wait_s * 1000))
        reloads.append({"rows_after_s": tab.wait_first_rows(), "snapshot": tab.stream_snapshot()})
    alive_s = wait_board_alive()
    record(f"reload_loop_{app}", {"reloads": reloads, "problems": tab.problems, "board_alive_after_s": alive_s})
    assert not tab.problems, tab.problems[:10]
    assert all(r["rows_after_s"] is not None for r in reloads), reloads
    assert alive_s is not None


# ---- scenario 4: control churn ---------------------------------------------------------------------------

LOCAL_CONTROLS = {"fft": ["256", "512", "2048", "4096", "1024"], "window": ["0", "2", "3", "1"],
                  "rows-per-s": ["10", "30", "120", "60"], "reduction": ["mean", "max"]}
STATS_KEYS = ("epoch", "packets", "gaps", "loss", "frames_analysed", "frames_dropped", "rows_lost", "rate_hz",
              "freq_hz", "contexts", "failed")
BACK_TO_BACK_CHANGES = 6
ALL_KINDS = ["rate", "tune", "gain", "fft", "window", "rows-per-s", "reduction"]


# The Qt page offers its control values as window.zsdr.qt_* fields; the JS page keeps them in its form controls.
QT_CONTROL_FIELD = {"rate": "qt_rate", "gain": "qt_gain", "fft": "qt_fft_size", "window": "qt_window",
                    "rows-per-s": "qt_rows_per_s", "reduction": "qt_reduction"}


def control_value(page, kind):
    """What the control of `kind` shows now, as the text of its option."""
    if page.app == "zsdr-qt":
        return str(page.evaluate(f"window.zsdr.{QT_CONTROL_FIELD[kind]}"))
    return page.input_value("#" + kind)


def select_local(page, kind, value):
    """A display setting: the FFT size, window, rows per second or reduction."""
    if kind == "fft":
        select_fft(page, value)
    elif page.app != "zsdr-qt":
        page.select_option("#" + kind, value)
    elif kind == "reduction":
        page.evaluate(f"window.zsdr.set_reduction('{value}')")
    else:
        option = {"window": "window", "rows-per-s": "rows_per_s"}[kind]
        page.evaluate(f"window.zsdr.configure({{ {option}: {int(value)} }})")


def toggle_running(page):
    if page.app == "zsdr-qt":
        page.evaluate("window.zsdr.configure({ running: !window.zsdr.qt_running })")
    else:
        page.click("#startstop")


class Churn:
    """Control changes of a tab. A step that leaves the rows stalled records the stats before and after, whether
    the ack came, and whether one further change revives the stream. Every step also records how far the dropped
    frame and message counters moved, so that drops around changes and drops while rows flow can be told apart."""

    def __init__(self, tab, info):
        self.tab = tab
        self.info = info
        self.log = []
        self.rng = random.Random(int(os.environ.get("ZSDR_SEED", "1")))

    def counters(self):
        s = self.tab.stats() or {}
        extra = self.tab.page.evaluate("({rows: window.zsdr.rows, busy: window.zsdr.busy, "
                                       "batches_dropped: window.zsdr.batches_dropped})")
        return {**{k: s.get(k) for k in STATS_KEYS}, **extra}

    def epoch(self):
        return (self.tab.stats() or {}).get("epoch")

    def wait_epoch_change(self, previous, timeout_s=ROW_WAIT_S):
        start = time.time()
        while time.time() - start < timeout_s:
            if self.epoch() != previous:
                return round(time.time() - start, 2)
            time.sleep(0.1)
        return None

    def change_control(self, kind):
        """Apply one change of `kind` through the page's controls; returns what was set."""
        page = self.tab.page
        if kind == "rate":
            rates = [r for r in self.info["rates"] if r <= 10_000_000 and str(r) != control_value(page, kind)]
            value = str(self.rng.choice(rates))
            select_rate(page, value)
        elif kind == "gain":
            gains = [str(g) for g in self.info["gains"] if str(g) != control_value(page, kind)]
            value = self.rng.choice(gains)
            select_gain(page, value)
        elif kind == "tune":
            low, high = self.info["freq_min_hz"] // 10**6, self.info["freq_max_hz"] // 10**6
            value = str(self.rng.randint(low + 20, high - 20))
            tune_mhz(page, value)
        else:
            value = self.rng.choice([v for v in LOCAL_CONTROLS[kind] if v != control_value(page, kind)])
            select_local(page, kind, value)
        return value

    def revive_attempt(self):
        """One further tune after a stall: does it bring the rows back?"""
        self.change_control("tune")
        return self.tab.wait_rows_advance() is not None

    def finish_entry(self, entry, before, stalled):
        """Add the dropped-counter movement; on a stall the full before/after stats and the revive attempt."""
        after = self.counters()
        entry["dropped_frames"] = (after["frames_dropped"] or 0) - (before["frames_dropped"] or 0)
        entry["dropped_batches"] = after["batches_dropped"] - before["batches_dropped"]
        if stalled:
            entry.update(before=before, after=after, revived_by_next_change=self.revive_attempt())
        self.log.append(entry)
        return entry

    def step(self, kind):
        before = self.counters()
        value = self.change_control(kind)
        acked_s = None if kind in LOCAL_CONTROLS else self.wait_epoch_change(before["epoch"])
        rows_s = self.tab.wait_rows_advance()
        entry = {"op": kind, "value": value, "acked_s": acked_s, "rows_s": rows_s}
        unacked = acked_s is None and kind not in LOCAL_CONTROLS
        return self.finish_entry(entry, before, rows_s is None or unacked)

    def step_stop_start(self):
        before = self.counters()
        toggle_running(self.tab.page)
        time.sleep(STOP_SETTLE_S)
        stopped_rows = self.tab.rows()
        time.sleep(ROWS_RUN_CHECK_S)
        still_rows = self.tab.rows() - stopped_rows
        toggle_running(self.tab.page)
        entry = {"op": "stop_start", "rows_while_stopped": still_rows, "rows_s": self.tab.wait_rows_advance()}
        return self.finish_entry(entry, before, entry["rows_s"] is None)

    def burst(self, kinds):
        """Changes issued back to back without waiting for any ack; the final state must still stream."""
        before = self.counters()
        values = [self.change_control(kind) for kind in kinds]
        rows_s = self.tab.wait_rows_advance()
        entry = {"op": "burst", "kinds": kinds, "values": values, "rows_s": rows_s}
        time.sleep(2)
        entry["epoch_advance"] = (self.epoch() or 0) - (before["epoch"] or 0)
        return self.finish_entry(entry, before, rows_s is None)

    def failures(self):
        stalled = [e for e in self.log if e["rows_s"] is None or "before" in e]
        leaking = [e for e in self.log if e.get("rows_while_stopped", 0) >= ROWS_PER_S_MIN]
        return stalled + leaking


def started_churn(tab, info):
    tab.open()
    assert tab.wait_first_rows() is not None, "no rows before the churn"
    return Churn(tab, info)


def assert_churn_clean(name, churn, tab):
    """The summary is recorded as name_<app>; a stalled step, a page error or a parse error fails."""
    drops = {"frames": sum(e["dropped_frames"] for e in churn.log), "batches": sum(e["dropped_batches"] for e in churn.log),
             "steps_with_drops": sum(1 for e in churn.log if e["dropped_frames"] or e["dropped_batches"])}
    record(f"{name}_{tab.app}", {"steps": churn.log, "drops": drops, "problems": tab.problems,
                                 "snapshot": tab.stream_snapshot()})
    assert not tab.problems, tab.problems[:10]
    failures = churn.failures()
    assert not failures, failures[:3]
    assert tab.stats()["parse_errors"] == 0


@pytest.mark.parametrize("kind", ALL_KINDS)
def test_single_changes_of_each_kind_resume_rows(tab, info, kind):
    churn = started_churn(tab, info)
    for _ in range(CHURN_STEPS):
        churn.step(kind)
        time.sleep(CHURN_PAUSE_S)
    assert_churn_clean(f"single_{kind}", churn, tab)


def test_back_to_back_changes_without_waiting_for_acks(tab, info):
    churn = started_churn(tab, info)
    for _ in range(CHURN_STEPS):
        churn.burst([churn.rng.choice(ALL_KINDS) for _ in range(BACK_TO_BACK_CHANGES)])
        time.sleep(CHURN_PAUSE_S)
    assert_churn_clean("back_to_back", churn, tab)


def test_control_churn_while_streaming(tab, info):
    churn = started_churn(tab, info)
    for step in range(CHURN_STEPS):
        if step % 4 == 3:
            churn.step_stop_start()
        else:
            churn.step(churn.rng.choice(ALL_KINDS))
        time.sleep(CHURN_PAUSE_S)
    assert_churn_clean("control_churn", churn, tab)


# ---- scenario 5: several tabs ----------------------------------------------------------------------------

def observe_tabs(tabs, seconds):
    """Rows gained and problems of every tab over `seconds`."""
    before = [t.rows() for t in tabs]
    time.sleep(seconds)
    return [{"rows_gained": t.rows() - b, "snapshot": t.stream_snapshot(), "problems": t.problems[:5]}
            for t, b in zip(tabs, before)]


def run_tab_count(browser, count, app, url):
    contexts = [browser.new_context(viewport=VIEWPORTS[app]) for _ in range(count)]
    tabs = []
    first_rows_s = []
    for context in contexts:
        opened = Tab(context, app, url)
        try:
            opened.open()
        except Exception as error:   # a tab that does not even load is data too
            opened.problems.append(f"open: {str(error)[:150]}")
        tabs.append(opened)
        first_rows_s.append(opened.wait_first_rows())
    observed = observe_tabs(tabs, 5)
    answers_while_open = board_alive()
    for context in contexts:
        context.close()
    return {"tabs": count, "first_rows_s": first_rows_s, "observed": observed, "board_answers_while_open": answers_while_open}


def test_two_and_four_tabs_at_once(browser, app, page_url):
    runs = [run_tab_count(browser, 2, app, page_url), run_tab_count(browser, 4, app, page_url)]
    recovery_s = wait_board_alive()
    follow_up_context = browser.new_context(viewport=VIEWPORTS[app])
    follow_up = Tab(follow_up_context, app, page_url)
    follow_up.open()
    follow_up_rows_s = follow_up.wait_first_rows(RECOVER_S + tab_first_rows_slack(app))
    follow_up_context.close()
    record(f"tabs_{app}", {"runs": runs, "board_alive_after_s": recovery_s, "new_tab_rows_s": follow_up_rows_s})
    assert recovery_s is not None
    assert follow_up_rows_s is not None, "the board does not stream to a new tab after the extra tabs closed"
    assert all(run["board_answers_while_open"] for run in runs), runs


# ---- scenario 6: abrupt client death ---------------------------------------------------------------------

def test_killed_browser_then_new_client_streams(playwright_session, app, page_url):
    victim = CdpBrowser(playwright_session.chromium.executable_path, GL_ARGS)
    try:
        victim_tab = Tab(victim.new_context(VIEWPORTS[app]), app, page_url)
        victim_tab.open()
        assert victim_tab.wait_first_rows() is not None, "the victim never streamed"
        victim_rows = victim_tab.stream_snapshot()
    finally:
        victim.kill()
    killed_at = time.time()
    fresh = playwright_session.chromium.launch(args=GL_ARGS)
    try:
        survivor = Tab(fresh.new_context(viewport=VIEWPORTS[app]), app, page_url)
        survivor.open()
        rows_s = survivor.wait_first_rows(RECOVER_S + tab_first_rows_slack(app))
        record(f"killed_client_{app}", {"new_client_rows_s": rows_s and round(time.time() - killed_at, 1),
                                 "victim": victim_rows, "snapshot": survivor.stream_snapshot(), "problems": survivor.problems})
        assert rows_s is not None, f"no rows for a new client {RECOVER_S} s after the old one died"
        assert not survivor.problems, survivor.problems[:10]
    finally:
        fresh.close()


# ---- scenario 7: long run per rate -----------------------------------------------------------------------

def probe_rate(rate_sps):
    """The same rate over a plain websocket: the board's own loss, without the browser."""
    try:
        import ws_probe
    except ImportError as error:
        return {"error": str(error)}
    try:   # own thread: Playwright's sync API keeps an event loop running in this one
        with ThreadPoolExecutor(1) as pool:
            result = pool.submit(ws_probe.probe, BOARD_URL, PROBE_SECS, rate_sps).result()
    except Exception as error:   # data, the browser run goes on
        return {"error": f"{type(error).__name__}: {error}"[:200]}
    return {k: result[k] for k in ("msps", "lost", "gaps", "packets", "ctx")}


def dropped_counters(tab):
    """(frames, messages) the page has dropped so far (status bar: dropped frames, dropped messages)."""
    frames = (tab.stats() or {}).get("frames_dropped") or 0
    return frames, tab.page.evaluate("window.zsdr.batches_dropped")


def sample_stream(tab, seconds):
    """Per-5 s window: rows gained, DSP load and dropped counters; the stream must not hang in any window.
    A window with drops and rows flowing is spurious counting, a window with drops and no rows is a stall."""
    windows = []
    end = time.time() + seconds
    while time.time() < end:
        rows_before, drops_before = tab.rows(), dropped_counters(tab)
        time.sleep(min(5, max(0.5, end - time.time())))
        drops = dropped_counters(tab)
        windows.append({"rows_gained": tab.rows() - rows_before, "busy": tab.page.evaluate("window.zsdr.busy"),
                        "msps": round(tab.page.evaluate("window.zsdr.msps"), 3),
                        "dropped_frames": drops[0] - drops_before[0], "dropped_batches": drops[1] - drops_before[1]})
    return windows


@pytest.mark.parametrize("msps", RATES_MSPS)
def test_long_run_at_rate(playwright_session, msps, app, page_url):
    rate_sps = round(msps * 1e6)
    result_name = f"rate_{msps:g}_msps_{app}"
    probe = probe_rate(rate_sps)
    time.sleep(2)   # the board closes the probe's connection before the next client
    browser = CdpBrowser(playwright_session.chromium.executable_path, GL_ARGS)
    context = browser.new_context(VIEWPORTS[app])
    run_tab = Tab(context, app, page_url)
    windows = []
    first_rows_s = start = end = None
    started_s = time.time()
    try:
        run_tab.open(f"#rate={rate_sps}&fft=1024&rps=60&window=1&running=1")
        first_rows_s = run_tab.wait_first_rows()
        start = run_tab.stream_snapshot()
        started_s = time.time()
        with HostLoad() as host:
            windows = sample_stream(run_tab, RATE_SECS)
        elapsed_s = time.time() - started_s
        end = run_tab.stream_snapshot()
    except (OSError, RuntimeError, TimeoutError) as error:   # the page died or hangs
        record(result_name, {"probe_no_browser": probe, "first_rows_s": first_rows_s, "windows": windows,
                                  "start": start, "page_error": str(error)[:300], "problems": run_tab.problems[:10]})
        browser.close()
        pytest.fail(f"browser died or hangs after {time.time() - started_s:.0f} s: {str(error)[:150]}")
    browser.close()
    delta = {k: (end[k] or 0) - (start[k] or 0) for k in ("samples", "gaps", "loss", "frames_dropped", "rows_lost", "parse_errors")}
    delta["delivered_msps"] = round(delta["samples"] / elapsed_s / 1e6, 3)
    record(result_name, {"probe_no_browser": probe, "first_rows_s": first_rows_s, "delta": delta,
                         "host_cpu_percent": host.busy_percent, "windows": windows, "end": end,
                         "problems": run_tab.problems[:10]})
    assert first_rows_s is not None, "no rows after the page opened"
    assert not run_tab.problems, run_tab.problems[:10]
    stalled = [w for w in windows if w["rows_gained"] < ROWS_PER_S_MIN]
    assert not stalled, f"stream hung in {len(stalled)} of {len(windows)} windows: {stalled[:3]}"
