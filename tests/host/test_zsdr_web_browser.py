# SPDX-License-Identifier: GPL-3.0-or-later
"""zsdr-web and zsdr-qt in headless Chromium (Playwright) against the mock server: the page, the wasm core, the
views and the board contract end to end. Every test runs on both pages (the `app` fixture); what the JS page shows in
DOM elements is read from the hooks of window.zsdr on the Qt page (the helpers below), and what only the JS page
has yet is marked with `js_only`. The mock carries a CW tone and short FSK bursts at known offsets
(/info tone_hz, burst_hz); the bursts are shorter than one row, so they must show in the max row and stay
small in the mean row.

Working command (NixOS, from the repository root):
  PW=$(nix-build '<nixpkgs>' -A playwright-driver.browsers --no-out-link)
  PLAYWRIGHT_BROWSERS_PATH=$PW PLAYWRIGHT_SKIP_VALIDATE_HOST_REQUIREMENTS=true \\
    nix-shell web/zsdr-qt/shell.nix --run 'python3 -m pytest -q tests/host/test_zsdr_web_browser.py'
(web/zsdr-web/shell.nix runs the zsdr-web part only: the Qt part is skipped without qt-cmake.)
"""

import re
import shutil
import subprocess
import sys
import time

import pytest

from conftest import REPO
from host_load_probe import HOST_PROBE_INIT, skip_unless_host_idle
import zsdr_web_margins as wm
from zsdr_web_dist import build_dist

pytest.importorskip("playwright")
pytest.importorskip("websockets")
from playwright.sync_api import sync_playwright  # noqa: E402

APPS = ("zsdr-web", "zsdr-qt")
# The Qt page needs room for the banner of gpu_check.js above its canvas; the JS page keeps the default viewport.
VIEWPORTS = {"zsdr-web": None, "zsdr-qt": {"width": 960, "height": 800}}
LOAD_TIMEOUT_MS = 60000   # the Qt app loads about 30 MB of wasm
RATE_SPS = 2500000
FFT_SIZE = 1024
GL_ARGS = ["--use-angle=swiftshader", "--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"]
MAX_OVER_MEAN_DB = 15         # a burst of under half a frame inside a row of about 40 frames
BURST_HALF_WIDTH_BINS = 30
QUIET_BINS = slice(700, 900)  # away from the tone and the burst
WINDOW_S = 10
STREAM_CLOCK_SAMPLES_TOLERANCE = 2   # the stream time is a float of picoseconds; a sample is 400 ns


@pytest.fixture(scope="module", params=APPS)
def app(request):
    return request.param


@pytest.fixture(scope="module")
def dist(app):
    """The dist of the page under test, current (make, once per session): a stale dist is never served."""
    if app == "zsdr-qt" and shutil.which("qt-cmake") is None:
        pytest.skip("qt-cmake of Qt for wasm is not on PATH: run inside nix-shell web/zsdr-qt/shell.nix")
    return build_dist(app)


@pytest.fixture
def js_only(app):
    """js_only(reason) at the start of a test skips it on the Qt page; the reason names the gap."""
    def skip_on_qt(reason):
        if app == "zsdr-qt":
            pytest.skip(f"JS page only, {reason}")
    return skip_on_qt


def start_mock(dist):
    proc = subprocess.Popen([sys.executable, str(REPO / "apps/zsdr-web/tools/mock_server.py"), "--port", "0",
                             "--www", str(dist), "--rate", str(RATE_SPS)], stdout=subprocess.PIPE, text=True)
    port = re.search(r":(\d+)/", proc.stdout.readline()).group(1)
    return proc, f"http://127.0.0.1:{port}/"


@pytest.fixture(scope="module")
def mock_url(dist):
    proc, url = start_mock(dist)
    yield url
    proc.terminate()
    proc.wait(5)


@pytest.fixture(scope="module")
def playwright_driver():
    """Only one sync Playwright can run at a time: every browser of this file comes from this one."""
    with sync_playwright() as pw:
        yield pw


