# SPDX-License-Identifier: GPL-3.0-or-later
"""zsdr-qt in headless Chromium (Playwright) against the mock board: the Qt for WebAssembly app is built with
`make -C web/zsdr-qt` and served by the mock server. The workers of web/zsdr-core must run, their rows must
reach C++ (window.zsdr.qt_rows), the canvas must show the QML text and the console must stay free of errors.

Working command (NixOS, from the repository root; the first nix-shell builds Qt for wasm, about an hour):
  nix-shell web/zsdr-qt/shell.nix --run 'python3 -m pytest -q tests/host/test_zsdr_qt_page.py'
"""

import contextlib
import gzip
import http.server
import json
import re
import shutil
import struct
import subprocess
import sys
import threading
import time
import urllib.request
import zlib

import pytest

from conftest import REPO
from host_load_probe import HOST_PROBE_INIT, describe, host_slowdown_between, is_loaded, skip_unless_host_idle
from zsdr_web_dist import build_dist

pytest.importorskip("playwright")
pytest.importorskip("websockets")
from playwright.sync_api import TimeoutError as PlaywrightTimeout, sync_playwright  # noqa: E402

GL_ARGS = ["--use-angle=swiftshader", "--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"]
LOAD_TIMEOUT_MS = 60000
ROWS_WANTED = 100
# The height leaves room for the banner of gpu_check.js (software WebGL in this browser), which takes about 160 px
# above the canvas.
VIEWPORT = {"width": 960, "height": 800}
# The default layout of qml/Main.qml, in canvas pixels: the plots fill the window between the margin and the dock
# area of the two panels on the right (320 px); the dB axis is left of the plots, the x axis below the waterfall,
# and the status bar is below all of it. test_the_plots_sit_where_the_layout_constants_say reads the boxes from
# window.zsdr.qt_layout() and fails when one of these constants no longer holds.
MARGIN_PX = 8
DOCK_WIDTH_PX = 320
Y_AXIS_WIDTH_PX = 40
X_AXIS_HEIGHT_PX = 22
PLOT_LEFT_PX = MARGIN_PX + Y_AXIS_WIDTH_PX
PLOT_WIDTH_PX = VIEWPORT["width"] - MARGIN_PX - PLOT_LEFT_PX - DOCK_WIDTH_PX
SPECTRUM_HEIGHT_PX = 200
MENU_BAR_HEIGHT_PX = 43   # the menu bar and the spacing below it, measured in the layout
SPECTRUM_TOP_PX = MARGIN_PX + MENU_BAR_HEIGHT_PX
WATERFALL_TOP_PX = SPECTRUM_TOP_PX + SPECTRUM_HEIGHT_PX
WATERFALL_ROWS_PX = 90   # of its pixel rows: one history row per pixel row, ROWS_WANTED rows have arrived
TONE_COLUMN_TOLERANCE_PX = 6
FFT_SIZE = 1024
TONE_BIN = FFT_SIZE // 2 + round(125000 / 1250000 * FFT_SIZE)   # the mock's defaults: tone 125 kHz at 1.25 MS/s
TONE_BIN_TOLERANCE = 3
RATE_AFTER_CHANGE_SPS = 2500000
TONE_BIN_AFTER_RATE_CHANGE = FFT_SIZE // 2 + round(125000 / RATE_AFTER_CHANGE_SPS * FFT_SIZE)
ROWS_AFTER_RATE_CHANGE = 30   # new rows to wait for; the rows of the old rate stay below them
NEW_ROWS_PX = 10             # the top pixel rows of the waterfall, newest first
OLD_ROWS_PX = (70, 90)       # pixel rows that still show the old tone, ROWS_AFTER_RATE_CHANGE + in flight < 70
ROWS_IN_FLIGHT_MAX = 200   # rows the DSP worker posted that C++ has not been given yet when both are read
DOWNLOAD_PARTS = 4   # the loading screen test releases the wasm in this many parts
SCRIPT_FAILURE_WAIT_MS = 4000   # a failed start must stay failed while the wasm would arrive
BROKEN_DOWNLOAD_BYTES = 100000   # of zsdr_qt.wasm, then the body ends
GZIP_DIST_MAX_BYTES = 10 * 1000 * 1000   # every file of the dist gzipped on its own (-9), as the board serves it


@pytest.fixture(scope="module")
def dist():
    if shutil.which("qt-cmake") is None:
        pytest.skip("qt-cmake of Qt for wasm is not on PATH: run inside nix-shell web/zsdr-qt/shell.nix")
    return build_dist()


@contextlib.contextmanager
def mock_board(dist, *args):
    """The mock server serving the dist, with extra options; yields its URL."""
    proc = subprocess.Popen([sys.executable, str(REPO / "apps/zsdr-web/tools/mock_server.py"), "--port", "0",
                             "--www", str(dist), *args], stdout=subprocess.PIPE, text=True)
    port = re.search(r":(\d+)/", proc.stdout.readline()).group(1)
    try:
        yield f"http://127.0.0.1:{port}/"
    finally:
        proc.terminate()
        proc.wait(5)


@pytest.fixture(scope="module")
def mock_url(dist):
    with mock_board(dist) as url:
        yield url


@pytest.fixture(scope="module")
def browser():
    """One browser for the module: only one sync Playwright can run at a time."""
    with sync_playwright() as pw:
        try:
            chromium = pw.chromium.launch(args=GL_ARGS)
        except Exception as error:   # no browser installed
            pytest.skip(f"no chromium: {str(error)[:100]}")
        yield chromium
        chromium.close()


APP_LIST_PROBE_PATH = "/apps"


def is_standalone_probe(msg):
    """The standalone firmware has no app list: the page's probe of /apps ends in a 404 that Chrome logs."""
    return msg.location.get("url", "").endswith(APP_LIST_PROBE_PATH) and "404" in msg.text


def record_console_errors(page, errors):
    page.on("console", lambda msg: errors.append(msg.text) if msg.type == "error" and not is_standalone_probe(msg) else None)
    page.on("pageerror", lambda exc: errors.append(str(exc)))


@pytest.fixture(scope="module")
def open_page(browser):
    """open_page(url, keep=False, init_script=None) -> (page, console errors); a page closes with its test unless it
    is kept, then at the end of the module. The app draws every frame, so a page left open would starve the later
    tests."""
    pages = []
    kept = []

    def open_it(url, keep=False, init_script=None):
        errors = []
        page = browser.new_page(viewport=VIEWPORT)
        if init_script:
            page.add_init_script(init_script)
        pages.append(page)
        if keep:
            kept.append(page)
        record_console_errors(page, errors)
        page.goto(url)
        return page, errors

    def close_unkept():
        for page in [page for page in pages if page not in kept]:
            pages.remove(page)
            page.close()

    def close_kept():
        for page in kept:
            page.close()
            pages.remove(page)
        kept.clear()

    open_it.close_unkept = close_unkept
    open_it.close_kept = close_kept
    yield open_it
    for page in pages:
        page.close()


@pytest.fixture(autouse=True)
def close_the_pages_of_the_test(open_page):
    yield
    open_page.close_unkept()


@pytest.fixture
def alone(open_page):
    """Only the page of the test is open: the performance warning judges how fast this machine draws, and the kept
    page of `run` (it draws every frame, also frozen) would take its share. `run` opens its page again."""
    open_page.close_kept()


@pytest.fixture(scope="module")
def run_cache():
    return {}


@pytest.fixture
def run(mock_url, open_page, run_cache):
    """The page after it has received ROWS_WANTED rows in C++: (page, console errors, canvas screenshot). Opened
    again when `alone` closed it since."""
    if "page" not in run_cache or run_cache["page"].is_closed():
        page, errors = open_page(mock_url, keep=True)
        page.wait_for_function(f"window.zsdr && window.zsdr.qt_rows >= {ROWS_WANTED}", timeout=LOAD_TIMEOUT_MS)
        page.wait_for_timeout(1000)   # the scene graph draws the counter after the signal
        run_cache.update(page=page, errors=errors, png=page.locator("canvas").first.screenshot())
    return run_cache["page"], run_cache["errors"], run_cache["png"]


def decode_png(data):
    """Pixels of an 8-bit, non-interlaced RGB or RGBA PNG as (width, height, bytes per pixel, rows)."""
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    pos, idat, header = 8, b"", None
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + length]
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat += body
        pos += 12 + length
    width, height, depth, color_type = header[:4]
    assert depth == 8 and color_type in (2, 6)
    bpp = 3 if color_type == 2 else 4
    raw = zlib.decompress(idat)
    stride = width * bpp
    rows, prev = [], bytearray(stride)
    for y in range(height):
        start = y * (stride + 1)
        row = bytearray(raw[start + 1:start + 1 + stride])
        unfilter(raw[start], row, prev, bpp)
        rows.append(row)
        prev = row
    return width, height, bpp, rows


def paeth(left, up, up_left):
    estimate = left + up - up_left
    distances = (abs(estimate - left), abs(estimate - up), abs(estimate - up_left))
    return (left, up, up_left)[distances.index(min(distances))]


