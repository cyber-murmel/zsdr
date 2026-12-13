# SPDX-License-Identifier: GPL-3.0-or-later
"""zsdr-web in headless Chromium (Playwright) against the mock server: the page, the wasm core, the WebGL
views and the board contract end to end. The mock carries a CW tone and short FSK bursts at known offsets
(/info tone_hz, burst_hz); the bursts are shorter than one row, so they must show in the max row and stay
small in the mean row.

Working command (NixOS, from the repository root):
  PW=$(nix-build '<nixpkgs>' -A playwright-driver.browsers --no-out-link)
  PLAYWRIGHT_BROWSERS_PATH=$PW PLAYWRIGHT_SKIP_VALIDATE_HOST_REQUIREMENTS=true \\
    nix-shell web/zsdr-web/shell.nix --run 'python3 -m pytest -q tests/host/test_zsdr_web_browser.py'
"""

import re
import subprocess
import sys
import time

import pytest

from conftest import REPO
import zsdr_web_margins as wm

pytest.importorskip("playwright")
pytest.importorskip("websockets")
from playwright.sync_api import sync_playwright  # noqa: E402

pytestmark = pytest.mark.usefixtures("dist_built")

RATE_SPS = 2500000
FFT_SIZE = 1024
GL_ARGS = ["--use-angle=swiftshader", "--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"]
MAX_OVER_MEAN_DB = 15         # a burst of under half a frame inside a row of about 40 frames
BURST_HALF_WIDTH_BINS = 30
QUIET_BINS = slice(700, 900)  # away from the tone and the burst
WINDOW_S = 10


@pytest.fixture(scope="module")
def mock_url():
    proc = subprocess.Popen([sys.executable, str(REPO / "apps/zsdr-web/tools/mock_server.py"), "--port", "0",
                             "--rate", str(RATE_SPS)], stdout=subprocess.PIPE, text=True)
    port = re.search(r":(\d+)/", proc.stdout.readline()).group(1)
    yield f"http://127.0.0.1:{port}/"
    proc.terminate()
    proc.wait(5)


@pytest.fixture(scope="module")
def playwright_driver():
    """Only one sync Playwright can run at a time: every browser of this file comes from this one."""
    with sync_playwright() as pw:
        yield pw


@pytest.fixture(scope="module")
def page(mock_url, playwright_driver):
    try:
        browser = playwright_driver.chromium.launch(args=GL_ARGS)
    except Exception as error:   # no browser installed
        pytest.skip(f"no chromium: {str(error)[:100]}")
    page = browser.new_page()
    page.errors = []
    page.on("pageerror", lambda error: page.errors.append(str(error)))
    page.goto(f"{mock_url}#rate={RATE_SPS}&fft={FFT_SIZE}&rps=60&window=1&running=1")
    page.wait_for_function("window.zsdr && window.zsdr.stats && window.zsdr.stats.contexts > 0", timeout=15000)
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


def test_page_loads_with_board_info(page):
    info = page.evaluate("window.zsdr.info")
    assert page.locator("#rate option").count() == len(info["rates"])
    assert page.locator("#gain option").count() == len(info["gains"])
    assert "zsdr-web-mock" in page.locator("#board").inner_text()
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
    page.wait_for_function("document.getElementById('status-dsp').textContent.match(/DSP \\d+ %/)")
    assert re.search(r"DSP \d+ %", page.locator("#status-dsp").inner_text())
    assert "MS/s" in page.locator("#status-rate").inner_text()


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
    text = page.locator("#status-main").inner_text()
    assert re.search(r"main late [\d.]+/\d+ ms, frame \d+/\d+ ms, draw [\d.]+/[\d.]+ ms", text), text
    assert re.search(r"net \d+ % late [\d.]+/\d+ ms", page.locator("#status-net").inner_text())
    assert re.search(r"DSP \d+ % late [\d.]+/\d+ ms", page.locator("#status-dsp").inner_text())


