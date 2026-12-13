# SPDX-License-Identifier: GPL-3.0-or-later
"""The Qt for WebAssembly toolchain end to end: the hello QML app of web/zsdr-qt is built with qt-cmake, served
over plain http and opened in headless Chromium (Playwright). The canvas must show the red rectangle and the
browser console must stay free of errors.

Working command (NixOS, from the repository root; the first nix-shell builds Qt for wasm, about an hour):
  PW=$(nix-build '<nixpkgs>' -A playwright-driver.browsers --no-out-link)
  PLAYWRIGHT_BROWSERS_PATH=$PW PLAYWRIGHT_SKIP_VALIDATE_HOST_REQUIREMENTS=true \\
    nix-shell web/zsdr-qt/shell.nix --run 'python3 -m pytest -q tests/host/test_zsdr_qt_hello.py'
"""

import functools
import http.server
import shutil
import struct
import subprocess
import threading
import zlib

import pytest

from conftest import REPO

pytest.importorskip("playwright")
from playwright.sync_api import sync_playwright  # noqa: E402

HELLO_SRC = REPO / "web/zsdr-qt/hello"
BUILD_DIR = REPO.parents[2] / "build-clanker/zsdr-qt/hello"
RECTANGLE_RGB = (255, 0, 0)
GL_ARGS = ["--use-angle=swiftshader", "--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"]
LOAD_TIMEOUT_MS = 60000
RED_SHARE_MIN = 0.3  # the rectangle fills the window, the text covers a small part


@pytest.fixture(scope="module")
def hello_dist():
    if shutil.which("qt-cmake") is None:
        pytest.skip("qt-cmake of Qt for wasm is not on PATH: run inside nix-shell web/zsdr-qt/shell.nix")
    subprocess.run(["qt-cmake", "-S", str(HELLO_SRC), "-B", str(BUILD_DIR), "-G", "Ninja"], check=True)
    subprocess.run(["cmake", "--build", str(BUILD_DIR)], check=True)
    return BUILD_DIR


@pytest.fixture(scope="module")
def base_url(hello_dist):
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(hello_dist))
    handler.log_message = lambda *args: None
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    yield f"http://127.0.0.1:{server.server_port}"
    server.shutdown()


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


def test_hello_renders_the_rectangle_without_console_errors(base_url):
    errors = []
    with sync_playwright() as pw:
        browser = pw.chromium.launch(args=GL_ARGS)
        page = browser.new_page(viewport={"width": 400, "height": 300})
        page.on("console", lambda msg: errors.append(msg.text) if msg.type == "error" else None)
        page.on("pageerror", lambda exc: errors.append(str(exc)))
        page.goto(f"{base_url}/hello.html")
        # Qt puts its canvas into an open shadow root, which the selector engine of Playwright pierces.
        page.locator("canvas").first.wait_for(state="visible", timeout=LOAD_TIMEOUT_MS)
        page.wait_for_timeout(2000)
        png = page.locator("canvas").first.screenshot()
        browser.close()
    assert share_of_colour(png, RECTANGLE_RGB) > RED_SHARE_MIN
    assert errors == []
