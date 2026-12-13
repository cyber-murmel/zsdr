# SPDX-License-Identifier: GPL-3.0-or-later
"""zsdr-qt in headless Chromium (Playwright) against the mock board: the Qt for WebAssembly app is built with
`make -C web/zsdr-qt` and served by the mock server. The JS workers of web/zsdr-web must run, their rows must
reach C++ (window.zsdr.qt_rows), the canvas must show the QML text and the console must stay free of errors.

Working command (NixOS, from the repository root; the first nix-shell builds Qt for wasm, about an hour):
  PW=$(nix-build '<nixpkgs>' -A playwright-driver.browsers --no-out-link)
  PLAYWRIGHT_BROWSERS_PATH=$PW PLAYWRIGHT_SKIP_VALIDATE_HOST_REQUIREMENTS=true \\
    nix-shell web/zsdr-qt/shell.nix --run 'python3 -m pytest -q tests/host/test_zsdr_qt_page.py'
"""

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
BACKGROUND_RGB = (0x20, 0x40, 0x60)   # the QML window, not the page body (#101820)
COUNTER_RGB = (0x80, 0xD0, 0xFF)
BACKGROUND_SHARE_MIN = 0.5
FFT_SIZE = 1024
TONE_BIN = FFT_SIZE // 2 + round(125000 / 1250000 * FFT_SIZE)   # the mock's defaults: tone 125 kHz at 1.25 MS/s
TONE_BIN_TOLERANCE = 3
ROWS_IN_FLIGHT_MAX = 200   # rows the DSP worker posted that C++ has not been given yet when both are read
GZIP_WASM_MAX_BYTES = 10 * 1000 * 1000


@pytest.fixture(scope="module")
def dist():
    if shutil.which("qt-cmake") is None:
        pytest.skip("qt-cmake of Qt for wasm is not on PATH: run inside nix-shell web/zsdr-qt/shell.nix")
    result = subprocess.run(["make", "-C", str(QT_DIR)], capture_output=True, text=True)
    assert result.returncode == 0, result.stdout[-2000:] + result.stderr[-2000:]
    return DIST


@pytest.fixture(scope="module")
def mock_url(dist):
    proc = subprocess.Popen([sys.executable, str(REPO / "apps/zsdr-web/tools/mock_server.py"), "--port", "0",
                             "--www", str(dist)], stdout=subprocess.PIPE, text=True)
    port = re.search(r":(\d+)/", proc.stdout.readline()).group(1)
    yield f"http://127.0.0.1:{port}/"
    proc.terminate()
    proc.wait(5)


@pytest.fixture(scope="module")
def run(mock_url):
    """The page after it has received ROWS_WANTED rows in C++: (page, console errors, canvas screenshot)."""
    errors = []
    with sync_playwright() as pw:
        try:
            browser = pw.chromium.launch(args=GL_ARGS)
        except Exception as error:   # no browser installed
            pytest.skip(f"no chromium: {str(error)[:100]}")
        page = browser.new_page(viewport={"width": 640, "height": 360})
        page.on("console", lambda msg: errors.append(msg.text) if msg.type == "error" else None)
        page.on("pageerror", lambda exc: errors.append(str(exc)))
        page.goto(mock_url)
        page.wait_for_function(f"window.zsdr && window.zsdr.qt_rows >= {ROWS_WANTED}", timeout=LOAD_TIMEOUT_MS)
        page.wait_for_timeout(1000)   # the scene graph draws the counter after the signal
        yield page, errors, page.locator("canvas").first.screenshot()
        browser.close()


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


def share_of_colour(png, rgb):
    width, height, bpp, rows = decode_png(png)
    hits = sum(1 for row in rows for x in range(width) if tuple(row[x * bpp:x * bpp + 3]) == rgb)
    return hits / (width * height)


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


def test_canvas_shows_the_qml_counter(run):
    png = run[2]
    assert share_of_colour(png, BACKGROUND_RGB) > BACKGROUND_SHARE_MIN
    assert share_of_colour(png, COUNTER_RGB) > 0


def test_no_console_errors(run):
    assert run[1] == []


def test_wasm_gzip_size(dist):
    size = len(gzip.compress((dist / "zsdr_qt.wasm").read_bytes(), 9))
    print(f"zsdr_qt.wasm: {(dist / 'zsdr_qt.wasm').stat().st_size} B raw, {size} B gzip -9")
    assert size < GZIP_WASM_MAX_BYTES