def test_every_sample_lands_in_a_frame_and_the_stream_is_clean(page):
    before = stats(page)
    time.sleep(WINDOW_S)
    after = stats(page)
    measured = {"msps": (after["samples"] - before["samples"]) / WINDOW_S / 1e6, "lost": after["loss"],
                "gaps": after["gaps"]}
    fails = wm.check_stream(measured, RATE_SPS, 0, wm.MOCK)
    assert not fails, (fails, before, after)
    assert after["parse_errors"] == 0 and after["frames_dropped"] == 0, after
    assert_books_balance(after)


def test_tune_and_rate_round_trip_with_the_epoch(page):
    epoch = stats(page)["epoch"]
    page.fill("#freq", "2412")
    page.dispatch_event("#freq", "change")
    wait_for_stat(page, f"s.epoch !== {epoch} && s.freq_hz === 2412e6")
    epoch = stats(page)["epoch"]
    page.select_option("#rate", "2000000")
    wait_for_stat(page, f"s.epoch !== {epoch} && s.rate_hz === 2e6")
    time.sleep(1)
    assert stats(page)["parse_errors"] == 0
    assert "2412.000 MHz" in page.locator("#status-context").inner_text()
    assert not page.errors, page.errors


def test_books_balance_across_tune_and_rate_changes_in_the_window(page):
    before = stats(page)
    rate_before = before["rate_hz"]
    page.fill("#freq", "2437")
    page.dispatch_event("#freq", "change")
    time.sleep(1)
    page.select_option("#rate", "2500000" if rate_before != 2500000 else "2000000")
    time.sleep(1)
    page.fill("#freq", "2412")
    page.dispatch_event("#freq", "change")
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
    text = page.locator("#status").inner_text().lower()
    assert "oversize" in text and "rows lost" in text


def test_a_slow_worker_sheds_frames_and_the_stream_keeps_flowing(page):
    # the page is module scoped; the delay is reset below, so the following tests see a normal worker
    page.evaluate("window.zsdr.set_analysis_delay_ms(10)")   # per batch of about 2 ms of stream
    before = stats(page)
    time.sleep(4)
    after = stats(page)
    page.evaluate("window.zsdr.set_analysis_delay_ms(0)")
    assert after["frames_dropped"] > before["frames_dropped"], (before, after)
    assert page.evaluate("window.zsdr.batches_dropped") > 0
    grown = after["samples"] - before["samples"]
    assert grown > 0.5 * 4 * after["rate_hz"], (before, after)   # the stream was not stalled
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


WEBGL2_MESSAGE = "/WebGL2/.test(document.getElementById('status-message')?.textContent || '')"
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
def gpu_mock_url(playwright_driver):
    """A mock of its own: the newest client evicts the others (close code 4001), so these tests must not share the
    mock of the module's page."""
    proc = subprocess.Popen([sys.executable, str(REPO / "apps/zsdr-web/tools/mock_server.py"), "--port", "0",
                             "--rate", str(RATE_SPS)], stdout=subprocess.PIPE, text=True)
    port = re.search(r":(\d+)/", proc.stdout.readline()).group(1)
    yield f"http://127.0.0.1:{port}/"
    proc.terminate()
    proc.wait(5)


@pytest.fixture
def open_gpu_page(gpu_mock_url, playwright_driver):
    """A page of its own browser with the given launch args; `host` swaps the mock's loopback host for a name."""
    browsers = []

    def open_with(args, host=None, init_script=None, ready="window.zsdr && window.zsdr.gpu"):
        try:
            browser = playwright_driver.chromium.launch(args=args)
        except Exception as error:   # no browser installed
            pytest.skip(f"no chromium: {str(error)[:100]}")
        browsers.append(browser)
        page = browser.new_page()
        if init_script:
            page.add_init_script(init_script)
        url = gpu_mock_url if host is None else gpu_mock_url.replace("127.0.0.1", host)
        page.goto(f"{url}#rate={RATE_SPS}&fft={FFT_SIZE}&rps=60&window=1&running=1")
        page.wait_for_function(ready, timeout=15000)
        return page

    yield open_with
    for browser in browsers:
        browser.close()


