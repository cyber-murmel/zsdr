# SPDX-License-Identifier: GPL-3.0-or-later
"""zsdr-qt in headless Chromium (Playwright) against the mock board: the Qt for WebAssembly app is built with
`make -C web/zsdr-qt` and served by the mock server. The JS workers of web/zsdr-web must run, their rows must
reach C++ (window.zsdr.qt_rows), the canvas must show the QML text and the console must stay free of errors.

Working command (NixOS, from the repository root; the first nix-shell builds Qt for wasm, about an hour):
  PW=$(nix-build '<nixpkgs>' -A playwright-driver.browsers --no-out-link)
  PLAYWRIGHT_BROWSERS_PATH=$PW PLAYWRIGHT_SKIP_VALIDATE_HOST_REQUIREMENTS=true \\
    nix-shell web/zsdr-qt/shell.nix --run 'python3 -m pytest -q tests/host/test_zsdr_qt_page.py'
"""

import contextlib
import gzip
import re
import shutil
import struct
import subprocess
import sys
import zlib

import pytest

from conftest import REPO

pytest.importorskip("playwright")
pytest.importorskip("websockets")
from playwright.sync_api import sync_playwright  # noqa: E402

QT_DIR = REPO / "web/zsdr-qt"
DIST = QT_DIR / "dist"
GL_ARGS = ["--use-angle=swiftshader", "--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"]
LOAD_TIMEOUT_MS = 60000
ROWS_WANTED = 100
VIEWPORT = {"width": 960, "height": 640}
# The layout of qml/Main.qml, in canvas pixels: the controls (three rows of 32 px and 4 px between) and the status
# line above the plots, which start at the margin, and the waterfall below the spectrum.
MARGIN_PX = 12
PLOT_WIDTH_PX = VIEWPORT["width"] - 2 * MARGIN_PX
CONTROLS_HEIGHT_PX = 104
STATUS_HEIGHT_PX = 17
SPECTRUM_HEIGHT_PX = 200
WATERFALL_TOP_PX = MARGIN_PX + CONTROLS_HEIGHT_PX + STATUS_HEIGHT_PX + SPECTRUM_HEIGHT_PX
WATERFALL_ROWS_PX = 90   # of its 295 pixel rows: one history row per pixel row, ROWS_WANTED rows have arrived
TONE_COLUMN_TOLERANCE_PX = 6
FFT_SIZE = 1024
TONE_BIN = FFT_SIZE // 2 + round(125000 / 1250000 * FFT_SIZE)   # the mock's defaults: tone 125 kHz at 1.25 MS/s
TONE_BIN_TOLERANCE = 3
SPECTRUM_TOP_PX = MARGIN_PX + CONTROLS_HEIGHT_PX + STATUS_HEIGHT_PX
RATE_AFTER_CHANGE_SPS = 2500000
TONE_BIN_AFTER_RATE_CHANGE = FFT_SIZE // 2 + round(125000 / RATE_AFTER_CHANGE_SPS * FFT_SIZE)
ROWS_AFTER_RATE_CHANGE = 30   # new rows to wait for; the rows of the old rate stay below them
NEW_ROWS_PX = 10             # the top pixel rows of the waterfall, newest first
OLD_ROWS_PX = (70, 90)       # pixel rows that still show the old tone, ROWS_AFTER_RATE_CHANGE + in flight < 70
ROWS_IN_FLIGHT_MAX = 200   # rows the DSP worker posted that C++ has not been given yet when both are read
GZIP_WASM_MAX_BYTES = 10 * 1000 * 1000


@pytest.fixture(scope="module")
def dist():
    if shutil.which("qt-cmake") is None:
        pytest.skip("qt-cmake of Qt for wasm is not on PATH: run inside nix-shell web/zsdr-qt/shell.nix")
    result = subprocess.run(["make", "-C", str(QT_DIR)], capture_output=True, text=True)
    assert result.returncode == 0, result.stdout[-2000:] + result.stderr[-2000:]
    return DIST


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