@pytest.fixture(scope="module")
def page(mock_url, playwright_driver, app):
    try:
        browser = playwright_driver.chromium.launch(args=GL_ARGS)
    except Exception as error:   # no browser installed
        pytest.skip(f"no chromium: {str(error)[:100]}")
    page = browser.new_page(viewport=VIEWPORTS[app])
    page.add_init_script(HOST_PROBE_INIT)   # tells a slow host from a slow page, for the pacing test
    page.app = app
    page.errors = []
    page.on("pageerror", lambda error: page.errors.append(str(error)))
    page.goto(f"{mock_url}#rate={RATE_SPS}&fft={FFT_SIZE}&rps=60&window=1&running=1")
    page.wait_for_function("window.zsdr && window.zsdr.stats && window.zsdr.stats.contexts > 0",
                           timeout=LOAD_TIMEOUT_MS)
    if app == "zsdr-qt":   # /info is applied in C++ once the Qt module is up, which can be after the first stats
        page.wait_for_function("window.zsdr.qt_rates.length > 0", timeout=LOAD_TIMEOUT_MS)
    yield page
    browser.close()


def stats(page):
    return page.evaluate("JSON.parse(JSON.stringify(window.zsdr.stats))")


def wait_for_stat(page, expression, timeout_ms=10000):
    page.wait_for_function(f"(() => {{ const s = window.zsdr.stats; return {expression}; }})()", timeout=timeout_ms)


def unframed_samples(s):
    """Samples that are in no whole frame and not discarded: the open partial frame. Gated samples are
    not part of `samples`, so they are not subtracted."""
    return s["samples"] - (s["frames_analysed"] + s["frames_dropped"]) * FFT_SIZE - s["samples_discarded"]


def assert_books_balance(s):
    assert 0 <= unframed_samples(s) < FFT_SIZE, s


# The DOM branches below (page.app == "zsdr-web") are a temporary bridge: they go with the JS page (plan step 6). The
# tests call these helpers only, so they then read window.zsdr hooks alone.
def board_lists(page):
    """(rate options, gain options, board name) as the page offers them: the DOM of the JS page, the hooks of Qt."""
    if page.app == "zsdr-qt":
        return page.evaluate("[window.zsdr.qt_rates.length, window.zsdr.qt_gains.length, window.zsdr.qt_board_name]")
    return page.evaluate("""[document.querySelectorAll('#rate option').length,
                             document.querySelectorAll('#gain option').length,
                             document.getElementById('board').innerText]""")


def status_fields(page):
    """The texts of the status bar fields, in order, without the message."""
    if page.app == "zsdr-qt":
        return page.evaluate("window.zsdr.qt_status_fields").split("|")
    return page.evaluate("Array.from(document.querySelectorAll('#status .status-field')).map((e) => e.innerText)")


STATUS_FIELD_TIMEOUT_S = 10
STATUS_FIELD_POLL_S = 0.1


def wait_for_status_field(page, pattern):
    """The text of the first status field that matches `pattern`, once there is one."""
    deadline = time.time() + STATUS_FIELD_TIMEOUT_S
    while time.time() < deadline:
        for text in status_fields(page):
            if re.search(pattern, text):
                return text
        time.sleep(STATUS_FIELD_POLL_S)
    raise AssertionError(f"no status field matches {pattern!r}: {status_fields(page)}")


def tune_mhz(page, mhz):
    if page.app == "zsdr-qt":
        page.evaluate(f"window.zsdr.configure({{ freq_mhz: {mhz} }})")
    else:
        page.fill("#freq", str(mhz))
        page.dispatch_event("#freq", "change")


def select_rate(page, sps):
    if page.app == "zsdr-qt":
        page.evaluate(f"window.zsdr.configure({{ rate: {sps} }})")
    else:
        page.select_option("#rate", str(sps))


def test_page_loads_with_board_info(page):
    info = page.evaluate("window.zsdr.info")
    rates, gains, board = board_lists(page)
    assert rates == len(info["rates"]) and gains == len(info["gains"])
    assert "zsdr-web-mock" in board
    assert not page.errors, page.errors