def hint_command(page):
    command = page.locator("#gpu-hint-command")
    return command.inner_text() if command.count() else None


def test_gpu_hint_software_webgl_shows_the_vulkan_flag_and_no_origin_flag(open_gpu_page):
    page = open_gpu_page(GL_ARGS)
    gpu = page.evaluate("window.zsdr.gpu")
    assert gpu["webgl_software"] and gpu["secure_context"], gpu   # 127.0.0.1 is a secure origin
    assert hint_command(page) == f"chromium {VULKAN_FLAG}"
    text = page.locator("#gpu-hint").inner_text()
    assert "chrome://gpu" in text and "costs samples" in text and "Quit all Chromium windows" in text


def test_gpu_hint_a_plain_http_origin_adds_the_quoted_origin_flag(open_gpu_page):
    page = open_gpu_page([*GL_ARGS, f"--host-resolver-rules=MAP {INSECURE_HOST} 127.0.0.1"], host=INSECURE_HOST)
    assert not page.evaluate("window.zsdr.gpu.secure_context")
    origin = page.evaluate("location.origin")
    assert hint_command(page) == f"chromium {VULKAN_FLAG} '{ORIGIN_FLAG}{origin}'"


def test_gpu_hint_dismissed_stays_away_after_a_reload(open_gpu_page):
    page = open_gpu_page(GL_ARGS)
    page.click("#gpu-hint-dismiss")
    assert page.locator("#gpu-hint").count() == 0
    page.reload()
    page.wait_for_function("window.zsdr && window.zsdr.gpu", timeout=15000)
    assert page.locator("#gpu-hint").count() == 0


def test_gpu_hint_absent_for_a_gpu_renderer_even_without_webgpu(open_gpu_page):
    page = open_gpu_page(GPU_ARGS, init_script="delete Navigator.prototype.gpu;",   # WebGPU missing, WebGL on the GPU
                         ready=f"(window.zsdr && window.zsdr.gpu) || {WEBGL2_MESSAGE}")
    if page.evaluate("window.zsdr.gpu === null || window.zsdr.gpu.webgl_software"):
        pytest.skip("no GPU on this host: no WebGL2 or only a software renderer")
    assert page.locator("#gpu-hint").count() == 0
    page.wait_for_function("window.zsdr.gpu.webgpu === false", timeout=5000)   # reported, not shown


def test_gpu_hint_does_not_wait_for_a_hanging_webgpu_adapter(open_gpu_page):
    page = open_gpu_page(GL_ARGS, init_script=HANGING_WEBGPU)
    assert hint_command(page) is not None
    assert page.evaluate("window.zsdr.gpu.webgpu") in (None, False)   # not answered yet (or the 2 s are over: loaded host)
    page.wait_for_function("window.zsdr.gpu.webgpu === false", timeout=6000)   # the 2 s timeout


def test_gpu_hint_missing_webgl2_is_said_with_the_command_line(open_gpu_page):
    page = open_gpu_page(GL_ARGS, init_script=NO_WEBGL2, ready=WEBGL2_MESSAGE)
    assert page.evaluate("window.zsdr.gpu.webgl_renderer") is None
    text = page.locator("#status-message").inner_text()
    assert f"chromium {VULKAN_FLAG}" in text and "chrome://gpu" in text, text


def test_gpu_hint_another_start_error_gives_no_gpu_advice(open_gpu_page):
    broken = "HTMLCanvasElement.prototype.getContext = function () { throw new Error('shader boom'); };"
    page = open_gpu_page(GL_ARGS, init_script=broken,
                         ready="/shader boom/.test(document.getElementById('status-message')?.textContent || '')")
    text = page.locator("#status-message").inner_text()
    assert "Cannot start: shader boom" in text and "chrome://gpu" not in text, text