def unfilter(kind, row, prev, bpp):
    for i in range(len(row)):
        left = row[i - bpp] if i >= bpp else 0
        up = prev[i]
        up_left = prev[i - bpp] if i >= bpp else 0
        predictor = (0, left, up, (left + up) // 2, paeth(left, up, up_left))[kind]
        row[i] = (row[i] + predictor) & 0xFF


def test_workers_become_ready_and_rows_reach_cpp(run):
    page = run[0]
    state = page.evaluate("""(() => { const z = window.zsdr;
      return { ready: z.ready, rows: z.rows, qt_rows: z.qt_rows, bins: z.bins, qt_bins: z.qt_bins,
               peak: z.qt_peak_bin, copy_ms: z.qt_copy_ms }; })()""")
    assert state["ready"] is True
    assert state["bins"] == state["qt_bins"] == FFT_SIZE
    assert 0 <= state["rows"] - state["qt_rows"] < ROWS_IN_FLIGHT_MAX, state
    assert abs(state["peak"] - TONE_BIN) <= TONE_BIN_TOLERANCE, state
    print(f"row copy into C++: {state['copy_ms']:.2f} ms for {state['qt_rows']} rows of {state['bins']} bins")


def column_distances(png, top_px, rows_px):
    """For each x of the plot area: distance of the column's mean colour from the median column's."""
    width, _, bpp, rows = decode_png(png)
    sums = [[0, 0, 0] for _ in range(PLOT_WIDTH_PX)]
    for row in rows[top_px:top_px + rows_px]:
        for x in range(PLOT_WIDTH_PX):
            pixel = row[(PLOT_LEFT_PX + x) * bpp:(PLOT_LEFT_PX + x) * bpp + 3]
            for channel in range(3):
                sums[x][channel] += pixel[channel]
    means = [[value / rows_px for value in column] for column in sums]
    median = [sorted(column[channel] for column in means)[len(means) // 2] for channel in range(3)]
    return [sum(abs(column[channel] - median[channel]) for channel in range(3)) for column in means]


def test_waterfall_rows_are_drawn(run):
    state = run[0].evaluate("({ qt_rows: window.zsdr.qt_rows, drawn: window.zsdr.qt_drawn_rows })")
    assert state["drawn"] > 0
    assert 0 <= state["qt_rows"] - state["drawn"] < ROWS_IN_FLIGHT_MAX, state


def test_tone_is_a_bright_column_at_its_bin(run):
    distances = column_distances(run[2], WATERFALL_TOP_PX, WATERFALL_ROWS_PX)
    tone_x = (TONE_BIN + 0.5) / FFT_SIZE * PLOT_WIDTH_PX
    peak_x = distances.index(max(distances))
    assert abs(peak_x - tone_x) <= TONE_COLUMN_TOLERANCE_PX, (peak_x, tone_x)


def test_no_console_errors(run):
    assert run[1] == []


def test_dist_gzip_size(dist):
    sizes = {path.name: len(gzip.compress(path.read_bytes(), 9)) for path in dist.rglob("*") if path.is_file()}
    total = sum(sizes.values())
    print(f"dist: {total} B gzip -9 of {len(sizes)} files, largest {max(sizes, key=sizes.get)}")
    assert total < GZIP_DIST_MAX_BYTES, sizes


def wait_for_stream(page):
    page.wait_for_function("window.zsdr && window.zsdr.qt_rows > 0", timeout=LOAD_TIMEOUT_MS)


def test_configure_hook_reaches_the_board(mock_url, open_page):
    page, errors = open_page(mock_url)
    wait_for_stream(page)
    page.evaluate("window.zsdr.configure({ freq_mhz: 2450, rate: 2500000, gain: 30 })")
    page.wait_for_function("window.zsdr.stats && window.zsdr.stats.freq_hz === 2450e6 "
                           "&& window.zsdr.stats.rate_hz === 2500000", timeout=10000)
    state = page.evaluate("({ freq: window.zsdr.qt_freq_mhz, rate: window.zsdr.qt_rate, gain: window.zsdr.qt_gain })")
    assert state == {"freq": 2450, "rate": 2500000, "gain": "30"}
    assert errors == []


def test_set_freq_mhz_hook_clamps_to_the_boards_range(mock_url, open_page):
    page, _ = open_page(mock_url)
    wait_for_stream(page)
    page.evaluate("window.zsdr.set_freq_mhz(3000)")
    page.wait_for_function("window.zsdr.stats && window.zsdr.stats.freq_hz === 2900e6", timeout=10000)
    assert page.evaluate("window.zsdr.qt_freq_mhz") == 2900


def test_the_max_hold_is_cleared_by_a_retune_and_by_a_rate_change(mock_url, open_page):
    page, _ = open_page(mock_url)
    wait_for_stream(page)
    for change in ("window.zsdr.set_freq_mhz(2450)", "window.zsdr.configure({ rate: 2000000 })"):
        page.evaluate("window.zsdr.set_paused(false)")
        page.wait_for_function("window.zsdr.qt_hold_peak > -100", timeout=10000)   # the hold has a signal
        page.evaluate("window.zsdr.set_paused(true)")   # a paused display does not refill the hold
        before = page.evaluate("window.zsdr.qt_hold_peak")
        resets = page.evaluate("window.zsdr.qt_hold_resets")
        page.evaluate(change)
        page.wait_for_function(f"window.zsdr.qt_hold_resets > {resets}", timeout=10000)
        assert page.evaluate("window.zsdr.qt_hold_peak") < before - 50


def click_control(page, name):
    """Click the middle of the control the layout hook names; returns its box."""
    item = next(item for item in page.evaluate("window.zsdr.qt_layout()") if item["name"] == name)
    canvas = page.locator("canvas").first.bounding_box()
    page.mouse.click(canvas["x"] + item["x"] + item["width"] / 2, canvas["y"] + item["y"] + item["height"] / 2)
    return item


def item_box(page, name):
    """The box of a named item in canvas pixels, from the layout hook."""
    return next(item for item in page.evaluate("window.zsdr.qt_layout()") if item["name"] == name)


def test_the_plots_sit_where_the_layout_constants_say(mock_url, open_page):
    page, errors = open_running(open_page, mock_url)
    spectrum = item_box(page, "spectrum")
    waterfall = item_box(page, "waterfall")
    assert (spectrum["x"], spectrum["y"], spectrum["width"], spectrum["height"]) \
        == (PLOT_LEFT_PX, SPECTRUM_TOP_PX, PLOT_WIDTH_PX, SPECTRUM_HEIGHT_PX)
    assert (waterfall["x"], waterfall["y"], waterfall["width"]) == (PLOT_LEFT_PX, WATERFALL_TOP_PX, PLOT_WIDTH_PX)
    x_axis = item_box(page, "xAxis")
    assert (x_axis["x"], x_axis["height"], x_axis["y"]) \
        == (PLOT_LEFT_PX, X_AXIS_HEIGHT_PX, waterfall["y"] + waterfall["height"])
    status = item_box(page, "status")
    assert (status["x"], status["width"]) == (0, VIEWPORT["width"])
    assert status["y"] >= x_axis["y"] + x_axis["height"]
    assert errors == []


def test_arrow_keys_and_the_wheel_step_the_number_boxes(mock_url, open_page):
    page, errors = open_page(mock_url)
    wait_for_stream(page)
    page.wait_for_function("window.zsdr.qt_layout().some((item) => item.name === 'freq')", timeout=LOAD_TIMEOUT_MS)
    freq = page.evaluate("window.zsdr.qt_freq_mhz")
    click_control(page, "freq")
    page.keyboard.press("ArrowUp")
    page.wait_for_function(f"Math.abs(window.zsdr.qt_freq_mhz - {freq + 0.001}) < 1e-9", timeout=10000)
    page.keyboard.press("ArrowDown")
    page.keyboard.press("ArrowDown")
    page.wait_for_function(f"Math.abs(window.zsdr.qt_freq_mhz - {freq - 0.001}) < 1e-9", timeout=10000)
    low = page.evaluate("window.zsdr.qt_db_min")
    click_control(page, "dbMin")
    page.keyboard.press("ArrowUp")
    page.wait_for_function(f"window.zsdr.qt_db_min === {low + 5}", timeout=5000)
    item = click_control(page, "dbMax")
    high = page.evaluate("window.zsdr.qt_db_max")
    page.mouse.wheel(100, 0)    # a horizontal swipe is no step
    page.wait_for_timeout(500)
    assert page.evaluate("window.zsdr.qt_db_max") == high
    page.mouse.wheel(0, -100)   # the wheel up steps up, over the focused box
    page.wait_for_function(f"window.zsdr.qt_db_max === {high + 5}", timeout=5000)
    assert errors == [], item


def test_the_wheel_does_nothing_on_a_box_that_has_no_focus(mock_url, open_page):
    page, errors = open_page(mock_url)
    wait_for_stream(page)
    page.wait_for_function("window.zsdr.qt_layout().some((item) => item.name === 'dbMax')", timeout=LOAD_TIMEOUT_MS)
    item = next(item for item in page.evaluate("window.zsdr.qt_layout()") if item["name"] == "dbMax")
    canvas = page.locator("canvas").first.bounding_box()
    high = page.evaluate("window.zsdr.qt_db_max")
    page.mouse.move(canvas["x"] + item["x"] + item["width"] / 2, canvas["y"] + item["y"] + item["height"] / 2)
    page.mouse.wheel(0, -100)
    page.wait_for_timeout(500)
    assert page.evaluate("window.zsdr.qt_db_max") == high
    assert errors == []


NARROW_WIDTH_PX = 600


LAYOUT_SETTLE_TRIES = 20
LAYOUT_SETTLE_MS = 100


def test_panels_and_status_stay_inside_a_narrow_window(mock_url, open_page):
    page, errors = open_page(mock_url)
    wait_for_stream(page)
    page.set_viewport_size({"width": NARROW_WIDTH_PX, "height": VIEWPORT["height"]})
    page.wait_for_function(f"window.zsdr.qt_layout().some((item) => item.name === 'plots' "
                           f"&& item.width < {NARROW_WIDTH_PX})", timeout=10000)
    page.evaluate("window.zsdr.qt_set_status(Array(40).fill('a long message of words').join(' '))")
    page.wait_for_function("window.zsdr.qt_layout().some((item) => item.name === 'statusMessage' "
                           "&& item.height > 40)", timeout=10000)   # it wrapped into lines
    for _ in range(LAYOUT_SETTLE_TRIES):   # the Flow places its items a frame after the Text found its width
        items = page.evaluate("window.zsdr.qt_layout()")
        names = {item["name"] for item in items}
        assert {"freq", "dbMax", "bandZigbee", "statusField", "statusMessage", "status"} <= names
        # Only the width counts: a panel taller than the window scrolls.
        outside = [item for item in items if item["x"] < -0.5 or item["x"] + item["width"] > NARROW_WIDTH_PX + 0.5]
        if not outside:
            break
        page.wait_for_timeout(LAYOUT_SETTLE_MS)
    assert outside == []
    status = item_box(page, "status")
    message = item_box(page, "statusMessage")
    canvas_height_px = page.locator("canvas").first.bounding_box()["height"]
    assert status["y"] + status["height"] <= canvas_height_px + 0.5 and message["y"] >= status["y"]   # in the bar
    assert errors == []


def test_stop_and_start_reach_the_board(mock_url, open_page):
    page, _ = open_page(mock_url)
    wait_for_stream(page)
    page.evaluate("window.zsdr.configure({ running: false })")
    page.wait_for_function("window.zsdr.qt_running === false", timeout=5000)
    page.wait_for_timeout(1000)
    rows = page.evaluate("window.zsdr.qt_rows")
    page.wait_for_timeout(1000)
    assert page.evaluate("window.zsdr.qt_rows") - rows < 5   # a stopped board sends nothing
    page.evaluate("window.zsdr.configure({ running: true })")
    page.wait_for_function(f"window.zsdr.qt_rows > {rows} + 20", timeout=10000)


def test_display_settings_configure_the_core(mock_url, open_page):
    page, _ = open_page(mock_url)
    wait_for_stream(page)
    page.evaluate("window.zsdr.configure({ fft_size: 2048 })")
    page.wait_for_function("window.zsdr.qt_bins === 2048", timeout=10000)


def test_set_db_hook_and_auto_db(mock_url, open_page):
    page, errors = open_page(mock_url)
    wait_for_stream(page)
    page.evaluate("window.zsdr.set_db(-50, -40)")
    assert page.evaluate("[window.zsdr.qt_db_min, window.zsdr.qt_db_max]") == [-50, -40]
    page.evaluate("window.zsdr.set_db(-40, -50)")   # low must stay below high
    assert page.evaluate("[window.zsdr.qt_db_min, window.zsdr.qt_db_max]") == [-50, -40]
    page.evaluate("window.zsdr.auto_db()")
    low, high, peak = page.evaluate("[window.zsdr.qt_db_min, window.zsdr.qt_db_max, "
                                    "Math.max(...window.zsdr.last_max)]")
    assert low % 10 == 0 and high % 10 == 0 and high - low >= 30, (low, high)
    assert low < peak < high, (low, high, peak)
    assert errors == []


def test_refused_tune_is_reported_and_the_stream_still_starts(dist, open_page):
    with mock_board(dist, "--refuse-tune") as url:
        page, _ = open_page(url)
        wait_for_stream(page)   # rate, gain and start went out although the tune was refused
        assert "board: frequency not reachable" in page.evaluate("window.zsdr.qt_status")


def tone_x(bin_index, bins=FFT_SIZE):
    return (bin_index + 0.5) / bins * PLOT_WIDTH_PX


def waterfall_peak_x(png, top_px, rows_px):
    distances = column_distances(png, top_px, rows_px)
    return distances.index(max(distances))


def mean_color(png, top_px, rows_px):
    """Mean RGB of the plot area rows [top_px, top_px + rows_px)."""
    width, _, bpp, rows = decode_png(png)
    sums, count = [0, 0, 0], 0
    for row in rows[top_px:top_px + rows_px]:
        for x in range(PLOT_LEFT_PX, PLOT_LEFT_PX + PLOT_WIDTH_PX):
            for channel in range(3):
                sums[channel] += row[x * bpp + channel]
            count += 1
    return [value / count for value in sums]


def color_distance(first, second):
    return sum(abs(a - b) for a, b in zip(first, second))


def screenshot(page):
    page.wait_for_timeout(300)   # a frame after the last change
    return page.locator("canvas").first.screenshot()


def freeze(page):
    """Stop the plots taking rows and let the frame in flight finish; the screenshots after it are stable."""
    page.evaluate("window.zsdr.set_paused(true)")
    page.wait_for_function("window.zsdr.qt_paused === true", timeout=5000)
    page.wait_for_timeout(500)


def is_row_max_yellow(pixel):
    return pixel[0] > 200 and pixel[1] > 170 and pixel[2] < 130   # ROW_MAX_COLOR of spectrum_item.cpp


def spectrum_trace_tops(png):
    """For each x of the plot area: the topmost pixel row of the spectrum (from its top) with the max trace colour."""
    _, _, bpp, rows = decode_png(png)
    tops = []
    for x in range(PLOT_WIDTH_PX):
        column = range(SPECTRUM_TOP_PX, SPECTRUM_TOP_PX + SPECTRUM_HEIGHT_PX)
        hits = [y for y in column if is_row_max_yellow(rows[y][(PLOT_LEFT_PX + x) * bpp:(PLOT_LEFT_PX + x) * bpp + 3])]
        tops.append(hits[0] - SPECTRUM_TOP_PX if hits else SPECTRUM_HEIGHT_PX)
    return tops


def test_spectrum_shows_the_tone_as_a_peak(run):
    tops = spectrum_trace_tops(run[2])
    window = tops[round(tone_x(TONE_BIN)) - TONE_COLUMN_TOLERANCE_PX:round(tone_x(TONE_BIN)) + TONE_COLUMN_TOLERANCE_PX]
    median = sorted(tops)[len(tops) // 2]
    assert min(window) < median - 30, (min(window), median)
    assert min(window) == min(tops) or min(tops) < min(window) + 5   # the tone is the highest line, burst aside


WATERFALL_PROBE_WINDOW_MS = 10000   # the rows of the old rate must stay on screen for this long


def test_waterfall_scrolls_with_the_newest_row_at_the_top(mock_url, open_page):
    page, errors = open_page(mock_url, init_script=HOST_PROBE_INIT)
    page.wait_for_function(f"window.zsdr && window.zsdr.qt_rows >= {ROWS_WANTED}", timeout=LOAD_TIMEOUT_MS)
    page.evaluate(f"window.zsdr.configure({{ rate: {RATE_AFTER_CHANGE_SPS} }})")
    page.wait_for_function(f"window.zsdr.stats && window.zsdr.stats.rate_hz === {RATE_AFTER_CHANGE_SPS}", timeout=10000)
    rows = page.evaluate("window.zsdr.qt_rows")
    page.wait_for_function(f"window.zsdr.qt_rows >= {rows} + {ROWS_AFTER_RATE_CHANGE}", timeout=10000)
    freeze(page)
    png = screenshot(page)
    newest_x = waterfall_peak_x(png, WATERFALL_TOP_PX, NEW_ROWS_PX)
    oldest_x = waterfall_peak_x(png, WATERFALL_TOP_PX + OLD_ROWS_PX[0], OLD_ROWS_PX[1] - OLD_ROWS_PX[0])
    assert abs(newest_x - tone_x(TONE_BIN_AFTER_RATE_CHANGE)) <= TONE_COLUMN_TOLERANCE_PX, newest_x
    if abs(oldest_x - tone_x(TONE_BIN)) > TONE_COLUMN_TOLERANCE_PX:   # a loaded host scrolls the old rows away
        skip_unless_host_idle(page, WATERFALL_PROBE_WINDOW_MS, f"oldest rows at x {oldest_x}")
    assert errors == []


def test_db_range_and_colormap_change_the_pixels(mock_url, open_page):
    page, _ = open_page(mock_url)
    page.wait_for_function(f"window.zsdr && window.zsdr.qt_rows >= {ROWS_WANTED}", timeout=LOAD_TIMEOUT_MS)
    freeze(page)
    area = (WATERFALL_TOP_PX, WATERFALL_ROWS_PX)
    reference = mean_color(screenshot(page), *area)
    page.evaluate("window.zsdr.set_db(-40, -30)")
    shifted = mean_color(screenshot(page), *area)
    assert color_distance(reference, shifted) > 30, (reference, shifted)
    page.evaluate("window.zsdr.set_colormap('gray')")
    gray = mean_color(screenshot(page), *area)
    assert max(gray) - min(gray) < 3, gray   # the grey ramp has no hue


def test_pause_stops_new_rows(mock_url, open_page):
    page, _ = open_page(mock_url)
    wait_for_stream(page)
    freeze(page)
    drawn = page.evaluate("window.zsdr.qt_drawn_rows")
    rows = page.evaluate("window.zsdr.qt_rows")
    page.wait_for_timeout(1000)
    assert page.evaluate("window.zsdr.qt_rows") > rows + 20   # the stream goes on
    assert page.evaluate("window.zsdr.qt_drawn_rows") == drawn
    page.evaluate("window.zsdr.set_paused(false)")
    page.wait_for_function(f"window.zsdr.qt_drawn_rows > {drawn} + 20", timeout=10000)


CONTEXT_LOSS_GAP_MS = 500   # the context stays lost for this long, as a GPU reset does

QT_GL = """() => {   // Qt puts its canvas into a shadow root
  const roots = [document, ...[...document.querySelectorAll('*')].map((node) => node.shadowRoot).filter(Boolean)];
  return roots.map((root) => root.querySelector('canvas')).find(Boolean).getContext('webgl2');
}"""

LOSE_THE_CONTEXT = """async (gap_ms) => {
  const lose = (%s)().getExtension('WEBGL_lose_context');
  lose.loseContext();
  await new Promise((resolve) => setTimeout(resolve, gap_ms));
  lose.restoreContext();
}""" % QT_GL


def assert_the_waterfall_shows_the_tone(page):
    """The brightest column of the waterfall is the tone's: an undrawn or blank waterfall has none."""
    distances = column_distances(screenshot(page), WATERFALL_TOP_PX, WATERFALL_ROWS_PX)
    tone_x = (TONE_BIN + 0.5) / FFT_SIZE * PLOT_WIDTH_PX
    assert abs(distances.index(max(distances)) - tone_x) <= TONE_COLUMN_TOLERANCE_PX, distances.index(max(distances))


def test_a_lost_webgl_context_is_rebuilt(mock_url, open_page):
    page, errors = open_page(mock_url)
    wait_for_stream(page)
    page.evaluate("window.__old_document = true")   # a marker that only the document before the loss has
    with page.expect_navigation(timeout=LOAD_TIMEOUT_MS):   # the restore reloads the page
        page.evaluate(LOSE_THE_CONTEXT, CONTEXT_LOSS_GAP_MS)
    assert page.evaluate("window.__old_document") is None
    page.wait_for_function("window.zsdr && window.zsdr.qt_drawn_rows > 50", timeout=LOAD_TIMEOUT_MS)   # rows are drawn
    assert not page.evaluate(f"({QT_GL})().isContextLost()")
    assert_the_waterfall_shows_the_tone(page)   # not blank
    assert not errors, errors


def test_a_context_epoch_seen_while_closed_is_forgotten_at_the_next_open(dist, open_page):
    """The worker keeps posting the stats of the old connection while the socket is closed. A board that comes
    back with the same epoch number must still get its context shown: the axis follows it, the hold restarts."""
    with mock_board(dist) as url:
        page, _ = open_page(url)
        wait_for_stream(page)
    page.wait_for_function("window.zsdr.qt_status_fields.split('|')[0].includes('closed')", timeout=10000)
    # a stats message of the old connection must go through the bridge after the close: clear the hook's copy and
    # wait for the worker's next one, which carries the old context
    page.evaluate("window.zsdr.stats = null")
    page.wait_for_function("window.zsdr.stats !== null", timeout=10000)
    stale = page.evaluate("window.zsdr.stats")
    assert stale["contexts"] > 0
    resets = page.evaluate("window.zsdr.qt_hold_resets")
    fresh = {**stale, "freq_hz": stale["freq_hz"] + 40e6}   # the same epoch number, another frequency
    page.evaluate("""(stats) => {   // in one call: no stale message of the worker between the open and the context
        window.zsdr.qt_worker_message({ type: 'open' });
        for (let op = 0; op < 4; op++)   // the board answers the settings of the open: tune, rate, gain, start
            window.zsdr.qt_worker_message({ type: 'ctl', message: { op: 'ack', epoch: stats.epoch } });
        window.zsdr.qt_worker_message({ type: 'stats', stats });
    }""", fresh)
    shown_mhz = fresh["freq_hz"] / 1e6
    page.wait_for_function(f"window.zsdr.qt_x_ticks.startsWith('{int(shown_mhz) - 1}.')", timeout=10000)   # the axis
    assert page.evaluate("window.zsdr.qt_hold_resets") > resets   # the hold starts over
    assert page.evaluate("window.zsdr.qt_freq_mhz") == shown_mhz   # the control shows the board's frequency


def test_fft_size_change_still_draws_the_tone(mock_url, open_page):
    page, errors = open_page(mock_url)
    wait_for_stream(page)
    page.evaluate("window.zsdr.configure({ fft_size: 2048 })")
    page.wait_for_function("window.zsdr.qt_bins === 2048", timeout=10000)
    page.wait_for_function(f"window.zsdr.qt_rows >= 100 + {ROWS_WANTED}", timeout=10000)
    freeze(page)
    png = screenshot(page)
    expected = tone_x(2 * TONE_BIN + 1, 2 * FFT_SIZE)   # the same frequency in a twice as wide FFT
    assert abs(waterfall_peak_x(png, WATERFALL_TOP_PX, NEW_ROWS_PX) - expected) <= TONE_COLUMN_TOLERANCE_PX
    assert not page.evaluate("window.zsdr.qt_render_error")
    assert errors == []


SETTINGS_FIELDS = ("({ fft: window.zsdr.qt_fft_size, window: window.zsdr.qt_window, rps: window.zsdr.qt_rows_per_s, "
                   "reduction: window.zsdr.qt_reduction, wifi: window.zsdr.qt_band_wifi, ble: window.zsdr.qt_band_ble, "
                   "zigbee: window.zsdr.qt_band_zigbee, dbmin: window.zsdr.qt_db_min, dbmax: window.zsdr.qt_db_max, "
                   "colormap: window.zsdr.qt_colormap })")
HASH_FIELDS = "Object.fromEntries(new URLSearchParams(location.hash.slice(1)))"
# The settings of a page opened without a hash. The rate is the one of the board's /info, which the Qt page picks.
DEFAULT_STATE = {"freq": "2437", "rate": "1250000", "gain": "auto", "fft": "1024", "window": "1", "reduction": "max",
                 "rps": "60", "dbmin": "-110", "dbmax": "-10", "colormap": "turbo", "wifi": "1", "ble": "1",
                 "zigbee": "1", "running": "1"}
HASH_KEY_ORDER = ["freq", "rate", "gain", "fft", "window", "reduction", "rps", "dbmin", "dbmax", "colormap", "wifi",
                  "ble", "zigbee", "running"]


def test_hash_sets_the_controls_and_the_core(mock_url, open_page):
    page, errors = open_page(mock_url + "#freq=2450&rate=2500000&gain=30&fft=2048&window=2&reduction=mean&rps=30"
                             "&dbmin=-90&dbmax=-20&colormap=gray&wifi=0&ble=1&zigbee=0")
    wait_for_stream(page)
    page.wait_for_function("window.zsdr.qt_bins === 2048", timeout=10000)
    page.wait_for_function("window.zsdr.stats && window.zsdr.stats.freq_hz === 2450e6 "
                           "&& window.zsdr.stats.rate_hz === 2500000", timeout=10000)
    assert page.evaluate(SETTINGS_FIELDS) == {"fft": 2048, "window": 2, "rps": 30, "reduction": "mean", "wifi": False,
                                              "ble": True, "zigbee": False, "dbmin": -90, "dbmax": -20,
                                              "colormap": "gray"}
    assert page.evaluate("[window.zsdr.qt_freq_mhz, window.zsdr.qt_rate, window.zsdr.qt_gain]") == [2450, 2500000, "30"]
    rows = page.evaluate("window.zsdr.qt_rows")
    page.wait_for_timeout(2000)
    assert page.evaluate("window.zsdr.qt_rows") - rows < 90   # 30 rows/s: about 60 in 2 s, not the default 120
    assert errors == []


def test_invalid_hash_values_fall_back_to_the_defaults(mock_url, open_page):
    page, errors = open_page(mock_url + "#fft=3000&window=9&rps=999&reduction=median&colormap=nope&dbmin=5&dbmax=-5"
                             "&wifi=2&freq=abc&rate=7&gain=loud")
    wait_for_stream(page)
    assert page.evaluate(SETTINGS_FIELDS) == {"fft": 1024, "window": 1, "rps": 60, "reduction": "max", "wifi": True,
                                              "ble": True, "zigbee": True, "dbmin": -110, "dbmax": -10,
                                              "colormap": "turbo"}
    assert page.evaluate("[window.zsdr.qt_freq_mhz, window.zsdr.qt_rate, window.zsdr.qt_gain]") == [2437, 1250000,
                                                                                                    "auto"]
    assert page.evaluate("window.zsdr.qt_bins") == 1024
    assert errors == []


def test_partial_hash_is_completed_in_the_full_format(mock_url, open_page):
    page, _ = open_page(mock_url + "#window=2&ble=0")
    wait_for_stream(page)
    written = page.evaluate("location.hash.slice(1)")
    assert [pair.split("=")[0] for pair in written.split("&")] == HASH_KEY_ORDER
    assert page.evaluate(HASH_FIELDS) == {**DEFAULT_STATE, "window": "2", "ble": "0"}


def test_a_change_updates_the_hash(mock_url, open_page):
    page, errors = open_page(mock_url)
    wait_for_stream(page)
    page.evaluate("window.zsdr.configure({ fft_size: 512, window: 3, rows_per_s: 120, freq_mhz: 2450, gain: 30 })")
    page.evaluate("window.zsdr.set_colormap('viridis'); window.zsdr.set_reduction('mean'); "
                  "window.zsdr.set_band('zigbee', false); window.zsdr.set_db(-100, -30)")
    page.wait_for_function("window.zsdr.qt_bins === 512", timeout=10000)
    assert page.evaluate(HASH_FIELDS) == {**DEFAULT_STATE, "fft": "512", "window": "3", "rps": "120", "freq": "2450",
                                          "gain": "30", "colormap": "viridis", "reduction": "mean", "zigbee": "0",
                                          "dbmin": "-100", "dbmax": "-30"}
    page.evaluate("window.zsdr.configure({ running: false })")
    page.wait_for_function("window.zsdr.qt_running === false", timeout=5000)
    assert page.evaluate(HASH_FIELDS)["running"] == "0"
    assert errors == []


def test_reload_keeps_the_settings(mock_url, open_page):
    page, _ = open_page(mock_url)
    wait_for_stream(page)
    page.evaluate("window.zsdr.configure({ fft_size: 256 }); window.zsdr.set_band('ble', false)")
    page.wait_for_function("window.zsdr.qt_bins === 256", timeout=10000)
    page.reload()
    wait_for_stream(page)
    page.wait_for_function("window.zsdr.qt_bins === 256", timeout=10000)
    assert page.evaluate(SETTINGS_FIELDS)["ble"] is False


def test_invalid_settings_are_refused_with_a_status_message(mock_url, open_page):
    page, _ = open_page(mock_url)
    wait_for_stream(page)
    before = page.evaluate(SETTINGS_FIELDS)
    refusals = {"{ fft_size: 3000 }": "FFT size 3000", "{ window: 4 }": "window 4", "{ rows_per_s: 0 }": "0 rows",
                "{ rows_per_s: 241 }": "241 rows"}
    for options, what in refusals.items():
        page.evaluate("window.zsdr.configure(" + options + ")")
        page.wait_for_function(f"window.zsdr.qt_status.startsWith('refused: {what}')", timeout=5000)
        assert page.evaluate(SETTINGS_FIELDS) == before
    page.evaluate("window.zsdr.set_reduction('median'); window.zsdr.set_band('lora', true)")
    assert page.evaluate(SETTINGS_FIELDS) == before
    assert page.evaluate("window.zsdr.qt_bins") == 1024


def test_hash_followed_under_the_page_is_applied(mock_url, open_page):
    page, errors = open_page(mock_url)
    wait_for_stream(page)
    page.evaluate("location.hash = '#fft=512&colormap=gray&ble=0&freq=2450'")
    page.wait_for_function("window.zsdr.qt_bins === 512", timeout=10000)
    page.wait_for_function("window.zsdr.stats && window.zsdr.stats.freq_hz === 2450e6", timeout=10000)
    fields = page.evaluate(SETTINGS_FIELDS)
    assert (fields["ble"], fields["colormap"]) == (False, "gray")
    assert errors == []


# The hash format is pinned by golden vectors. They were captured once from the JS page (write_hash and
# read_hash of its controls.js), the format the Qt page keeps, before that page was retired. The Qt page is checked
# against them both ways: the settings it shows are written as the hash, and the hash read at the start gives the
# settings.
QT_STATE_FIELDS = ("({ freq: String(window.zsdr.qt_freq_mhz), rate: String(window.zsdr.qt_rate), "
                   "gain: window.zsdr.qt_gain, fft: String(window.zsdr.qt_fft_size), "
                   "window: String(window.zsdr.qt_window), reduction: window.zsdr.qt_reduction, "
                   "rps: String(window.zsdr.qt_rows_per_s), dbmin: String(window.zsdr.qt_db_min), "
                   "dbmax: String(window.zsdr.qt_db_max), colormap: window.zsdr.qt_colormap, "
                   "wifi: window.zsdr.qt_band_wifi ? '1' : '0', ble: window.zsdr.qt_band_ble ? '1' : '0', "
                   "zigbee: window.zsdr.qt_band_zigbee ? '1' : '0', running: window.zsdr.qt_running ? '1' : '0' })")
# (settings, the hash written for them)
HASH_VECTORS = [
    (DEFAULT_STATE,
     "#freq=2437&rate=1250000&gain=auto&fft=1024&window=1&reduction=max&rps=60&dbmin=-110&dbmax=-10&colormap=turbo"
     "&wifi=1&ble=1&zigbee=1&running=1"),
    ({"freq": "2450", "rate": "2500000", "gain": "30", "fft": "2048", "window": "2", "reduction": "mean", "rps": "30",
      "dbmin": "-90", "dbmax": "-20", "colormap": "gray", "wifi": "0", "ble": "1", "zigbee": "0", "running": "0"},
     "#freq=2450&rate=2500000&gain=30&fft=2048&window=2&reduction=mean&rps=30&dbmin=-90&dbmax=-20&colormap=gray"
     "&wifi=0&ble=1&zigbee=0&running=0"),
    ({"freq": "2437.5", "rate": "640000", "gain": "0", "fft": "256", "window": "3", "reduction": "max", "rps": "120",
      "dbmin": "-95.5", "dbmax": "-12.25", "colormap": "viridis", "wifi": "1", "ble": "0", "zigbee": "1",
      "running": "1"},   # fractions are kept as they are
     "#freq=2437.5&rate=640000&gain=0&fft=256&window=3&reduction=max&rps=120&dbmin=-95.5&dbmax=-12.25"
     "&colormap=viridis&wifi=1&ble=0&zigbee=1&running=1"),
]
# (hash read at the start, the settings that differ from DEFAULT_STATE). A value that is out of range or not a
# value of its kind is dropped and the default stays; the first of two equal keys wins; an unknown key is ignored.
PARSE_VECTORS = [
    ("#freq=2450&ble=0", {"freq": "2450", "ble": "0"}),
    ("#fft=3000&window=9&rps=999&reduction=median&colormap=nope&dbmin=5&dbmax=-5&wifi=2&freq=abc&gain=loud",
     {}),   # every value is invalid
    ("#fft=256&window=0&rps=1&reduction=min&colormap=magma&wifi=0&running=0",
     {"fft": "256", "window": "0", "rps": "1", "wifi": "0", "running": "0"}),   # window 0 and rps 1 are the lowest
    ("#fft=128&window=4&rps=0&reduction=mean&colormap=viridis&ble=0&zigbee=0&running=2",
     {"reduction": "mean", "colormap": "viridis", "ble": "0", "zigbee": "0"}),   # fft 128, window 4, rps 0 are out
    ("#fft=16384&window=3&rps=120&colormap=gray&wifi=true",
     {"window": "3", "rps": "120", "colormap": "gray"}),   # fft 16384 is too big, "true" is no flag
    ("#dbmin=-50&dbmax=-60", {}),   # a range with the minimum above the maximum is dropped as a pair
    ("#dbmin=-90.5&dbmax=-20.25&gain=30", {"gain": "30", "dbmin": "-90.5", "dbmax": "-20.25"}),
    ("#dbmin=-200&dbmax=10", {"dbmin": "-200", "dbmax": "10"}),
    ("#unknown=1&freq=2450&freq=2460", {"freq": "2450"}),
    ("#freq=2437.5&gain=0&gain=auto", {"freq": "2437.5", "gain": "0"}),
    ("", {}),
    # The rate. The retired JS page accepted any positive number in the hash and kept it only when /info offered it;
    # the Qt page accepts a whole number the board offers and takes the default of /info otherwise. The two agreed on
    # these cases and differed on a spelling like rate=1e6 that is not tested.
    ("#rate=0", {}),
    ("#rate=-1", {}),
    ("#rate=abc", {}),
    ("#rate=", {}),
    ("#rate=7", {}),   # a number, but the mock board does not offer it
    ("#rate=2500000", {"rate": "2500000"}),   # offered, not the default
    ("#rate=80000000", {"rate": "80000000"}),   # the 4+4 bit rate: offered by the mock, fits the integer of the hash
    # The pair dbmin, dbmax is checked after the single values (after the single values): a minimum that is not below
    # the maximum resets both, also when only one of them is in the hash and the other one is a default.
    ("#dbmin=-50&dbmax=-50", {}),
    ("#dbmin=-5", {}),   # above the default maximum -10
    ("#dbmax=-120", {}),   # below the default minimum -110
    ("#dbmin=abc&dbmax=-120", {}),   # the invalid minimum is the default -110, which is above -120
    ("#dbmin=-100", {"dbmin": "-100"}),   # a lone value that keeps the order stays
    # The boundaries of the integers and the lists.
    ("#rps=240", {"rps": "240"}),
    ("#rps=241", {}),
    ("#rps=30.5", {}),
    ("#fft=8192", {"fft": "8192"}),
    ("#fft=4096", {"fft": "4096"}),
    ("#fft=1000", {}),   # not a power of two
    ("#fft=1025", {}),
    ("#colormap=fire", {"colormap": "fire"}),
    # Blank and non-finite numbers are no numbers; a gain the board does not offer is replaced by its first one, a
    # frequency outside its range is clamped to the limit (offer_only_what_the_board_has).
    ("#freq=", {}),
    ("#gain=", {}),
    ("#freq=Infinity", {}),
    ("#gain=Infinity", {}),
    ("#gain=-3.5", {}),   # a number, but the mock board does not offer it
    ("#gain=40", {"gain": "40"}),
    ("#freq=3000", {"freq": "2900"}),
    ("#freq=1000", {"freq": "2200"}),
]


def wait_for_settings(page, state):
    """Wait until the controls show the state, the board has applied it and the hash has been written. The page
    follows the board's stats, which first show the old tune and rate of the shared mock board and later the ones this
    page sent: the state is only settled once the stats carry the new ones. A state that never comes is not an error
    here: the caller's assertion on the page shows what is there instead, as a diff and not as a timeout."""
    try:
        page.wait_for_function(f"window.zsdr.qt_fft_size === {state['fft']} && window.zsdr.qt_rate === {state['rate']}",
                               timeout=LOAD_TIMEOUT_MS)
        page.wait_for_function(f"window.zsdr.stats && window.zsdr.stats.rate_hz === {state['rate']}"
                               f" && window.zsdr.stats.freq_hz === {float(state['freq']) * 1e6}",
                               timeout=LOAD_TIMEOUT_MS)
    except PlaywrightTimeout:
        return
    page.wait_for_timeout(500)


def apply_settings(page, state):
    """Set the state, except running, through the hooks of the page, as the controls do."""
    options = {"freq_mhz": float(state["freq"]), "rate": int(state["rate"]), "gain": state["gain"],
               "fft_size": int(state["fft"]), "window": int(state["window"]), "rows_per_s": int(state["rps"])}
    page.evaluate(f"window.zsdr.configure({json.dumps(options)})")
    page.evaluate(f"window.zsdr.set_reduction({json.dumps(state['reduction'])})")
    page.evaluate(f"window.zsdr.set_colormap({json.dumps(state['colormap'])})")
    page.evaluate(f"window.zsdr.set_db({state['dbmin']}, {state['dbmax']})")
    for group in ("wifi", "ble", "zigbee"):
        page.evaluate(f"window.zsdr.set_band('{group}', {str(state[group] == '1').lower()})")


def stop_when_the_state_is_off(page, state):
    """The stop goes last: a board that is stopped before it has applied the tune and the rate never shows them."""
    if state["running"] == "0":
        page.evaluate("window.zsdr.configure({ running: false })")
        page.wait_for_function("window.zsdr.qt_running === false", timeout=5000)


def test_the_hash_the_qt_page_writes_is_the_golden_hash_in_its_key_order(mock_url, open_page):
    page, _ = open_page(mock_url)
    wait_for_stream(page)
    written = page.evaluate("location.hash")
    assert written == HASH_VECTORS[0][1]
    assert [pair.split("=")[0] for pair in written[1:].split("&")] == HASH_KEY_ORDER


@pytest.mark.parametrize("state, golden", HASH_VECTORS[1:])
def test_the_qt_page_writes_the_golden_hash_for_its_settings(mock_url, open_page, state, golden):
    """The page starts without a hash and gets the settings through its hooks: only a page that writes the hash
    can show the golden text, with the number formatting and the encoding of the golden vectors."""
    page, errors = open_page(mock_url)
    wait_for_stream(page)
    apply_settings(page, state)
    wait_for_settings(page, state)
    assert page.evaluate("[window.zsdr.stats.freq_hz, window.zsdr.stats.rate_hz]") == [
        float(state["freq"]) * 1e6, int(state["rate"])], "the board has not applied the settings"
    stop_when_the_state_is_off(page, state)
    page.wait_for_timeout(500)
    assert page.evaluate(QT_STATE_FIELDS) == state
    assert page.evaluate("location.hash") == golden
    assert errors == []


@pytest.mark.parametrize("state, golden", HASH_VECTORS)
def test_the_qt_page_reads_the_golden_hash_as_the_settings(mock_url, open_page, state, golden):
    page, errors = open_page(mock_url + golden)
    wait_for_settings(page, state)
    assert page.evaluate(QT_STATE_FIELDS) == state
    assert errors == []


@pytest.mark.parametrize("text, changed", PARSE_VECTORS, ids=[text or "empty" for text, _ in PARSE_VECTORS])
def test_the_qt_page_reads_a_hash_as_the_golden_settings(mock_url, open_page, text, changed):
    state = {**DEFAULT_STATE, **changed}
    page, errors = open_page(mock_url + text)
    wait_for_settings(page, state)
    assert page.evaluate(QT_STATE_FIELDS) == state
    assert errors == []


# Part C: axes, band overlays, the readout, the status bar and the load figures, the GPU hint and the load failure.
LANE_HEIGHT_PX = 11
LANE_ROWS_PX = 6        # the rows inside a 10 px mark, away from its border
BAND_LANES = {"wifi": 0, "ble": 5, "zigbee": 6}   # WiFi is staggered over lanes 0 to 4, channel 6 is in 0
BAND_VISIBLE_FREQ_MHZ = 2440   # inside WiFi channel 6, on BLE channel 19 and at the 802.15.4 channel 18
BAND_CHANGE_MIN = 20           # sum of the channel differences of the mean colour of a lane
LABEL_PIXEL_MIN = 40           # label pixels in an axis strip
REDUCTION_CHANGE_MIN = 10
ACCEPTED_AXIS_ERROR_MHZ = 0.003   # a canvas pixel is 1.4 kHz at the default span, a mouse step may be a pixel off
FRAME_MEAN_MAX_MS = 1000   # software WebGL with several open pages: 300 ms was seen
PAUSED_SETTLE_MS = 2500
PAUSED_FRAME_MEAN_MS = (8, 40)   # the display interval is 16.7 ms; software WebGL needs some of it
PAUSED_FRAME_MAX_MS = 400   # a frame that is not drawn for a second would read 1000 or more


def bright_pixels(png, left_px, top_px, width_px, height_px, minimum=110):
    """Pixels of the area whose every channel is at least `minimum`: the axis labels (grey on the dark background)."""
    _, _, bpp, rows = decode_png(png)
    return sum(1 for row in rows[top_px:top_px + height_px] for column in range(left_px, left_px + width_px)
               if min(row[column * bpp:column * bpp + 3]) >= minimum)


def canvas_height(png):
    return decode_png(png)[1]


def open_running(open_page, mock_url, hash_text=""):
    page, errors = open_page(mock_url + hash_text)
    page.wait_for_function(f"window.zsdr && window.zsdr.qt_rows >= {ROWS_WANTED}", timeout=LOAD_TIMEOUT_MS)
    return page, errors


def test_axes_have_labels_in_the_hook_and_on_the_canvas(run):
    page, _, png = run
    assert page.evaluate("window.zsdr.qt_y_ticks") == ",".join(str(db) for db in range(-110, 0, 10))
    x_ticks = page.evaluate("window.zsdr.qt_x_ticks").split(",")
    assert x_ticks == ["2436.4", "2436.6", "2436.8", "2437.0", "2437.2", "2437.4", "2437.6"]
    x_strip_top = item_box(page, "xAxis")["y"]
    assert bright_pixels(png, PLOT_LEFT_PX, x_strip_top, PLOT_WIDTH_PX, X_AXIS_HEIGHT_PX) >= LABEL_PIXEL_MIN
    assert bright_pixels(png, MARGIN_PX, SPECTRUM_TOP_PX, Y_AXIS_WIDTH_PX, SPECTRUM_HEIGHT_PX) >= LABEL_PIXEL_MIN


def test_axes_follow_the_tuned_frequency_and_the_db_range(mock_url, open_page):
    page, errors = open_running(open_page, mock_url)
    page.evaluate("window.zsdr.configure({ freq_mhz: 2450 })")
    page.wait_for_function("window.zsdr.qt_x_ticks.startsWith('2449.')", timeout=10000)
    page.evaluate("window.zsdr.set_db(-100, -20)")
    page.wait_for_function("window.zsdr.qt_y_ticks === '-100,-90,-80,-70,-60,-50,-40,-30,-20'", timeout=5000)
    assert errors == []


def lane_mean(png, group, top_px=SPECTRUM_TOP_PX):
    return mean_color(png, top_px + BAND_LANES[group] * LANE_HEIGHT_PX + 2, LANE_ROWS_PX)


def spectrum_top_px(page):
    """Where the spectrum starts, from the layout hook."""
    return item_box(page, "spectrum")["y"]


def test_band_toggles_change_the_overlay_pixels(mock_url, open_page):
    page, errors = open_running(open_page, mock_url, f"#freq={BAND_VISIBLE_FREQ_MHZ}")
    page.wait_for_function(f"window.zsdr.stats && window.zsdr.stats.freq_hz === {BAND_VISIBLE_FREQ_MHZ}e6",
                           timeout=10000)
    freeze(page)
    shown = screenshot(page)
    for group, lane in BAND_LANES.items():
        page.evaluate(f"window.zsdr.set_band('{group}', false)")
        page.wait_for_function(f"window.zsdr.qt_band_{group} === false", timeout=5000)
        hidden = screenshot(page)
        assert color_distance(lane_mean(shown, group), lane_mean(hidden, group)) > BAND_CHANGE_MIN, (group, lane)
        for other in BAND_LANES.keys() - {group}:   # the other lanes are untouched by this toggle
            assert color_distance(lane_mean(shown, other), lane_mean(hidden, other)) < BAND_CHANGE_MIN, (group, other)
        page.evaluate(f"window.zsdr.set_band('{group}', true)")
        page.wait_for_function(f"window.zsdr.qt_band_{group} === true", timeout=5000)
    assert errors == []


def hover(page, x_px, y_px):
    box = page.locator("canvas").first.bounding_box()
    page.mouse.move(box["x"] + x_px, box["y"] + y_px)
    page.wait_for_timeout(200)


def readout_numbers(page):
    text = page.evaluate("window.zsdr.qt_readout")
    return text, [float(value) for value in re.findall(r"-?\d+\.\d+", text)]


def test_spectrum_readout_names_the_frequency_db_and_trace_under_the_cursor(mock_url, open_page):
    page, errors = open_running(open_page, mock_url)
    freeze(page)
    hover(page, PLOT_LEFT_PX + tone_x(TONE_BIN), SPECTRUM_TOP_PX + SPECTRUM_HEIGHT_PX // 2)
    text, (mhz, cursor_db, trace_db) = readout_numbers(page)
    assert "MHz" in text and "trace" in text, text
    assert abs(mhz - (2437 + 0.125)) < ACCEPTED_AXIS_ERROR_MHZ, text
    assert abs(cursor_db - (-60)) < 1, text   # half way between -10 and -110
    assert trace_db > -40, text               # the tone's bin of the newest max row
    hover(page, PLOT_LEFT_PX + tone_x(TONE_BIN) - 150, SPECTRUM_TOP_PX + 20)
    assert readout_numbers(page)[1][2] < trace_db - 20   # away from the tone the trace is the noise floor
    hover(page, 2, 2)   # over the controls: the readout goes
    assert page.evaluate("window.zsdr.qt_readout") == ""
    assert errors == []


def test_waterfall_readout_names_the_age_of_the_row(mock_url, open_page):
    page, errors = open_running(open_page, mock_url)
    freeze(page)
    hover(page, PLOT_LEFT_PX + tone_x(TONE_BIN), WATERFALL_TOP_PX + 30)
    text, (mhz, age_s, now_db) = readout_numbers(page)
    assert abs(mhz - 2437.125) < ACCEPTED_AXIS_ERROR_MHZ, text
    assert abs(age_s - (-30 / 60)) < 0.05, text   # one row per pixel, 60 rows/s
    assert now_db > -40, text
    assert errors == []


def test_readout_is_drawn_on_the_canvas(mock_url, open_page):
    page, _ = open_running(open_page, mock_url)
    freeze(page)
    before = screenshot(page)
    hover(page, PLOT_LEFT_PX + 300, SPECTRUM_TOP_PX + 150)
    after = screenshot(page)
    assert bright_pixels(after, PLOT_LEFT_PX + 300, SPECTRUM_TOP_PX + 150, 190, 30, 200) \
        > bright_pixels(before, PLOT_LEFT_PX + 300, SPECTRUM_TOP_PX + 150, 190, 30, 200)


def test_load_main_has_all_its_fields_with_sane_numbers(mock_url, open_page):
    page, errors = open_running(open_page, mock_url)
    page.wait_for_timeout(2500)   # a few reporting periods after the start-up work
    load = page.evaluate("JSON.parse(JSON.stringify(window.zsdr.load.main))")
    assert set(load) >= {"late_mean_ms", "late_max_ms", "ticks", "frame_mean_ms", "frame_max_ms", "draw_mean_ms",
                         "draw_max_ms"}, load
    assert 0 <= load["late_mean_ms"] <= load["late_max_ms"], load
    assert load["late_mean_ms"] < 50, load   # a 10 ms timer, a light load
    assert 0 < load["frame_mean_ms"] < FRAME_MEAN_MAX_MS and load["frame_max_ms"] >= load["frame_mean_ms"], load
    assert 0 <= load["draw_mean_ms"] <= load["draw_max_ms"], load
    assert page.evaluate("window.zsdr.load.net !== null && window.zsdr.load.dsp !== null")   # the workers' figures stay
    assert errors == []


def test_status_bar_shows_all_its_fields(mock_url, open_page):
    page, _ = open_running(open_page, mock_url)
    page.wait_for_function("window.zsdr.qt_status_fields.includes('frame')", timeout=10000)
    fields = page.evaluate("window.zsdr.qt_status_fields").split("|")
    assert fields[0] == "link open" and re.fullmatch(r"rx \d\.\d{3} MS/s", fields[1]), fields
    assert re.fullmatch(r"net \d+ % late [\d.]+/\d+ ms", fields[4]) and re.fullmatch(r"DSP \d+ % late [\d.]+/\d+ ms",
                                                                                       fields[5]), fields
    assert re.fullmatch(r"main late [\d.]+/\d+ ms, frame \d+/\d+ ms, draw [\d.]+/[\d.]+ ms", fields[6]), fields
    assert fields[-1].startswith("radio 2437.000 MHz, 1.250 MS/s"), fields
    png = page.locator("canvas").first.screenshot()
    status = item_box(page, "status")
    assert bright_pixels(png, 0, status["y"], VIEWPORT["width"], status["height"], 200) > LABEL_PIXEL_MIN


def test_the_hooks_name_the_board_and_list_rates_and_gains(mock_url, open_page):
    page, _ = open_running(open_page, mock_url)
    page.wait_for_function("window.zsdr.qt_rates.length > 0", timeout=LOAD_TIMEOUT_MS)
    info = page.evaluate("window.zsdr.info")
    assert page.evaluate("window.zsdr.qt_rates") == info["rates"]
    assert page.evaluate("window.zsdr.qt_gains") == [str(gain) for gain in info["gains"]]
    assert "zsdr-web-mock" in page.evaluate("window.zsdr.qt_board_name")


def test_reconnect_is_visible_once_replaced_and_the_hook_presses_it(mock_url, open_page):
    first, _ = open_running(open_page, mock_url)
    first.wait_for_function("window.zsdr.qt_rates.length > 0", timeout=LOAD_TIMEOUT_MS)   # published by C++
    assert not first.evaluate("window.zsdr.qt_reconnect_visible")
    second, _ = open_running(open_page, mock_url)   # the newest client evicts the first
    first.wait_for_function("window.zsdr.qt_reconnect_visible", timeout=LOAD_TIMEOUT_MS)
    first.evaluate("window.zsdr.reconnect()")
    first.wait_for_function("!window.zsdr.qt_reconnect_visible", timeout=LOAD_TIMEOUT_MS)
    second.wait_for_function("window.zsdr.qt_reconnect_visible", timeout=LOAD_TIMEOUT_MS)   # evicted in turn


def test_gpu_check_fills_the_hook_and_the_banner_sits_above_the_canvas(mock_url, open_page):
    page, _ = open_running(open_page, mock_url)
    page.wait_for_function("window.zsdr.gpu !== null", timeout=10000)
    gpu = page.evaluate("window.zsdr.gpu")
    assert gpu["webgl_software"] and "SwiftShader" in gpu["webgl_renderer"], gpu   # the browser of these tests
    assert page.locator("#gpu-hint").is_visible()
    banner = page.locator("#gpu-hint").bounding_box()
    canvas = page.locator("canvas").first.bounding_box()
    assert banner["y"] + banner["height"] <= canvas["y"] + 1, (banner, canvas)


def test_reduction_changes_the_waterfall(mock_url, open_page):
    """WaterfallItem.useMean is bound to the control: the same history shows mean rows instead of max rows."""
    page, errors = open_running(open_page, mock_url)
    freeze(page)
    max_rows = mean_color(screenshot(page), WATERFALL_TOP_PX, WATERFALL_ROWS_PX)
    page.evaluate("window.zsdr.set_reduction('mean')")
    page.wait_for_function("window.zsdr.qt_reduction === 'mean'", timeout=5000)
    mean_rows = mean_color(screenshot(page), WATERFALL_TOP_PX, WATERFALL_ROWS_PX)
    assert color_distance(max_rows, mean_rows) > REDUCTION_CHANGE_MIN, (max_rows, mean_rows)
    page.evaluate("window.zsdr.set_reduction('max')")
    page.wait_for_function("window.zsdr.qt_reduction === 'max'", timeout=5000)
    assert color_distance(max_rows, mean_color(screenshot(page), WATERFALL_TOP_PX, WATERFALL_ROWS_PX)) \
        < REDUCTION_CHANGE_MIN
    assert errors == []


def test_a_board_with_another_protocol_major_says_to_update_the_firmware(mock_url, browser):
    page = browser.new_page(viewport=VIEWPORT)
    try:
        def answer_with_protocol_2(route):
            info = route.fetch().json()
            route.fulfill(json={**info, "proto": "2.0", "fw": "fw-9.9"})

        page.route("**/info", answer_with_protocol_2)
        page.goto(mock_url)
        page.wait_for_function("window.zsdr && window.zsdr.qt_status.includes('protocol 2.0')", timeout=LOAD_TIMEOUT_MS)
        status = page.evaluate("window.zsdr.qt_status")
        assert "this page needs 1.x: update the firmware (fw-9.9)" in status, status
    finally:
        page.close()


def test_a_qt_app_that_does_not_load_shows_the_error_and_queues_nothing(mock_url, browser):
    page = browser.new_page(viewport=VIEWPORT)
    try:
        page.route("**/zsdr_qt.wasm", lambda route: route.fulfill(status=404, body="gone"))
        page.goto(mock_url)
        page.wait_for_function("document.body.innerText.includes('Cannot start:')", timeout=LOAD_TIMEOUT_MS)
        page.wait_for_function("window.zsdr.ready && window.zsdr.info !== null", timeout=LOAD_TIMEOUT_MS)
        assert page.evaluate("[window.zsdr.qt_failed, window.zsdr.qt_pending]") == [True, 0]   # show_load_failure
        page.evaluate("window.zsdr.configure({ running: true, freq_mhz: 2440 }); window.zsdr.set_band('ble', false)")
        page.wait_for_timeout(1000)   # nothing starts the stream without C++ (the controls do), so no rows come
        assert page.evaluate("[window.zsdr.qt_rows, window.zsdr.qt_rows_dropped, window.zsdr.rows]") == [0, 0, 0]
        assert page.evaluate("window.zsdr.qt_pending") == 0   # call_qt queues nothing for a Qt app that is gone
        assert page.evaluate("window.zsdr.gpu !== null")   # the GPU check does not need Qt
        assert_the_loading_screen_shows_the_failure(page, "zsdr_qt.wasm answered 404")
    finally:
        page.close()


def assert_the_loading_screen_shows_the_failure(page, reason):
    """The screen stays with the step Failed and no bar; the reason is in the status message (and the log, when the
    loader ran far enough to write it)."""
    assert reason
    assert page.locator("#loading").is_visible()
    assert page.locator("#loading-step").text_content() == "Failed"
    assert page.locator("#loading-bar").is_hidden()
    assert reason in page.locator("#status-message").text_content()
    if page.evaluate("window.zsdr !== undefined"):
        assert page.evaluate("window.zsdr.loading.visible") and page.evaluate("window.zsdr.loading.step") == "Failed"
        assert reason in page.locator("#loading-log").text_content()


def assert_nothing_follows_the_failure(page):
    """The download goes on in the browser until the abort reaches it: no step and no download line may follow."""
    log = page.locator("#loading-log").text_content()
    assert "download finished" not in log and "compiled" not in log and "app started" not in log, log
    assert page.locator("#loading-step").text_content() == "Failed"


def test_a_download_that_breaks_off_leaves_the_loading_screen_with_the_error(mock_url, dist, browser):
    page = browser.new_page(viewport=VIEWPORT)
    try:
        wasm = (dist / "zsdr_qt.wasm").read_bytes()
        broken = wasm[:BROKEN_DOWNLOAD_BYTES]
        page.route("**/zsdr_qt.wasm", lambda route: route.fulfill(body=broken, headers={"Content-Type": "application/wasm"}))
        page.goto(mock_url)
        page.wait_for_function("window.zsdr && window.zsdr.qt_failed", timeout=LOAD_TIMEOUT_MS)
        assert_the_loading_screen_shows_the_failure(page, "Cannot start: WebAssembly.compileStreaming()")
        assert page.locator("#loading-log .error", has_text="Cannot start:").count() == 1   # reported once
        assert f"download incomplete: 0.1 of {len(wasm) / 1e6:.1f} MB" in page.locator("#loading-log").text_content()
    finally:
        page.close()


@pytest.mark.parametrize("missing", ["zsdr_qt.js", "qtloader.js", "qt_size.js", "loading_screen.js", "loader.js"])
def test_a_script_that_does_not_load_ends_in_the_failed_screen_for_good(mock_url, browser, missing):
    """The wasm still downloads normally: it must not bring a step back after the failure. qt_size.js and
    loading_screen.js are imported by loader.js, so this also needs the error event of a module with a missing
    import."""
    page = browser.new_page(viewport=VIEWPORT)
    try:
        page.route(f"**/{missing}", lambda route: route.fulfill(status=404, body="gone"))
        page.goto(mock_url)
        page.wait_for_function("document.getElementById('status-message').textContent !== ''",
                               timeout=LOAD_TIMEOUT_MS)
        expected = {"qt_size.js": "loader.js", "loading_screen.js": "loader.js"}.get(missing, missing)
        assert_the_loading_screen_shows_the_failure(page, f"Cannot start: {expected}")
        page.wait_for_timeout(SCRIPT_FAILURE_WAIT_MS)   # the download of the wasm is long done by then
        assert_nothing_follows_the_failure(page)
        assert page.locator("#loading-step").text_content() == "Failed"
        assert "did not load" in page.locator("#status-message").text_content()
    finally:
        page.close()


def test_a_download_that_is_still_running_when_qt_fails_brings_no_step_back(mock_url, open_page):
    """Qt's entry function throws while the wasm is held back: the failure is final when the wasm then arrives."""
    page, _ = open_page("about:blank", init_script=PARTS_INIT)
    page.route("**/zsdr_qt.js", lambda route: route.fulfill(
        content_type="text/javascript", body="window.zsdr_qt_entry = () => { throw new Error('entry boom'); };"))
    page.goto(mock_url)
    page.wait_for_function("window.zsdr && window.zsdr.qt_failed", timeout=LOAD_TIMEOUT_MS)
    assert_the_loading_screen_shows_the_failure(page, "entry boom")
    for _ in range(DOWNLOAD_PARTS):
        page.evaluate("window.test_release_part()")
    page.wait_for_timeout(SCRIPT_FAILURE_WAIT_MS)
    assert_nothing_follows_the_failure(page)
    assert page.evaluate("window.zsdr.loading.percent") in (None, 0)   # no step or percentage came back


STREAM_ERROR_INIT = """
(() => {
  const real_fetch = window.fetch;
  window.fetch = async (url, ...rest) => {
    const response = await real_fetch(url, ...rest);
    if (!String(url).endsWith("zsdr_qt.wasm")) return response;
    const bytes = new Uint8Array(await response.arrayBuffer());
    let sent = false;
    return new Response(new ReadableStream({ pull(controller) {
      if (sent) return controller.error(new TypeError("network error"));
      sent = true;
      controller.enqueue(bytes.slice(0, bytes.length / 2));
    } }), { status: 200, headers: response.headers });
  };
})();
"""


def test_a_body_stream_that_errors_midway_is_reported_once(mock_url, open_page):
    page, errors = open_page("about:blank", init_script=STREAM_ERROR_INIT)
    page.goto(mock_url)
    page.wait_for_function("window.zsdr && window.zsdr.qt_failed", timeout=LOAD_TIMEOUT_MS)
    assert_the_loading_screen_shows_the_failure(page, "Cannot start:")
    assert page.locator("#loading-log .error", has_text="Cannot start:").count() == 1
    assert [error for error in errors if "Uncaught" in error] == []   # no unhandled rejection


def test_no_webgl2_leaves_the_loading_screen_with_the_error_and_the_advice(mock_url, open_page):
    no_webgl2 = ("const get = HTMLCanvasElement.prototype.getContext; HTMLCanvasElement.prototype.getContext = "
                 "function (kind, ...rest) { return kind === 'webgl2' ? null : get.call(this, kind, ...rest); };")
    page, _ = open_page(mock_url, init_script=no_webgl2)
    page.wait_for_function("window.zsdr && window.zsdr.qt_failed", timeout=LOAD_TIMEOUT_MS)
    assert_the_loading_screen_shows_the_failure(page, "WebGL2 is not available in this browser")
    page.wait_for_timeout(SCRIPT_FAILURE_WAIT_MS)
    assert_nothing_follows_the_failure(page)


PARTS_INIT = """
(() => {
  const real_fetch = window.fetch;
  window.test_released_parts = 0;
  window.test_release_part = () => { window.test_released_parts++; };
  window.fetch = async (url, ...rest) => {
    const response = await real_fetch(url, ...rest);
    if (!String(url).endsWith("zsdr_qt.wasm")) return response;
    const bytes = new Uint8Array(await response.arrayBuffer());
    const part_bytes = Math.ceil(bytes.length / DOWNLOAD_PARTS);
    let part = 0;
    const body = new ReadableStream({ async pull(controller) {
      while (window.test_released_parts <= part) await new Promise((resolve) => setTimeout(resolve, 20));
      controller.enqueue(bytes.slice(part * part_bytes, (part + 1) * part_bytes));
      if (++part === DOWNLOAD_PARTS) controller.close();
    } });
    return new Response(body, { status: 200, headers: response.headers });
  };
})();
""".replace("DOWNLOAD_PARTS", str(DOWNLOAD_PARTS))

PERCENT_HISTORY_INIT = """
window.test_percents = [];
setInterval(() => {
  const percent = window.zsdr && window.zsdr.loading.percent;
  if (percent !== null && percent !== undefined) window.test_percents.push(percent);
}, 5);
"""


def test_the_progress_bar_follows_the_download_and_the_screen_goes_away_after_it(mock_url, open_page):
    page, errors = open_page(mock_url, init_script=PARTS_INIT + PERCENT_HISTORY_INIT)
    page.wait_for_function("window.zsdr && window.zsdr.loading.percent === 0", timeout=LOAD_TIMEOUT_MS)
    assert page.locator("#loading").is_visible()
    for part in range(1, DOWNLOAD_PARTS):
        page.evaluate("window.test_release_part()")
        expected = 100 * part // DOWNLOAD_PARTS
        page.wait_for_function(f"window.zsdr.loading.percent >= {expected}", timeout=LOAD_TIMEOUT_MS)
        assert expected <= page.evaluate("window.zsdr.loading.percent") <= expected + 1
        assert page.evaluate("document.getElementById('loading-progress').value") == page.evaluate(
            "window.zsdr.loading.percent")
        assert page.locator("#loading").is_visible()
    page.evaluate("window.test_release_part()")
    page.wait_for_function("window.zsdr.loading.visible === false", timeout=LOAD_TIMEOUT_MS)
    assert page.locator("#loading").is_hidden()
    percents = page.evaluate("window.test_percents")
    assert percents == sorted(percents) and max(percents) <= 100
    assert errors == []


@contextlib.contextmanager
def gzip_server(wasm_path):
    """A server that sends the wasm as the board does: gzip with the packed Content-Length. (Playwright's
    route.fulfill passes Content-Encoding on without decoding, so a real server is needed.) Yields its URL."""
    packed = gzip.compress(wasm_path.read_bytes(), 1)

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            self.send_response(200)
            for name, value in (("Content-Type", "application/wasm"), ("Content-Encoding", "gzip"),
                                ("Content-Length", str(len(packed))), ("Access-Control-Allow-Origin", "*")):
                self.send_header(name, value)
            self.end_headers()
            self.wfile.write(packed)

        def log_message(self, *args):
            pass

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        yield f"http://127.0.0.1:{server.server_port}/zsdr_qt.wasm"
    finally:
        server.shutdown()
        server.server_close()


def test_a_gzip_download_shows_a_bar_that_never_goes_down_or_past_the_end(mock_url, dist, open_page):
    """The board sends .gz: the page counts the unpacked bytes, Content-Length is the packed size."""
    with gzip_server(dist / "zsdr_qt.wasm") as wasm_url:
        page, errors = open_page("about:blank", init_script=PERCENT_HISTORY_INIT)
        page.route("**/zsdr_qt.wasm", lambda route: route.fulfill(status=302, headers={"Location": wasm_url}))
        page.goto(mock_url)
        page.wait_for_function("window.zsdr && window.zsdr.loading.visible === false", timeout=LOAD_TIMEOUT_MS)
    percents = page.evaluate("window.test_percents")
    assert percents == sorted(percents) and 0 < max(percents) <= 100, percents
    unpacked_bytes = (dist / "zsdr_qt.wasm").stat().st_size
    assert f"QT_WASM_BYTES = {unpacked_bytes};" in (dist / "qt_size.js").read_text()   # the unpacked size, not the .gz
    assert f"download finished, {unpacked_bytes / 1e6:.1f} MB" in page.locator("#loading-log").text_content()
    assert errors == []


def test_the_log_tells_the_steps_and_the_retries_of_the_start(mock_url, open_page):
    page, _ = open_page("about:blank")
    answers = []

    def fail_the_first_info(route):
        answers.append(1)
        route.abort() if len(answers) == 1 else route.continue_()

    page.route("**/info", fail_the_first_info)
    page.goto(mock_url)
    page.wait_for_function("window.zsdr && window.zsdr.ready && window.zsdr.loading.visible === false",
                           timeout=LOAD_TIMEOUT_MS)
    log = page.locator("#loading-log").text_content()
    for line in ("graphics: ", "download started", "download finished", "compiled", "app started",
                 "board zsdr-web-mock, firmware mock-1, protocol 1.0", "DSP worker ready", "retrying in 1 s"):
        assert line in log, (line, log)
    assert page.locator("#loading-log .error").count() >= 1   # the retry is red


def test_the_loading_screen_does_not_take_clicks_from_the_canvas_after_the_start(run):
    page = run[0]
    assert page.locator("#loading").is_hidden()
    box = page.locator("canvas").first.bounding_box()
    center = [box["x"] + box["width"] / 2, box["y"] + box["height"] / 2]
    assert page.evaluate("([x, y]) => document.elementFromPoint(x, y).closest('#loading')", center) is None


def test_the_load_figures_of_the_frame_stay_at_the_display_interval_while_paused(mock_url, open_page):
    """The page draws every requestAnimationFrame, so load.main.frame_* is the display interval also when paused."""
    page, errors = open_page(mock_url, init_script=HOST_PROBE_INIT)
    page.wait_for_function(f"window.zsdr && window.zsdr.qt_rows >= {ROWS_WANTED}", timeout=LOAD_TIMEOUT_MS)
    page.evaluate("window.zsdr.set_paused(true)")
    page.wait_for_function("window.zsdr.qt_paused === true", timeout=5000)
    page.wait_for_timeout(PAUSED_SETTLE_MS)   # the reports are one second apart: the last one is all paused time
    load = page.evaluate("JSON.parse(JSON.stringify(window.zsdr.load.main))")
    if not (PAUSED_FRAME_MEAN_MS[0] < load["frame_mean_ms"] < PAUSED_FRAME_MEAN_MS[1]
            and load["frame_max_ms"] < PAUSED_FRAME_MAX_MS):
        skip_unless_host_idle(page, PAUSED_SETTLE_MS, f"load.main {load}")
    assert errors == []


def test_the_status_message_is_empty_once_connected_and_red_only_for_errors(mock_url, open_page):
    page, errors = open_running(open_page, mock_url)
    assert page.evaluate("window.zsdr.qt_status") == ""   # the page clears the message on open: no "connected" note
    page.evaluate("window.zsdr.configure({ fft_size: 3000 })")
    page.wait_for_function("window.zsdr.qt_status.startsWith('refused: FFT size 3000')", timeout=5000)
    page.wait_for_timeout(500)
    status = item_box(page, "status")
    assert red_pixels(screenshot(page), 0, status["y"], VIEWPORT["width"], status["height"]) > LABEL_PIXEL_MIN
    assert errors == []


def red_pixels(png, left_px, top_px, width_px, height_px):
    """Pixels of the area that are the red of an error text (#ff6666), not the grey of the fields."""
    _, _, bpp, rows = decode_png(png)
    return sum(1 for row in rows[top_px:top_px + height_px] for column in range(left_px, left_px + width_px)
               if row[column * bpp] > 200 and row[column * bpp + 1] < 140)


def test_overlay_follows_the_hash_that_switches_groups_off(mock_url, open_page):
    """The bands of the hash reach the overlay (applyInfo, bandsChanged, syncBands, BandOverlay), not only the hook."""
    shown_page, _ = open_running(open_page, mock_url, f"#freq={BAND_VISIBLE_FREQ_MHZ}")
    page, errors = open_running(open_page, mock_url, f"#freq={BAND_VISIBLE_FREQ_MHZ}&wifi=0&ble=0&zigbee=1")
    for opened in (shown_page, page):
        opened.wait_for_function(f"window.zsdr.stats && window.zsdr.stats.freq_hz === {BAND_VISIBLE_FREQ_MHZ}e6",
                                 timeout=10000)
        freeze(opened)
    shown, hashed = screenshot(shown_page), screenshot(page)
    shown_top, hashed_top = spectrum_top_px(shown_page), spectrum_top_px(page)
    for group in ("wifi", "ble"):
        distance = color_distance(lane_mean(shown, group, shown_top), lane_mean(hashed, group, hashed_top))
        assert distance > BAND_CHANGE_MIN, group
    assert color_distance(lane_mean(shown, "zigbee", shown_top),
                          lane_mean(hashed, "zigbee", hashed_top)) < BAND_CHANGE_MIN
    assert errors == []


def test_a_band_mark_has_its_title_as_a_tooltip(mock_url, open_page):
    """Every band mark has a title; the cursor over a mark names it (window.zsdr.qt_band_tip)."""
    page, errors = open_running(open_page, mock_url, f"#freq={BAND_VISIBLE_FREQ_MHZ}")
    page.wait_for_function(f"window.zsdr.stats && window.zsdr.stats.freq_hz === {BAND_VISIBLE_FREQ_MHZ}e6",
                           timeout=10000)
    centre_x = PLOT_LEFT_PX + PLOT_WIDTH_PX // 2   # several WiFi channels overlap here, the top one answers
    hover(page, centre_x, SPECTRUM_TOP_PX + 6)
    assert re.fullmatch(r"WiFi channel \d+, 24\d\d MHz", page.evaluate("window.zsdr.qt_band_tip"))
    hover(page, centre_x, SPECTRUM_TOP_PX + SPECTRUM_HEIGHT_PX - 20)
    assert page.evaluate("window.zsdr.qt_band_tip") == ""
    assert errors == []


INIT_MESSAGES = """(() => {
  const post = Worker.prototype.postMessage;
  window.init_messages = [];
  Worker.prototype.postMessage = function (message, ...rest) {
    if (message && message.cmd === "init") window.init_messages.push({ rate_hz: message.rate_hz });
    return post.call(this, message, ...rest);
  };
})()"""


@pytest.mark.parametrize("rate", [2500000, 80000000])
def test_the_dsp_worker_starts_with_the_rate_of_the_hash(mock_url, browser, rate):
    page = browser.new_page(viewport=VIEWPORT)
    try:
        page.add_init_script(INIT_MESSAGES)
        page.goto(mock_url + f"#rate={rate}")
        page.wait_for_function("window.zsdr && window.zsdr.ready", timeout=LOAD_TIMEOUT_MS)
        rates = page.evaluate("window.init_messages.map((message) => message.rate_hz).filter((rate) => rate)")
        assert rates == [rate]   # the worker starts with the rate of the hash
        assert page.evaluate("window.zsdr.qt_rates").count(80000000) == 1   # 80 MS/s is in the rate list
    finally:
        page.close()


# The hash is written with a history.replaceState that browsers rate limit (Firefox 200 per 10 s, Safari 100 per 10 s)
# and then make throw a SecurityError.
REPLACE_STATE_LIMITED = """(() => {
  const original = history.replaceState.bind(history);
  window.replace_calls = 0;
  history.replaceState = (...args) => {
    if (++window.replace_calls > %d) throw new DOMException("rate limited", "SecurityError");
    return original(...args);
  };
})()"""
REPLACE_CALLS_AT_START_MAX = 2
REPLACE_CALLS_PER_EVENT_MAX = 2


def test_the_hash_is_written_once_per_event_and_a_refused_write_does_not_kill_the_page(mock_url, browser):
    page = browser.new_page(viewport=VIEWPORT)
    errors = []
    record_console_errors(page, errors)
    try:
        page.add_init_script(REPLACE_STATE_LIMITED % REPLACE_CALLS_AT_START_MAX)
        page.goto(mock_url)
        wait_for_stream(page)
        page.wait_for_timeout(500)
        assert page.evaluate("window.replace_calls") <= REPLACE_CALLS_AT_START_MAX   # /info sets eight controls
        page.evaluate("location.hash = '#fft=512&window=3&rps=30&colormap=gray&ble=0&freq=2450&reduction=mean'")
        page.wait_for_function("window.zsdr.qt_bins === 512", timeout=10000)   # the event is applied, written or not
        page.wait_for_timeout(500)
        assert page.evaluate("window.replace_calls") <= REPLACE_CALLS_AT_START_MAX + REPLACE_CALLS_PER_EVENT_MAX
        rows = page.evaluate("window.zsdr.qt_rows")
        page.wait_for_function(f"window.zsdr.qt_rows > {rows}", timeout=10000)   # the page is alive after the refusal
        assert errors == []
    finally:
        page.close()


PERF_ROWS_PER_S = 60   # the default of the page, which a machine of the tests draws and receives in full
PERF_DRAW_CAP = 20   # rows/s: window.zsdr.perf_draw_cap says the machine draws no more, whatever its speed
PERF_WARNING_TIMEOUT_MS = 30000
PERF_QUIET_MS = 8000   # more than the 3 s window and the dropped first period
PERF_WARNING_TEXT = re.compile(
    rf"^{PERF_ROWS_PER_S} rows/s set, \d+ of {PERF_ROWS_PER_S} rows/s drawn: lower FFT size or Rows/s$")
PERF_BOARD_ANSWER_MS = 700   # a real board answers a reconnect or a change after 0.5 s and more
# Remembers every warning the page shows from the first moment on.
PERF_SEEN_INIT = """
window.perf_seen = [];
window.perf_onsets = [];    // {text, wall}: a warning that came while there was none, wall = Date.now()
let before = "";
setInterval(() => {
  const text = (window.zsdr && window.zsdr.qt_perf_warning) || "";
  if (text && !before) window.perf_onsets.push({ text, wall: Date.now() });
  before = text;
  window.perf_seen.push(text);
}, 50);
""" + HOST_PROBE_INIT
PERF_BACKING_WINDOW_MS = 4000   # the 3 s judging window of PerfWarning and a period
FRAMES_WARNING = "frames/s drawn"


def skip_if_the_warnings_are_the_loaded_host(page):
    """For a test that expects no performance warning. A warning of the frames term is true when the host was too
    loaded to draw the frames the display allows (the host-load probe, which does not depend on the page, shows it):
    that run says nothing about the settings, so it skips. Every other warning fails: one about rows received or
    drawn, and one of the frames term while the host was idle."""
    onsets = page.evaluate("window.perf_onsets")
    if not onsets:
        return
    for onset in onsets:
        text, wall = onset["text"], onset["wall"]
        assert FRAMES_WARNING in text, f"a warning about rows, not frames: {text}"
        slowdown = host_slowdown_between(page, wall - PERF_BACKING_WINDOW_MS, wall)
        assert is_loaded(slowdown), f"warned on an idle host ({describe(slowdown)}): {text}"
    pytest.skip(f"the host was loaded, the frames warning is true: {onsets[0]['text']}")


def perf_seen(page):
    """The warnings the page showed, in order, without the empty samples."""
    return [text for text in page.evaluate("window.perf_seen") if text]


def capped_warning(page):
    """Cap the rows drawn and wait for the warning that follows."""
    page.evaluate(f"window.zsdr.perf_draw_cap = {PERF_DRAW_CAP}")
    page.wait_for_function("window.zsdr.qt_perf_warning !== ''", timeout=PERF_WARNING_TIMEOUT_MS)
    return page.evaluate("window.zsdr.qt_perf_warning")


def test_rows_the_machine_cannot_draw_warn_with_the_limit_and_lowering_the_rate_clears_it(mock_url, open_page, alone):
    page, errors = open_running(open_page, mock_url)
    assert PERF_WARNING_TEXT.match(capped_warning(page))
    assert page.evaluate("window.zsdr.qt_status_fields").startswith("link"), "the fields stay"
    page.evaluate("window.zsdr.configure({ fft_size: 256, rows_per_s: 15 })")   # 15 rows/s are below the cap
    page.wait_for_function("window.zsdr.qt_perf_warning === ''", timeout=PERF_WARNING_TIMEOUT_MS)
    page.wait_for_timeout(PERF_QUIET_MS)   # judged afresh after a full window: the lowered settings are reached
    assert page.evaluate("window.zsdr.qt_perf_warning") == ""
    assert errors == []


# A display of 30 Hz: every callback of requestAnimationFrame comes on every other refresh.
SLOW_DISPLAY_INIT = """
{
  const raf = window.requestAnimationFrame.bind(window);
  window.requestAnimationFrame = (callback) => setTimeout(() => raf(callback), 25);
}
"""
SLOW_DISPLAY_HZ = (20, 40)


def test_the_measured_display_rate_is_the_frame_limit(mock_url, open_page, alone):
    page, errors = open_page(mock_url, init_script=PERF_SEEN_INIT + SLOW_DISPLAY_INIT)
    page.wait_for_function(f"window.zsdr && window.zsdr.qt_rows >= {ROWS_WANTED}", timeout=LOAD_TIMEOUT_MS)
    page.wait_for_function("window.zsdr.qt_display_hz > 0", timeout=PERF_WARNING_TIMEOUT_MS)
    low, high = SLOW_DISPLAY_HZ
    assert low <= page.evaluate("window.zsdr.qt_display_hz") <= high
    page.wait_for_timeout(PERF_QUIET_MS * 2)
    # Qt's frames go through the patched requestAnimationFrame: they come at its 30 Hz too.
    frame_ms = page.evaluate("window.zsdr.load.main.frame_mean_ms")
    assert 1000 / SLOW_DISPLAY_HZ[1] <= frame_ms <= 1000 / SLOW_DISPLAY_HZ[0]
    # 60 rows/s on a display of 30 Hz draw 30 frames/s: all that there is. A limit of a fixed 60 would warn.
    assert perf_seen(page) == []
    assert errors == []


def test_run_is_open_after_an_alone_test(run):
    page, _, _ = run
    assert page.evaluate("window.zsdr.qt_rows") > 0


def test_no_warning_while_paused_or_stopped(mock_url, open_page, alone):
    page, errors = open_running(open_page, mock_url)
    capped_warning(page)
    page.evaluate("window.zsdr.set_paused(true)")
    page.wait_for_function("window.zsdr.qt_perf_warning === ''", timeout=PERF_WARNING_TIMEOUT_MS)
    page.wait_for_timeout(PERF_QUIET_MS)
    assert page.evaluate("window.zsdr.qt_perf_warning") == ""
    page.evaluate("window.zsdr.set_paused(false)")
    capped_warning(page)
    page.evaluate("window.zsdr.configure({ running: false })")
    page.wait_for_function("window.zsdr.qt_perf_warning === ''", timeout=PERF_WARNING_TIMEOUT_MS)
    page.wait_for_timeout(PERF_QUIET_MS)
    assert page.evaluate("window.zsdr.qt_perf_warning") == ""
    assert errors == []


def test_no_warning_in_a_hidden_tab(mock_url, open_page, alone):
    page, errors = open_running(open_page, mock_url)
    capped_warning(page)
    set_hidden = "hidden => { Object.defineProperty(document, 'hidden', {get: () => hidden, configurable: true});" \
                 " document.dispatchEvent(new Event('visibilitychange')); }"
    page.evaluate(f"({set_hidden})(true)")
    page.wait_for_function("window.zsdr.qt_perf_warning === ''", timeout=PERF_WARNING_TIMEOUT_MS)
    page.wait_for_timeout(PERF_QUIET_MS)
    assert page.evaluate("window.zsdr.qt_perf_warning") == ""
    assert errors == []


def test_the_default_settings_never_warn_through_start_reconnect_pause_and_a_change(mock_url, open_page, alone):
    page, errors = open_page(mock_url, init_script=PERF_SEEN_INIT)
    page.wait_for_function(f"window.zsdr && window.zsdr.qt_rows >= {ROWS_WANTED}", timeout=LOAD_TIMEOUT_MS)
    page.wait_for_timeout(PERF_QUIET_MS)
    page.evaluate("window.zsdr_command('rx', {cmd: 'close'})")
    page.wait_for_timeout(PERF_QUIET_MS / 2)
    page.evaluate("window.zsdr_command('rx', {cmd: 'connect'})")
    page.wait_for_timeout(PERF_QUIET_MS)
    page.evaluate("window.zsdr.set_paused(true)")
    page.wait_for_timeout(PERF_QUIET_MS / 2)
    page.evaluate("window.zsdr.set_paused(false)")
    page.wait_for_timeout(PERF_QUIET_MS)
    page.evaluate("window.zsdr.configure({ fft_size: 2048, rows_per_s: 30 })")
    page.wait_for_timeout(PERF_QUIET_MS)
    assert errors == []
    skip_if_the_warnings_are_the_loaded_host(page)


ZOOM_STEP = 1.25
VIEW_TOLERANCE = 1e-6
ANCHOR_TOLERANCE = 1.5 / PLOT_WIDTH_PX   # the cursor sits on a whole pixel
CLICK_PX = 2   # below the drag threshold of the handler
PAN_MOVED_MIN = 1e-3
PAN_SETTLE_MS = 500
DRAG_PX = 120
DRAG_TOLERANCE_PX = 8   # the drag threshold of the handler is not part of the pan
MIN_SPAN = 1 / 256
TUNE_TOLERANCE_HZ = 5000
SIGNAL_RATE_HZ = 1250000


def qt_view(page):
    start, end = (float(value) for value in page.evaluate("window.zsdr.qt_view").split(","))
    return start, end


def wait_for_view(page, start, end):
    page.wait_for_function(f"window.zsdr.qt_view === '{start:.10g},{end:.10g}'", timeout=5000)


def plot_x(fraction):
    return PLOT_LEFT_PX + fraction * PLOT_WIDTH_PX


def wheel_steps(page, x_px, y_px, delta_y, steps):
    hover(page, x_px, y_px)
    for _ in range(steps):
        page.mouse.wheel(0, delta_y)


@pytest.mark.parametrize("stage_top_px", [SPECTRUM_TOP_PX + 50, WATERFALL_TOP_PX + 30], ids=["spectrum", "waterfall"])
def test_wheel_zooms_about_the_cursor_and_the_ticks_follow(mock_url, open_page, stage_top_px):
    page, errors = open_running(open_page, mock_url)
    ticks = page.evaluate("window.zsdr.qt_x_ticks")
    fraction = 0.25
    box = page.locator("canvas").first.bounding_box()
    page.mouse.move(box["x"] + plot_x(fraction), box["y"] + stage_top_px)
    page.mouse.wheel(0, -100)   # up: zoom in
    page.wait_for_function("window.zsdr.qt_view !== '0,1'", timeout=5000)
    start, end = qt_view(page)
    assert abs((end - start) - 1 / ZOOM_STEP) < VIEW_TOLERANCE
    assert abs((start + fraction * (end - start)) - fraction) < ANCHOR_TOLERANCE, "the data under the cursor stay"
    assert page.evaluate("window.zsdr.qt_x_ticks") != ticks
    page.mouse.wheel(0, 100)    # down: zoom out, back to the whole display
    wait_for_view(page, 0, 1)
    assert page.evaluate("window.zsdr.qt_x_ticks") == ticks
    assert errors == []


def test_wheel_stops_at_the_smallest_span_and_at_the_whole_display(mock_url, open_page):
    page, errors = open_running(open_page, mock_url)
    wheel_steps(page, plot_x(0.3), SPECTRUM_TOP_PX + 50, -100, 40)
    page.wait_for_function(f"(() => {{ const v = window.zsdr.qt_view.split(',').map(Number);"
                           f" return Math.abs(v[1] - v[0] - {MIN_SPAN}) < {VIEW_TOLERANCE}; }})()", timeout=10000)
    wheel_steps(page, plot_x(0.3), SPECTRUM_TOP_PX + 50, 100, 40)
    wait_for_view(page, 0, 1)
    page.evaluate("window.zsdr.set_view(-3, 5)")   # the hook clamps as the wheel does
    wait_for_view(page, 0, 1)
    assert errors == []


def test_wheel_at_the_right_edge_of_the_plot_keeps_the_right_edge(mock_url, open_page):
    page, errors = open_running(open_page, mock_url)
    page.evaluate("window.zsdr.set_view(0.5, 1)")
    wait_for_view(page, 0.5, 1)
    wheel_steps(page, plot_x(1.0) - 1, SPECTRUM_TOP_PX + 50, -100, 1)
    page.wait_for_function("window.zsdr.qt_view !== '0.5,1'", timeout=5000)
    start, end = qt_view(page)
    assert start > 0.5 and abs(end - 1) < ANCHOR_TOLERANCE, (start, end)
    assert errors == []


@pytest.mark.parametrize("peak_of", ["waterfall", "spectrum"])
def test_the_plots_follow_the_view(mock_url, open_page, peak_of):
    """Zoomed to 0.5..0.75 the tone at 0.6 of all bins sits at 0.4 of the plot, in the spectrum and the waterfall."""
    page, errors = open_running(open_page, mock_url)
    view_start, view_end = 0.5, 0.75
    page.evaluate(f"window.zsdr.set_view({view_start}, {view_end})")
    wait_for_view(page, view_start, view_end)
    freeze(page)
    png = screenshot(page)
    expected = ((TONE_BIN + 0.5) / FFT_SIZE - view_start) / (view_end - view_start) * PLOT_WIDTH_PX
    if peak_of == "waterfall":
        found = waterfall_peak_x(png, WATERFALL_TOP_PX, NEW_ROWS_PX)
    else:
        tops = spectrum_trace_tops(png)
        found = tops.index(min(tops))
    assert abs(found - expected) <= TONE_COLUMN_TOLERANCE_PX * 2, (found, expected)   # the zoom widens the column
    assert errors == []


def test_drag_pans_the_view_and_the_ticks(mock_url, open_page):
    page, errors = open_running(open_page, mock_url)
    page.evaluate("window.zsdr.set_view(0.25, 0.5)")
    wait_for_view(page, 0.25, 0.5)
    ticks = page.evaluate("window.zsdr.qt_x_ticks")
    box = page.locator("canvas").first.bounding_box()
    y_px = box["y"] + SPECTRUM_TOP_PX + 50
    page.mouse.move(box["x"] + plot_x(0.6), y_px)
    page.mouse.down()
    page.mouse.move(box["x"] + plot_x(0.6) - DRAG_PX / 2, y_px, steps=5)
    page.mouse.move(box["x"] + plot_x(0.6) - DRAG_PX, y_px, steps=5)
    page.mouse.up()
    page.wait_for_function("window.zsdr.qt_view !== '0.25,0.5'", timeout=5000)
    start, end = qt_view(page)
    assert abs((end - start) - 0.25) < VIEW_TOLERANCE, "panning keeps the span"
    expected = 0.25 + DRAG_PX / PLOT_WIDTH_PX * 0.25   # dragging left shows what lies to the right
    assert abs(start - expected) < DRAG_TOLERANCE_PX / PLOT_WIDTH_PX * 0.25, (start, expected)
    assert page.evaluate("window.zsdr.qt_x_ticks") != ticks
    page.evaluate("window.zsdr.set_view(0.05, 0.3)")
    wait_for_view(page, 0.05, 0.3)
    page.mouse.move(box["x"] + plot_x(0.05), y_px)
    page.mouse.down()
    page.mouse.move(box["x"] + plot_x(0.95), y_px, steps=10)   # 0.9 of the plot: past the left edge, clamped
    page.mouse.up()
    page.wait_for_function("window.zsdr.qt_view === '0,0.25'", timeout=5000)
    assert errors == []


def test_a_press_below_the_drag_threshold_does_not_pan(mock_url, open_page):
    page, errors = open_running(open_page, mock_url)
    page.evaluate("window.zsdr.set_view(0.25, 0.5)")
    wait_for_view(page, 0.25, 0.5)
    box = page.locator("canvas").first.bounding_box()
    y_px = box["y"] + SPECTRUM_TOP_PX + 50
    page.mouse.move(box["x"] + plot_x(0.6), y_px)
    page.mouse.down()
    page.mouse.move(box["x"] + plot_x(0.6) - CLICK_PX, y_px)
    page.mouse.up()
    page.wait_for_timeout(PAN_SETTLE_MS)   # nothing to wait for: the absence of a pan
    assert qt_view(page) == (0.25, 0.5)
    assert errors == []


def test_a_right_button_drag_pans_too(mock_url, open_page):
    page, errors = open_running(open_page, mock_url)
    page.evaluate("window.zsdr.set_view(0.25, 0.5)")
    wait_for_view(page, 0.25, 0.5)
    box = page.locator("canvas").first.bounding_box()
    y_px = box["y"] + SPECTRUM_TOP_PX + 50
    page.mouse.move(box["x"] + plot_x(0.6), y_px)
    page.mouse.down(button="right")
    page.mouse.move(box["x"] + plot_x(0.6) - DRAG_PX, y_px, steps=10)
    page.mouse.up(button="right")
    page.wait_for_function("window.zsdr.qt_view !== '0.25,0.5'", timeout=5000)
    assert qt_view(page)[0] > 0.25 + PAN_MOVED_MIN
    assert errors == []


def test_double_click_tunes_to_the_frequency_under_the_cursor(mock_url, open_page):
    page, errors = open_running(open_page, mock_url)
    page.evaluate("window.zsdr.set_view(0.25, 0.75)")
    wait_for_view(page, 0.25, 0.75)
    freq_hz = page.evaluate("window.zsdr.qt_freq_mhz") * 1e6
    fraction = 0.8
    box = page.locator("canvas").first.bounding_box()
    page.mouse.dblclick(box["x"] + plot_x(fraction), box["y"] + SPECTRUM_TOP_PX + 50)
    expected_hz = freq_hz + (0.25 + fraction * 0.5 - 0.5) * SIGNAL_RATE_HZ
    page.wait_for_function(f"Math.abs(window.zsdr.qt_freq_mhz * 1e6 - {expected_hz}) < {TUNE_TOLERANCE_HZ}",
                           timeout=10000)
    tuned_hz = round(page.evaluate("window.zsdr.qt_freq_mhz") * 1e6)
    page.wait_for_function(f"window.zsdr.stats && window.zsdr.stats.freq_hz === {tuned_hz}", timeout=10000)
    assert qt_view(page) == (0.25, 0.75), "the view stays when the rate changes"
    assert errors == []


def test_double_click_on_the_waterfall_tunes_too(mock_url, open_page):
    page, errors = open_running(open_page, mock_url)
    freq_hz = page.evaluate("window.zsdr.qt_freq_mhz") * 1e6
    box = page.locator("canvas").first.bounding_box()
    page.mouse.dblclick(box["x"] + plot_x(0.75), box["y"] + WATERFALL_TOP_PX + 40)
    expected_hz = freq_hz + 0.25 * SIGNAL_RATE_HZ
    page.wait_for_function(f"Math.abs(window.zsdr.qt_freq_mhz * 1e6 - {expected_hz}) < {TUNE_TOLERANCE_HZ}",
                           timeout=10000)
    assert errors == []


def test_the_view_is_not_part_of_the_hash_and_a_rate_change_keeps_it(mock_url, open_page):
    """The hash has no view, and set_signal leaves the view alone."""
    page, errors = open_running(open_page, mock_url)
    page.evaluate("window.zsdr.set_view(0.25, 0.5)")
    wait_for_view(page, 0.25, 0.5)
    assert "view" not in page.evaluate("location.hash")
    page.evaluate(f"window.zsdr.configure({{ rate: {RATE_AFTER_CHANGE_SPS} }})")
    page.wait_for_function(f"window.zsdr.stats && window.zsdr.stats.rate_hz === {RATE_AFTER_CHANGE_SPS}", timeout=15000)
    assert qt_view(page) == (0.25, 0.5)
    assert errors == []


def test_a_board_that_answers_late_does_not_warn(dist, open_page, alone):
    with mock_board(dist, "--restart-ms", str(PERF_BOARD_ANSWER_MS)) as url:
        page, errors = open_page(url, init_script=PERF_SEEN_INIT)
        page.wait_for_function(f"window.zsdr && window.zsdr.qt_rows >= {ROWS_WANTED}", timeout=LOAD_TIMEOUT_MS)
        page.wait_for_timeout(PERF_QUIET_MS)
        page.evaluate("window.zsdr_command('rx', {cmd: 'close'})")
        page.wait_for_timeout(PERF_QUIET_MS / 2)
        page.evaluate("window.zsdr_command('rx', {cmd: 'connect'})")
        page.wait_for_timeout(PERF_QUIET_MS)
        page.evaluate("window.zsdr.configure({ fft_size: 2048, rows_per_s: 30 })")
        page.wait_for_timeout(PERF_QUIET_MS)
        assert errors == []
        skip_if_the_warnings_are_the_loaded_host(page)


# The dock areas of the panels: qml/DockArea.qml, qml/DockPanel.qml, src/dock_layout.cpp.

def wait_for_item(page, name, present=True):
    page.wait_for_function(f"window.zsdr.qt_layout().some((item) => item.name === '{name}') === {str(present).lower()}",
                           timeout=10000)


def canvas_point(page, item, fx=0.5, fy=0.5):
    canvas = page.locator("canvas").first.bounding_box()
    return canvas["x"] + item["x"] + item["width"] * fx, canvas["y"] + item["y"] + item["height"] * fy


def press(page, name):
    """Click the middle of a named item, once it shows."""
    wait_for_item(page, name)
    page.mouse.click(*canvas_point(page, item_box(page, name)))


def choose_from_menu(page, panel, entry):
    press(page, f"dockMenu_{panel}")
    press(page, f"dock{entry}_{panel}")
    page.wait_for_timeout(300)


def drag_header(page, panel, target_x, target_y):
    start = canvas_point(page, item_box(page, f"dockHeader_{panel}"), 0.3)
    canvas = page.locator("canvas").first.bounding_box()
    page.mouse.move(*start)
    page.mouse.down()
    page.mouse.move(start[0] - 30, start[1] + 10, steps=3)
    page.mouse.move(canvas["x"] + target_x, canvas["y"] + target_y, steps=10)
    page.mouse.up()
    page.wait_for_timeout(300)


def open_with_panels(open_page, mock_url):
    page, errors = open_running(open_page, mock_url)
    wait_for_item(page, "dockPanel_radio")
    return page, errors


def test_default_layout_stacks_both_panels_right_of_the_plots(mock_url, open_page):
    page, errors = open_with_panels(open_page, mock_url)
    spectrum = item_box(page, "spectrum")
    radio = item_box(page, "dockPanel_radio")
    view = item_box(page, "dockPanel_view")
    assert radio["x"] >= spectrum["x"] + spectrum["width"] and view["x"] == radio["x"]
    assert radio["y"] < view["y"]
    assert radio["width"] > 200
    assert errors == []


def test_menu_moves_a_panel_to_the_left_area(mock_url, open_page):
    page, errors = open_with_panels(open_page, mock_url)
    choose_from_menu(page, "radio", "Move")
    spectrum = item_box(page, "spectrum")
    assert item_box(page, "dockPanel_radio")["x"] + item_box(page, "dockPanel_radio")["width"] <= spectrum["x"]
    assert item_box(page, "dockPanel_view")["x"] > spectrum["x"]
    assert errors == []


def test_tabs_show_one_panel_at_a_time(mock_url, open_page):
    page, errors = open_with_panels(open_page, mock_url)
    choose_from_menu(page, "radio", "Mode")
    wait_for_item(page, "dockPanel_view", present=False)
    assert item_box(page, "dockPanel_radio")
    press(page, "dockTab_view")
    wait_for_item(page, "dockPanel_radio", present=False)
    assert item_box(page, "dockPanel_view")
    assert errors == []


def test_dragging_a_header_to_the_other_area_moves_the_panel(mock_url, open_page):
    page, errors = open_with_panels(open_page, mock_url)
    spectrum = item_box(page, "spectrum")
    drag_header(page, "view", 20, spectrum["y"] + 100)   # the drop strip of the empty left area
    assert item_box(page, "dockPanel_view")["x"] < spectrum["x"]
    assert item_box(page, "dockPanel_radio")["x"] > spectrum["x"]
    assert errors == []


DROP_PAST_MIDDLE = 0.55   # of the lower panel: past its middle, and above the status bar that covers the panel foot


def panel_drop_point(page, panel, fy):
    item = item_box(page, f"dockPanel_{panel}")
    return item["x"] + item["width"] / 2, item["y"] + item["height"] * fy


def test_a_drag_within_a_stacked_area_reorders_only_past_the_other_panel(mock_url, open_page):
    page, errors = open_with_panels(open_page, mock_url)
    drag_header(page, "radio", *panel_drop_point(page, "radio", 0.8))   # still over itself
    assert item_box(page, "dockPanel_radio")["y"] < item_box(page, "dockPanel_view")["y"]
    drag_header(page, "radio", *panel_drop_point(page, "view", DROP_PAST_MIDDLE))
    assert item_box(page, "dockPanel_view")["y"] < item_box(page, "dockPanel_radio")["y"]
    assert errors == []


def test_a_drag_within_a_tabbed_area_reorders_only_past_the_other_tab(mock_url, open_page):
    page, errors = open_with_panels(open_page, mock_url)
    choose_from_menu(page, "radio", "Mode")
    wait_for_item(page, "dockTab_view")
    area = item_box(page, "dockRight")
    drag_header(page, "radio", area["x"] + area["width"] * 0.5, 100)   # right of its own tab, left of the other
    assert item_box(page, "dockTab_radio")["x"] < item_box(page, "dockTab_view")["x"]
    drag_header(page, "radio", area["x"] + area["width"] * 0.95, 100)
    assert item_box(page, "dockTab_view")["x"] < item_box(page, "dockTab_radio")["x"]
    assert errors == []


def test_the_layout_survives_a_reload(mock_url, open_page):
    page, errors = open_with_panels(open_page, mock_url)
    choose_from_menu(page, "radio", "Move")
    page.reload()
    page.wait_for_function(f"window.zsdr && window.zsdr.qt_rows >= {ROWS_WANTED}", timeout=LOAD_TIMEOUT_MS)
    wait_for_item(page, "dockPanel_radio")
    assert item_box(page, "dockPanel_radio")["x"] < item_box(page, "spectrum")["x"]
    assert errors == []


def test_hiding_a_side_gives_the_plots_its_width_and_the_strip_brings_it_back(mock_url, open_page):
    page, errors = open_with_panels(open_page, mock_url)
    before = item_box(page, "plots")["width"]
    press(page, "dockHide_right")
    wait_for_item(page, "dockPanel_radio", present=False)
    assert item_box(page, "plots")["width"] > before + 200
    press(page, "dockShow_right")
    wait_for_item(page, "dockPanel_radio")
    assert item_box(page, "plots")["width"] == before
    assert errors == []


# The page as the web build of apps/multiapp serves it: the app list at /, the page at /zsdr-web/, the menu App > Exit.

PAGE_PATH = "zsdr-web/"
OTHER_USER = "10.0.0.5"
MENU_ITEM_WAIT_MS = 10000
EXIT_WAIT_MS = 20000
APP_STATE_TRIES = 60
APP_STATE_WAIT_S = 0.25


def app_state(base_url, name):
    """The entry of an app in the board's /apps."""
    with urllib.request.urlopen(base_url + "apps", timeout=5) as response:
        return next(app for app in json.load(response)["apps"] if app["name"] == name)


def wait_for_app_state(base_url, name, state):
    for _ in range(APP_STATE_TRIES):
        entry = app_state(base_url, name)
        if entry["state"] == state:
            return entry
        time.sleep(APP_STATE_WAIT_S)
    raise AssertionError(f"{name} is {entry['state']}, not {state}")


def open_page_rows(open_page, url):
    page, errors = open_page(url)
    page.wait_for_function(f"window.zsdr && window.zsdr.qt_rows >= {ROWS_WANTED}", timeout=LOAD_TIMEOUT_MS)
    return page, errors


def open_app_menu_by_mouse(page):
    bar = item_box(page, "menuBar")
    page.mouse.click(*canvas_point(page, bar, 0.02))   # the first menu title, "App", at the left end of the bar
    wait_for_item(page, "exitItem")


def choose_exit_by_mouse(page):
    open_app_menu_by_mouse(page)
    page.mouse.click(*canvas_point(page, item_box(page, "exitItem")))


def choose_exit_by_keyboard(page):
    page.keyboard.press("Alt+a")   # the mnemonic of "&App"
    wait_for_item(page, "exitItem")
    page.keyboard.press("ArrowDown")
    page.keyboard.press("Enter")


def test_the_menu_bar_has_one_menu_with_exit_and_leaves_the_layout_alone(dist, open_page):
    with mock_board(dist, "--multiapp", "--running", "zsdr_web") as base_url:
        page, errors = open_page_rows(open_page, base_url + PAGE_PATH)
        bar = item_box(page, "menuBar")
        assert (bar["x"], bar["y"], bar["width"]) == (0, 0, VIEWPORT["width"])
        assert item_box(page, "spectrum")["y"] == bar["height"] + MARGIN_PX
        open_app_menu_by_mouse(page)
        assert item_box(page, "exitItem")["y"] >= bar["height"]   # the menu opens below the bar, over the plots
        assert item_box(page, "dockPanel_radio")["x"] >= item_box(page, "spectrum")["x"] + item_box(page, "spectrum")["width"]
        assert errors == []


@pytest.mark.parametrize("choose_exit", [choose_exit_by_mouse, choose_exit_by_keyboard], ids=["mouse", "keyboard"])
def test_exit_stops_the_app_and_lands_on_the_app_list(dist, open_page, choose_exit):
    with mock_board(dist, "--multiapp", "--running", "zsdr_web") as base_url:
        page, errors = open_page_rows(open_page, base_url + PAGE_PATH)
        choose_exit(page)
        page.wait_for_url(base_url, timeout=EXIT_WAIT_MS)
        assert wait_for_app_state(base_url, "zsdr_web", "stopped")["in_use"] is False
        assert page.locator("body").text_content().count("zsdr_web") > 0   # the list of apps
        assert errors == []


def test_a_refused_stop_is_shown_and_the_page_goes_on(dist, open_page):
    with mock_board(dist, "--multiapp", "--running", "zsdr_web", "--drive-busy") as base_url:
        page, errors = open_page_rows(open_page, base_url + PAGE_PATH)
        choose_exit_by_mouse(page)
        page.wait_for_function("window.zsdr.qt_status.includes('Exit')", timeout=EXIT_WAIT_MS)
        assert page.url.split("#")[0] == base_url + PAGE_PATH + "index.html"   # not on the list
        assert "busy" in page.evaluate("window.zsdr.qt_status")
        assert app_state(base_url, "zsdr_web")["state"] == "running"
        rows_before = page.evaluate("window.zsdr.qt_rows")
        page.wait_for_function(f"window.zsdr.qt_rows > {rows_before}", timeout=LOAD_TIMEOUT_MS)   # the stream came back
        assert page.evaluate("window.zsdr.qt_status").startswith("Exit:")   # and the reason stays


def test_a_bookmark_to_the_page_starts_the_stopped_app(dist, open_page):
    with mock_board(dist, "--multiapp") as base_url:
        assert app_state(base_url, "zsdr_web")["state"] == "stopped"
        page, errors = open_page_rows(open_page, base_url + PAGE_PATH)
        assert app_state(base_url, "zsdr_web")["state"] == "running"
        assert page.locator("#loading-back").is_hidden()
        assert errors == []


# The board's one HTTP server answers nothing else while a file streams: the wasm.gz of 7.4 MB takes 6 to 7 s (measured on
# the S31 CoreBoard), the old 3 s limit of GET /apps ended every start. The mock streams the wasm for SLOW_WASM_S.
SLOW_WASM = ("--slow-file", "zsdr_qt.wasm", "--slow-s", "5")
OLD_GET_LIMIT_S = 3


def test_a_bookmark_starts_the_stopped_app_before_the_wasm_download_blocks_the_board(dist, browser):
    with mock_board(dist, "--multiapp", *SLOW_WASM) as base_url:
        page = browser.new_page(viewport=VIEWPORT)
        try:
            errors = []
            record_console_errors(page, errors)
            wasm_requests = []
            page.on("request", lambda request: wasm_requests.append(request.url) if request.url.endswith("/zsdr_qt.wasm") else None)
            started = time.monotonic()
            page.goto(base_url + PAGE_PATH)
            page.wait_for_function(f"window.zsdr && window.zsdr.qt_rows >= {ROWS_WANTED}", timeout=LOAD_TIMEOUT_MS)
            assert len(wasm_requests) == 1
            lines = page.locator("#loading-log").text_content()
            assert 0 <= lines.index("starting zsdr_web") < lines.index("download started")   # the app first
            assert page.locator("#loading-back").is_hidden()
            assert time.monotonic() - started > OLD_GET_LIMIT_S   # the download did block the board
            assert errors == []
        finally:
            page.close()


def test_a_download_of_another_client_that_blocks_the_board_does_not_end_the_start(dist, open_page):
    with mock_board(dist, "--multiapp", *SLOW_WASM) as base_url:
        other = threading.Thread(target=lambda: urllib.request.urlopen(base_url + PAGE_PATH + "zsdr_qt.wasm", timeout=30).read())
        other.start()
        time.sleep(0.5)   # the download is under way
        page, errors = open_page_rows(open_page, base_url + PAGE_PATH)
        other.join()
        assert app_state(base_url, "zsdr_web")["state"] == "running"
        assert page.locator("#loading-back").is_hidden()
        assert errors == []


def test_a_refused_start_asks_for_no_wasm(dist, browser):
    with mock_board(dist, "--multiapp", "--fail-start", *SLOW_WASM) as base_url:
        page = browser.new_page(viewport=VIEWPORT)
        try:
            requested = []
            page.on("request", lambda request: requested.append(request.url) if "zsdr_qt.wasm" in request.url else None)
            page.goto(base_url + PAGE_PATH)
            page.wait_for_selector("#loading-back:visible", timeout=LOAD_TIMEOUT_MS)
            page.wait_for_timeout(APP_LIST_SETTLE_MS)
            assert "out of memory" in page.locator("#status-message").text_content()
            assert requested == []
        finally:
            page.close()


def test_the_page_asks_before_it_takes_the_board_from_another_app_and_goes_on_with_a_yes(dist, open_page):
    questions = []
    with mock_board(dist, "--multiapp", "--running", "vrt_49_2", "--in-use-by", OTHER_USER) as base_url:
        page, errors = open_page(base_url + PAGE_PATH)
        page.on("dialog", lambda dialog: (questions.append(dialog.message), dialog.accept()))
        page.wait_for_function(f"window.zsdr && window.zsdr.qt_rows >= {ROWS_WANTED}", timeout=LOAD_TIMEOUT_MS)
        assert len(questions) == 1 and OTHER_USER in questions[0] and "vrt_49_2" in questions[0]
        assert app_state(base_url, "zsdr_web")["state"] == "running"
        assert app_state(base_url, "vrt_49_2")["state"] == "stopped"
        assert [error for error in errors if "409" not in error] == []   # the refusal that the question follows


def test_a_no_to_the_question_leaves_the_other_app_alone_and_offers_the_way_back(dist, open_page):
    questions = []
    with mock_board(dist, "--multiapp", "--running", "vrt_49_2", "--in-use-by", OTHER_USER) as base_url:
        page, errors = open_page(base_url + PAGE_PATH)
        page.on("dialog", lambda dialog: (questions.append(dialog.message), dialog.dismiss()))
        page.wait_for_selector("#loading-back:visible", timeout=LOAD_TIMEOUT_MS)
        assert len(questions) == 1
        assert app_state(base_url, "vrt_49_2")["state"] == "running"
        assert app_state(base_url, "zsdr_web")["state"] == "stopped"
        assert page.locator("#loading-step").text_content() == "Failed"
        assert OTHER_USER in page.locator("#status-message").text_content()
        page.locator("#loading-back").click()
        page.wait_for_url(base_url, timeout=EXIT_WAIT_MS)


def test_an_app_that_fails_to_start_leaves_the_loading_screen_with_the_link(dist, open_page):
    with mock_board(dist, "--multiapp", "--fail-start") as base_url:
        page, errors = open_page(base_url + PAGE_PATH)
        page.wait_for_selector("#loading-back:visible", timeout=LOAD_TIMEOUT_MS)
        assert page.locator("#loading-back").get_attribute("href") == "/"
        assert page.locator("#loading-back").text_content() == "Back to the apps"
        assert "out of memory" in page.locator("#status-message").text_content()


def test_a_failed_load_has_no_link_where_there_is_no_app_list(dist, mock_url, browser):
    page = browser.new_page(viewport=VIEWPORT)
    try:
        page.route("**/zsdr_qt.wasm", lambda route: route.fulfill(status=404))
        page.goto(mock_url)
        page.wait_for_function("window.zsdr && window.zsdr.qt_failed", timeout=LOAD_TIMEOUT_MS)
        page.wait_for_timeout(APP_LIST_SETTLE_MS)
        assert page.locator("#loading-step").text_content() == "Failed"
        assert page.locator("#loading-back").is_hidden()
    finally:
        page.close()


def test_a_failed_load_next_to_an_app_list_has_the_link(dist, browser):
    with mock_board(dist, "--multiapp", "--running", "zsdr_web") as base_url:
        page = browser.new_page(viewport=VIEWPORT)
        try:
            page.route("**/zsdr_qt.wasm", lambda route: route.fulfill(status=404))
            page.goto(base_url + PAGE_PATH)
            page.wait_for_selector("#loading-back:visible", timeout=LOAD_TIMEOUT_MS)
        finally:
            page.close()


APP_LIST_SETTLE_MS = 1500   # the probe of /apps answers well within this; the link must still be hidden after it


def test_exit_on_the_standalone_firmware_reloads_the_page(mock_url, open_page):
    page, errors = open_running(open_page, mock_url)
    page.evaluate("window.marker_of_the_first_load = true")
    choose_exit_by_mouse(page)
    page.wait_for_function(f"window.marker_of_the_first_load === undefined && window.zsdr && window.zsdr.qt_rows >= {ROWS_WANTED}",
                           timeout=LOAD_TIMEOUT_MS)
    assert page.url.split("#")[0] == mock_url
    assert errors == []


def test_the_page_works_below_the_standalone_root_too(dist, open_page):
    """The relative /info and /iq: the page at /zsdr-web/index.html reads the same stream as at /zsdr-web/."""
    with mock_board(dist, "--multiapp", "--running", "zsdr_web") as base_url:
        page, errors = open_page_rows(open_page, base_url + PAGE_PATH + "index.html")
        assert page.evaluate("window.zsdr.info.board") == "zsdr-web-mock"
        assert errors == []
