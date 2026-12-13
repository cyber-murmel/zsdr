# SPDX-License-Identifier: GPL-3.0-or-later
"""A minimal Chrome DevTools Protocol client for the board soak tests (test_zsdr_web_board.py).

Playwright switches the Network domain on, and at 40 MS/s the board's /iq WebSocket delivers about 450000
frames per second: the Playwright driver (node) dies with `write EINVAL` after some 30 s, whatever the page
does. This client enables only Runtime, Page and Log, so the page's WebSocket frames never cross the
protocol. CdpBrowser, CdpContext and CdpPage offer the few calls Tab needs, under the names Playwright uses."""

import json
import subprocess
import tempfile
import time
import urllib.request
from pathlib import Path
from types import SimpleNamespace

from websockets.sync.client import connect

DEVTOOLS_PORT_WAIT_S = 20
CALL_TIMEOUT_S = 20


class CdpPage:
    """One page: evaluate, goto and the pageerror and console events."""

    def __init__(self, websocket_url):
        self.socket = connect(websocket_url, max_size=None, open_timeout=CALL_TIMEOUT_S)
        self.next_id = 0
        self.timeout_s = CALL_TIMEOUT_S
        self.handlers = {}
        self.loaded = False
        for domain in ("Runtime", "Page", "Log"):
            self.call(f"{domain}.enable")

    def set_default_timeout(self, timeout_ms):
        self.timeout_s = timeout_ms / 1000

    def on(self, event, handler):
        """Only pageerror and console exist here; the Network events of Playwright do not."""
        self.handlers[event] = handler

    def call(self, method, **params):
        self.next_id += 1
        call_id = self.next_id
        self.socket.send(json.dumps({"id": call_id, "method": method, "params": params}))
        end = time.time() + self.timeout_s
        while True:
            message = json.loads(self.socket.recv(timeout=max(0.1, end - time.time())))
            if message.get("id") == call_id:
                if "error" in message:
                    raise RuntimeError(f"{method}: {message['error']}")
                return message["result"]
            self.dispatch_event(message)

    def dispatch_event(self, message):
        method, params = message.get("method"), message.get("params", {})
        if method == "Page.loadEventFired":
            self.loaded = True
        elif method == "Runtime.exceptionThrown" and "pageerror" in self.handlers:
            details = params["exceptionDetails"]
            self.handlers["pageerror"](details.get("exception", {}).get("description") or details["text"])
        elif method == "Log.entryAdded" and "console" in self.handlers:
            entry = params["entry"]
            self.handlers["console"](SimpleNamespace(type=entry["level"], text=f"{entry['text']} {entry.get('url', '')}"))

    def goto(self, url, wait_until="load", timeout=None):
        self.loaded = False
        self.call("Page.navigate", url=url)
        end = time.time() + (timeout / 1000 if timeout else self.timeout_s)
        while not self.loaded:
            if time.time() > end:
                raise TimeoutError(f"no load event for {url} in {self.timeout_s} s")
            try:
                self.dispatch_event(json.loads(self.socket.recv(timeout=0.5)))
            except TimeoutError:
                continue

    def evaluate(self, expression):
        result = self.call("Runtime.evaluate", expression=expression, returnByValue=True, awaitPromise=True)
        if "exceptionDetails" in result:
            raise RuntimeError(result["exceptionDetails"].get("exception", {}).get("description", "evaluate failed"))
        return result["result"].get("value")

    def close(self):
        self.socket.close()


class CdpContext:
    def __init__(self, browser, viewport=None):
        self.browser = browser
        self.viewport = viewport

    def new_page(self):
        page = self.browser.new_page()
        if self.viewport:
            page.call("Emulation.setDeviceMetricsOverride", width=self.viewport["width"],
                      height=self.viewport["height"], deviceScaleFactor=1, mobile=False)
        return page

    def close(self):
        self.browser.close_pages()


class CdpBrowser:
    """A Chromium started here with a DevTools port; kill() is the abrupt death of the whole browser."""

    def __init__(self, executable, args):
        self.profile = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)  # Chromium still writes while it exits
        self.process = subprocess.Popen([executable, "--headless=new", "--no-sandbox", "--remote-debugging-port=0",
                                         f"--user-data-dir={self.profile.name}", *args, "about:blank"],
                                        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.port = self.read_devtools_port()
        self.pages = []

    def read_devtools_port(self):
        port_file = Path(self.profile.name) / "DevToolsActivePort"
        end = time.time() + DEVTOOLS_PORT_WAIT_S
        while time.time() < end:
            if port_file.exists() and port_file.read_text().strip():
                return int(port_file.read_text().split()[0])
            time.sleep(0.2)
        self.kill()
        raise TimeoutError("the browser did not publish its DevTools port")

    def new_context(self, viewport=None):
        return CdpContext(self, viewport)

    def new_page(self):
        request = urllib.request.Request(f"http://127.0.0.1:{self.port}/json/new?about:blank", method="PUT")
        with urllib.request.urlopen(request, timeout=CALL_TIMEOUT_S) as reply:
            page = CdpPage(json.load(reply)["webSocketDebuggerUrl"])
        self.pages.append(page)
        return page

    def close_pages(self):
        for page in self.pages:
            page.close()
        self.pages.clear()

    def kill(self):
        self.process.kill()
        self.process.wait(10)

    def close(self):
        self.close_pages()
        self.kill()
        self.profile.cleanup()