def test_rows_advance_and_the_tone_is_at_its_bin(page):
    info = page.evaluate("window.zsdr.info")
    first = page.evaluate("window.zsdr.rows")
    time.sleep(1)
    assert page.evaluate("window.zsdr.rows") - first > 20
    row = page.evaluate("Array.from(window.zsdr.last_mean)")
    expected_bin = FFT_SIZE // 2 + round(info["tone_hz"] / RATE_SPS * FFT_SIZE)
    assert abs(max(range(len(row)), key=row.__getitem__) - expected_bin) <= 1


def collect_rows(page, seconds):
    """(max_db, mean_db) of every row batch received during `seconds`; batches of one row at 60 rows/s."""
    page.evaluate("""() => { window.__rows = []; window.zsdr.row_listeners.push((m) => {
        for (let r = 0; r < m.count; r++) window.__rows.push([Array.from(m.max.subarray(r * m.bins, (r + 1) * m.bins)),
          Array.from(m.mean.subarray(r * m.bins, (r + 1) * m.bins))]); }); }""")
    time.sleep(seconds)
    rows = page.evaluate("window.__rows")
    page.evaluate("window.zsdr.row_listeners.length = 0")
    return rows


def test_burst_shorter_than_a_row_shows_in_max_not_in_mean(page):
    info = page.evaluate("window.zsdr.info")
    centre = FFT_SIZE // 2 + round(info["burst_hz"] / RATE_SPS * FFT_SIZE)
    bursts = slice(centre - BURST_HALF_WIDTH_BINS, centre + BURST_HALF_WIDTH_BINS)
    rows = collect_rows(page, 5)
    assert len(rows) > 100
    gaps = [max(m[i] - a[i] for i in range(bursts.start, bursts.stop)) for m, a in rows]
    assert sum(g > MAX_OVER_MEAN_DB for g in gaps) >= 3, sorted(gaps)[-10:]
    quiet = [max(m[i] - a[i] for i in range(QUIET_BINS.start, QUIET_BINS.stop)) for m, a in rows]
    assert max(quiet) < MAX_OVER_MEAN_DB, max(quiet)


def test_status_bar_shows_dsp_load(page):
    wait_for_status_field(page, r"DSP \d+ %")
    assert any("MS/s" in text for text in status_fields(page))


def test_per_thread_load_is_reported_and_sane_at_mock_rate(page):
    page.wait_for_function("window.zsdr.load.main && window.zsdr.load.net && window.zsdr.load.dsp", timeout=10000)
    time.sleep(2)   # a few reporting periods, after the page's start-up work
    load = page.evaluate("JSON.parse(JSON.stringify(window.zsdr.load))")
    for thread in ("net", "dsp", "main"):
        assert load[thread]["late_mean_ms"] >= 0 and load[thread]["late_max_ms"] >= load[thread]["late_mean_ms"], load
        assert load[thread]["late_mean_ms"] < 50, (thread, load)   # a 10 ms timer, 2.5 MS/s is a light load
    for key in ("frame_mean_ms", "frame_max_ms", "draw_mean_ms", "draw_max_ms"):
        assert load["main"][key] >= 0, load
    assert load["main"]["frame_mean_ms"] > 0 and load["main"]["frame_max_ms"] >= load["main"]["frame_mean_ms"], load
    wait_for_status_field(page, r"main late [\d.]+/\d+ ms, frame \d+/\d+ ms, draw [\d.]+/[\d.]+ ms")
    wait_for_status_field(page, r"net \d+ % late [\d.]+/\d+ ms")
    wait_for_status_field(page, r"DSP \d+ % late [\d.]+/\d+ ms")


def stats_at_wall_time(page):
    """The stats and Date.now() read in one evaluate, so the two belong to the same instant."""
    return page.evaluate("({ stats: JSON.parse(JSON.stringify(window.zsdr.stats)), wall_ms: Date.now() })")


def test_the_page_applied_the_requested_rate(page):
    assert stats(page)["rate_hz"] == RATE_SPS