@pytest.fixture(scope="module")
def open_page(browser):
    """open_page(url) -> (page, console errors) after the first rows have reached C++; pages close at the end."""
    pages = []

    def open_it(url):
        errors = []
        page = browser.new_page(viewport=VIEWPORT)
        pages.append(page)
        page.on("console", lambda msg: errors.append(msg.text) if msg.type == "error" else None)
        page.on("pageerror", lambda exc: errors.append(str(exc)))
        page.goto(url)
        return page, errors

    yield open_it
    for page in pages:
        page.close()


@pytest.fixture(scope="module")
def run(mock_url, open_page):
    """The page after it has received ROWS_WANTED rows in C++: (page, console errors, canvas screenshot)."""
    page, errors = open_page(mock_url)
    page.wait_for_function(f"window.zsdr && window.zsdr.qt_rows >= {ROWS_WANTED}", timeout=LOAD_TIMEOUT_MS)
    page.wait_for_timeout(1000)   # the scene graph draws the counter after the signal
    return page, errors, page.locator("canvas").first.screenshot()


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
            pixel = row[(MARGIN_PX + x) * bpp:(MARGIN_PX + x) * bpp + 3]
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


def test_wasm_gzip_size(dist):
    size = len(gzip.compress((dist / "zsdr_qt.wasm").read_bytes(), 9))
    print(f"zsdr_qt.wasm: {(dist / 'zsdr_qt.wasm').stat().st_size} B raw, {size} B gzip -9")
    assert size < GZIP_WASM_MAX_BYTES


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
        for x in range(MARGIN_PX, MARGIN_PX + PLOT_WIDTH_PX):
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
        hits = [y for y in column if is_row_max_yellow(rows[y][(MARGIN_PX + x) * bpp:(MARGIN_PX + x) * bpp + 3])]
        tops.append(hits[0] - SPECTRUM_TOP_PX if hits else SPECTRUM_HEIGHT_PX)
    return tops


def test_spectrum_shows_the_tone_as_a_peak(run):
    tops = spectrum_trace_tops(run[2])
    window = tops[round(tone_x(TONE_BIN)) - TONE_COLUMN_TOLERANCE_PX:round(tone_x(TONE_BIN)) + TONE_COLUMN_TOLERANCE_PX]
    median = sorted(tops)[len(tops) // 2]
    assert min(window) < median - 30, (min(window), median)
    assert min(window) == min(tops) or min(tops) < min(window) + 5   # the tone is the highest line, burst aside


def test_waterfall_scrolls_with_the_newest_row_at_the_top(mock_url, open_page):
    page, errors = open_page(mock_url)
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
    assert abs(oldest_x - tone_x(TONE_BIN)) <= TONE_COLUMN_TOLERANCE_PX, oldest_x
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
DEFAULT_HASH = {"freq": "2437", "rate": "1250000", "gain": "auto", "fft": "1024", "window": "1", "reduction": "max",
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


def test_partial_hash_is_completed_in_the_format_of_the_js_page(mock_url, open_page):
    page, _ = open_page(mock_url + "#window=2&ble=0")
    wait_for_stream(page)
    written = page.evaluate("location.hash.slice(1)")
    assert [pair.split("=")[0] for pair in written.split("&")] == HASH_KEY_ORDER   # same keys and order as controls.js
    assert page.evaluate(HASH_FIELDS) == {**DEFAULT_HASH, "window": "2", "ble": "0"}


def test_a_change_updates_the_hash(mock_url, open_page):
    page, errors = open_page(mock_url)
    wait_for_stream(page)
    page.evaluate("window.zsdr.configure({ fft_size: 512, window: 3, rows_per_s: 120, freq_mhz: 2450, gain: 30 })")
    page.evaluate("window.zsdr.set_colormap('viridis'); window.zsdr.set_reduction('mean'); "
                  "window.zsdr.set_band('zigbee', false); window.zsdr.set_db(-100, -30)")
    page.wait_for_function("window.zsdr.qt_bins === 512", timeout=10000)
    assert page.evaluate(HASH_FIELDS) == {**DEFAULT_HASH, "fft": "512", "window": "3", "rps": "120", "freq": "2450",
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


def test_invalid_settings_are_refused_as_on_the_js_page(mock_url, open_page):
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