def test_no_sample_is_lost_against_the_stream_clock_and_the_stream_is_clean(page):
    """The mock stamps every packet with samples sent / rate, so the samples counted per stream second must equal the
    rate: a shortfall is a sample lost between the mock and the page. It says nothing about pacing."""
    first = stats_at_wall_time(page)["stats"]
    time.sleep(WINDOW_S)
    last = stats_at_wall_time(page)["stats"]
    stream_s = last["stream_time_s"] - first["stream_time_s"]
    assert stream_s > WINDOW_S / 2, (first, last)
    missing = RATE_SPS * stream_s - (last["samples"] - first["samples"])
    assert abs(missing) <= STREAM_CLOCK_SAMPLES_TOLERANCE, (missing, first, last)
    assert last["loss"] == 0 and last["gaps"] == 0, last
    assert last["parse_errors"] == 0 and last["frames_dropped"] == 0, last
    assert_books_balance(last)


def test_the_stream_is_paced_at_the_wall_clock(page):
    """Stream seconds per wall second between two snapshots. A loaded host delivers late or in a burst, so a miss
    fails on an idle host and skips on a loaded one (the host-load probe says which)."""
    first = stats_at_wall_time(page)
    time.sleep(WINDOW_S)
    last = stats_at_wall_time(page)
    stream_s = last["stats"]["stream_time_s"] - first["stats"]["stream_time_s"]
    wall_s = (last["wall_ms"] - first["wall_ms"]) / 1000
    pace = stream_s / wall_s
    if abs(pace - 1) > wm.MOCK.rate_rel:
        skip_unless_host_idle(page, round(wall_s * 1000), f"{stream_s:.3f} stream s in {wall_s:.3f} wall s")


def test_tune_and_rate_round_trip_with_the_epoch(page):
    epoch = stats(page)["epoch"]
    tune_mhz(page, 2412)
    wait_for_stat(page, f"s.epoch !== {epoch} && s.freq_hz === 2412e6")
    epoch = stats(page)["epoch"]
    select_rate(page, 2000000)
    wait_for_stat(page, f"s.epoch !== {epoch} && s.rate_hz === 2e6")
    time.sleep(1)
    assert stats(page)["parse_errors"] == 0
    wait_for_status_field(page, r"2412\.000 MHz")
    assert not page.errors, page.errors


def test_books_balance_across_tune_and_rate_changes_in_the_window(page):
    before = stats(page)
    rate_before = before["rate_hz"]
    tune_mhz(page, 2437)
    time.sleep(1)
    select_rate(page, 2500000 if rate_before != 2500000 else 2000000)
    time.sleep(1)
    tune_mhz(page, 2412)
    wait_for_stat(page, "s.freq_hz === 2412e6")
    time.sleep(1)
    after = stats(page)
    assert after["samples"] > before["samples"]
    assert after["parse_errors"] == 0 and after["frames_dropped"] == 0, after
    assert_books_balance(after)


def test_hash_change_applies_like_the_controls(page):
    page.evaluate("location.hash = '#rate=2000000&fft=1024&rps=60&window=1&running=1'")
    wait_for_stat(page, "s.rate_hz === 2e6")
    page.evaluate("location.hash = '#rate=garbage&fft=1000&rps=0&window=9&running=1'")   # bad values: defaults
    time.sleep(1)
    assert stats(page)["parse_errors"] == 0
    assert not page.errors, page.errors


def test_status_bar_shows_oversize_and_rows_lost(page):
    text = " ".join(status_fields(page)).lower()
    assert "oversize" in text and "rows lost" in text


SLOW_WORKER_WINDOW_S = 4
SLOW_WORKER_MIN_STREAM_SHARE = 0.5   # of the samples the rate says: the stream was not stalled


def test_a_slow_worker_sheds_frames_and_the_stream_keeps_flowing(page):
    # the page is module scoped; the delay is reset below, so the following tests see a normal worker
    page.evaluate("window.zsdr.set_analysis_delay_ms(10)")   # per batch of about 2 ms of stream
    before = stats(page)
    time.sleep(SLOW_WORKER_WINDOW_S)
    after = stats(page)
    page.evaluate("window.zsdr.set_analysis_delay_ms(0)")
    assert after["frames_dropped"] > before["frames_dropped"], (before, after)
    assert page.evaluate("window.zsdr.batches_dropped") > 0
    grown = after["samples"] - before["samples"]
    assert grown > SLOW_WORKER_MIN_STREAM_SHARE * SLOW_WORKER_WINDOW_S * after["rate_hz"], (before, after)
    assert_books_balance(after)


def test_a_stalled_dsp_worker_shows_in_its_lateness(page):
    page.evaluate("window.zsdr.stall_worker_ms(300)")
    page.wait_for_function("window.zsdr.load.dsp.late_max_ms >= 250", polling=50, timeout=5000)


BUSY_MAIN_SCRIPT = """() => {
  const timer = setInterval(() => { const until = performance.now() + 8; while (performance.now() < until); }, 4);
  setTimeout(() => clearInterval(timer), 2500);
}"""


def test_a_busy_main_thread_shows_in_its_lateness(page):
    page.evaluate(BUSY_MAIN_SCRIPT)   # 8 ms of work queued every 4 ms: a saturated loop
    page.wait_for_function("window.zsdr.load.main.late_mean_ms >= 3", polling=50, timeout=5000)


START_ERROR_TEXT = {"zsdr-web": "document.getElementById('status-message')?.textContent",
                    "zsdr-qt": "window.zsdr?.qt_status"}


def webgl2_message(app):
    return f"/WebGL2/.test({START_ERROR_TEXT[app]} || '')"


VULKAN_FLAG = "--enable-features=Vulkan"
ORIGIN_FLAG = "--unsafely-treat-insecure-origin-as-secure="
GPU_ARGS = ["--enable-features=Vulkan", "--use-angle=vulkan", "--enable-gpu", "--ignore-gpu-blocklist",
            "--enable-unsafe-swiftshader"]   # no GPU on the host: a software renderer, which the test skips on
INSECURE_HOST = "zsdr.test"   # mapped to the loopback mock below: a name that is not a secure origin
HANGING_WEBGPU = "Object.defineProperty(navigator, 'gpu', {value: {requestAdapter: () => new Promise(() => {})}})"
NO_WEBGL2 = "const get = HTMLCanvasElement.prototype.getContext; " \
            "HTMLCanvasElement.prototype.getContext = function (kind, ...rest) { " \
            "return kind === 'webgl2' ? null : get.call(this, kind, ...rest); };"


@pytest.fixture(scope="module")
def gpu_mock_url(playwright_driver, dist):
    """A mock of its own: the newest client evicts the others (close code 4001), so these tests must not share the
    mock of the module's page."""
    proc, url = start_mock(dist)
    yield url
    proc.terminate()
    proc.wait(5)


@pytest.fixture
def open_gpu_page(gpu_mock_url, playwright_driver, app):
    """A page of its own browser with the given launch args; `host` swaps the mock's loopback host for a name."""
    browsers = []

    def open_with(args, host=None, init_script=None, ready="window.zsdr && window.zsdr.gpu"):
        try:
            browser = playwright_driver.chromium.launch(args=args)
        except Exception as error:   # no browser installed
            pytest.skip(f"no chromium: {str(error)[:100]}")
        browsers.append(browser)
        page = browser.new_page(viewport=VIEWPORTS[app])
        page.app = app
        if init_script:
            page.add_init_script(init_script)
        url = gpu_mock_url if host is None else gpu_mock_url.replace("127.0.0.1", host)
        page.goto(f"{url}#rate={RATE_SPS}&fft={FFT_SIZE}&rps=60&window=1&running=1")
        page.wait_for_function(ready, timeout=LOAD_TIMEOUT_MS)
        return page

    yield open_with
    for browser in browsers:
        browser.close()


def hint_command(page):
    command = page.locator("#gpu-hint-command")
    return command.inner_text() if command.count() else None


def hint_shown(page):
    return page.locator("#gpu-hint").count() > 0


def hint_text(page):
    return page.locator("#gpu-hint").inner_text()


def dismiss_hint(page):
    page.click("#gpu-hint-dismiss")


def test_gpu_hint_software_webgl_shows_the_vulkan_flag_and_no_origin_flag(open_gpu_page):
    page = open_gpu_page(GL_ARGS)
    gpu = page.evaluate("window.zsdr.gpu")
    assert gpu["webgl_software"] and gpu["secure_context"], gpu   # 127.0.0.1 is a secure origin
    assert hint_command(page) == f"chromium {VULKAN_FLAG}"
    text = hint_text(page)
    assert "chrome://gpu" in text and "costs samples" in text and "Quit all Chromium windows" in text


def test_gpu_hint_a_plain_http_origin_adds_the_quoted_origin_flag(open_gpu_page):
    page = open_gpu_page([*GL_ARGS, f"--host-resolver-rules=MAP {INSECURE_HOST} 127.0.0.1"], host=INSECURE_HOST)
    assert not page.evaluate("window.zsdr.gpu.secure_context")
    origin = page.evaluate("location.origin")
    assert hint_command(page) == f"chromium {VULKAN_FLAG} '{ORIGIN_FLAG}{origin}'"


def test_gpu_hint_dismissed_stays_away_after_a_reload(open_gpu_page):
    page = open_gpu_page(GL_ARGS)
    dismiss_hint(page)
    assert not hint_shown(page)
    page.reload()
    page.wait_for_function("window.zsdr && window.zsdr.gpu", timeout=LOAD_TIMEOUT_MS)
    assert not hint_shown(page)


def test_gpu_hint_absent_for_a_gpu_renderer_even_without_webgpu(open_gpu_page, app):
    page = open_gpu_page(GPU_ARGS, init_script="delete Navigator.prototype.gpu;",   # WebGPU missing, WebGL on the GPU
                         ready=f"(window.zsdr && window.zsdr.gpu) || {webgl2_message(app)}")
    if page.evaluate("window.zsdr.gpu === null || window.zsdr.gpu.webgl_software"):
        pytest.skip("no GPU on this host: no WebGL2 or only a software renderer")
    assert not hint_shown(page)
    page.wait_for_function("window.zsdr.gpu.webgpu === false", timeout=5000)   # reported, not shown


def test_gpu_hint_does_not_wait_for_a_hanging_webgpu_adapter(open_gpu_page):
    page = open_gpu_page(GL_ARGS, init_script=HANGING_WEBGPU)
    assert hint_command(page) is not None
    assert page.evaluate("window.zsdr.gpu.webgpu") in (None, False)   # not answered yet, or the 2 s are over
    page.wait_for_function("window.zsdr.gpu.webgpu === false", timeout=6000)   # the 2 s timeout


def test_gpu_hint_missing_webgl2_is_said_with_the_command_line(open_gpu_page, app, js_only):
    js_only("qt gap: start errors (plan step 6): no 'Cannot start' text with the Chromium command line when WebGL2 "
            "is missing")
    page = open_gpu_page(GL_ARGS, init_script=NO_WEBGL2, ready=webgl2_message(app))
    assert page.evaluate("window.zsdr.gpu.webgl_renderer") is None
    text = page.locator("#status-message").inner_text()
    assert f"chromium {VULKAN_FLAG}" in text and "chrome://gpu" in text, text


def test_gpu_hint_another_start_error_gives_no_gpu_advice(open_gpu_page, js_only):
    js_only("qt gap: start errors (plan step 6): no plain 'Cannot start: <msg>' text for another start error")
    broken = "HTMLCanvasElement.prototype.getContext = function () { throw new Error('shader boom'); };"
    page = open_gpu_page(GL_ARGS, init_script=broken,
                         ready="/shader boom/.test(document.getElementById('status-message')?.textContent || '')")
    text = page.locator("#status-message").inner_text()
    assert "Cannot start: shader boom" in text and "chrome://gpu" not in text, text
