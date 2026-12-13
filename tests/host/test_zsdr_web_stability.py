# SPDX-License-Identifier: GPL-3.0-or-later
"""Stability of zsdr-web against faults of the mock server: radio restart pauses after a change, shed
messages, a board that goes silent or away, ops while disconnected, a broken core, a lost WebGL context.
Each test runs its own mock server (apps/zsdr-web/tools/mock_server.py options) and its own page.

Working command (NixOS, from the repository root, see test_zsdr_web_browser.py for the toolchain):
  PW=$(nix-build '<nixpkgs>' -A playwright-driver.browsers --no-out-link)
  PLAYWRIGHT_BROWSERS_PATH=$PW PLAYWRIGHT_SKIP_VALIDATE_HOST_REQUIREMENTS=true \\
    nix-shell web/zsdr-web/shell.nix --run 'python3 -m pytest -q tests/host/test_zsdr_web_stability.py'
"""

import re
import shutil
import socket
import subprocess
import sys
import time

import pytest

from conftest import REPO
from zsdr_web_dist import build_dist

pytest.importorskip("playwright")
pytest.importorskip("websockets")
from playwright.sync_api import sync_playwright  # noqa: E402

pytestmark = pytest.mark.usefixtures("dist_built")

GL_ARGS = ["--use-angle=swiftshader", "--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"]
RATE_SPS = 1250000
HASH = f"#rate={RATE_SPS}&fft=1024&rps=60&window=1&running=1"
RESTART_MS = 600           # between the 150 ms lag limit and the 2 s re-measure limit of the old worker
SETTLE_S = 3
FREEZE_AFTER_S = 3
START_TRIES = 5
RECOVERY_S = 8             # silence timeout plus the retry delay, with margin


class Mock:
    """The mock server as a process on a fixed port, so it can be stopped and started again."""

    def __init__(self, *args, www=None):
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            self.port = probe.getsockname()[1]
        self.args = ["--port", str(self.port), "--rate", str(RATE_SPS), *args]
        if www:
            self.args += ["--www", str(www)]
        self.proc = None

    def start(self):
        command = [sys.executable, str(REPO / "apps/zsdr-web/tools/mock_server.py"), *self.args]
        for _ in range(START_TRIES):   # a port freed by stop() may be taken by another process meanwhile
            self.proc = subprocess.Popen(command, stdout=subprocess.PIPE, text=True)
            if self.proc.stdout.readline():
                return
            self.proc.wait(5)
            time.sleep(0.5)
        raise RuntimeError(f"mock server did not start on port {self.port}")

    def stop(self):
        if self.proc:
            self.proc.kill()
            self.proc.wait(5)
            self.proc = None

    @property
    def url(self):
        return f"http://127.0.0.1:{self.port}/"


@pytest.fixture(scope="module")
def dist():
    return build_dist()


@pytest.fixture(scope="module")
def browser():
    with sync_playwright() as pw:
        try:
            browser = pw.chromium.launch(args=GL_ARGS)
        except Exception as error:   # no browser installed
            pytest.skip(f"no chromium: {str(error)[:100]}")
        yield browser
        browser.close()


@pytest.fixture
def mock_factory(dist):
    made = []

    def make(*args, www=None):
        mock = Mock(*args, www=www)
        mock.start()
        made.append(mock)
        return mock

    yield make
    for mock in made:
        mock.stop()


@pytest.fixture
def open_page(browser):
    pages = []

    def open_at(mock, hash_text=HASH, init_script=None):
        page = browser.new_page()
        page.errors = []
        page.on("pageerror", lambda error: page.errors.append(str(error)))
        if init_script:
            page.add_init_script(init_script)
        page.goto(mock.url + hash_text)
        pages.append(page)
        return page

    yield open_at
    for page in pages:
        page.close()


def stats(page):
    return page.evaluate("JSON.parse(JSON.stringify(window.zsdr.stats))")


def wait_for_stream(page, timeout_ms=15000):
    page.wait_for_function("window.zsdr && window.zsdr.stats && window.zsdr.stats.frames_analysed > 50",
                           timeout=timeout_ms)


def assert_analysis_advances(page, seconds=1.5):
    before = stats(page)["frames_analysed"]
    time.sleep(seconds)
    assert stats(page)["frames_analysed"] > before + 50, "the waterfall froze"


def assert_stream_clean_since_reconnect(page):
    """A reconnect starts a new stream: the old one's last batch or a stale ack must not leave a gap or a parse error."""
    s = stats(page)
    assert s["gaps"] == 0 and s["parse_errors"] == 0, s


def change_tune(page, mhz):
    page.fill("#freq", str(mhz))
    page.dispatch_event("#freq", "change")


def test_changes_during_a_radio_restart_pause_do_not_freeze_the_waterfall(mock_factory, open_page):
    mock = mock_factory("--restart-ms", str(RESTART_MS))
    page = open_page(mock)
    wait_for_stream(page)
    for apply_change in (lambda: change_tune(page, 2412), lambda: page.select_option("#rate", "1600000"),
                         lambda: page.select_option("#gain", "30")):
        apply_change()
        time.sleep(SETTLE_S)
        assert_analysis_advances(page)
        assert page.evaluate("window.zsdr.batches_dropped") == 0
    assert not page.errors, page.errors


def test_the_first_stream_after_connect_survives_a_restart_pause(mock_factory, open_page):
    mock = mock_factory("--restart-ms", "1200")
    page = open_page(mock)
    wait_for_stream(page)
    assert page.evaluate("window.zsdr.batches_dropped") == 0


def test_upstream_loss_is_not_client_lag(mock_factory, open_page):
    mock = mock_factory("--loss-percent", "25")
    page = open_page(mock)
    wait_for_stream(page)
    rows_before = page.evaluate("window.zsdr.rows")
    time.sleep(4)
    assert page.evaluate("window.zsdr.batches_dropped") == 0
    assert page.evaluate("window.zsdr.rows") - rows_before > 100
    assert stats(page)["loss"] > 0, "genuine loss must still show"


def test_a_change_does_not_flag_loss_or_gaps_of_a_clean_stream(mock_factory, open_page):
    mock = mock_factory()
    page = open_page(mock)
    wait_for_stream(page)
    change_tune(page, 2412)
    page.select_option("#rate", "1600000")
    time.sleep(2)
    after = stats(page)
    assert after["gaps"] == 0 and after["loss"] == 0, after


def test_an_op_while_disconnected_does_not_stall_the_next_connection(mock_factory, open_page):
    mock = mock_factory()
    page = open_page(mock)
    wait_for_stream(page)
    mock.stop()
    page.wait_for_function("document.getElementById('status-connection').textContent.includes('closed')",
                           timeout=10000)
    page.select_option("#rate", "1600000")
    change_tune(page, 2412)
    mock.start()
    page.wait_for_function("window.zsdr.stats.rate_hz === 1600000 && window.zsdr.stats.freq_hz === 2412e6 && "
                           "window.zsdr.stats.frames_analysed > 50", timeout=15000)
    assert_analysis_advances(page)
    assert_stream_clean_since_reconnect(page)


def test_a_silent_board_is_dropped_and_reconnected(mock_factory, open_page):
    mock = mock_factory("--freeze-after-s", str(FREEZE_AFTER_S))
    page = open_page(mock, init_script="window.__links = [];"
                     "setInterval(() => { const el = document.getElementById('status-connection');"
                     "if (el) window.__links.push(el.textContent); }, 100);")
    wait_for_stream(page)
    deadline = time.monotonic() + FREEZE_AFTER_S + RECOVERY_S
    while time.monotonic() < deadline and not any("closed, retrying" in link for link in page.evaluate("window.__links")):
        time.sleep(0.2)
    assert any("closed, retrying" in link for link in page.evaluate("window.__links")), "no liveness timeout"
    page.wait_for_function("document.getElementById('status-connection').textContent.includes('open')", timeout=8000)
    before = stats(page)["frames_analysed"]
    page.wait_for_function(f"window.zsdr.stats.frames_analysed > {before} + 50", timeout=8000)
    assert_stream_clean_since_reconnect(page)


def test_a_broken_core_shows_an_error(mock_factory, open_page, dist, tmp_path):
    www = tmp_path / "www"
    shutil.copytree(dist, www)
    (www / "zsdr_core.wasm").write_bytes(b"not a wasm module")
    mock = mock_factory(www=www)
    page = open_page(mock)
    page.wait_for_function("document.getElementById('status-message').textContent.length > 0", timeout=10000)
    assert "core" in page.locator("#status-message").inner_text().lower()


def test_info_failure_is_retried(mock_factory, open_page, browser):
    mock = mock_factory()
    page = browser.new_page()
    refusals = []

    def refuse_twice(route):
        if len(refusals) < 2:
            refusals.append(1)
            route.abort()
        else:
            route.continue_()

    page.route("**/info", refuse_twice)
    page.goto(mock.url + HASH)
    wait_for_stream(page, timeout_ms=30000)
    assert len(refusals) == 2
    page.close()


def test_a_lost_webgl_context_is_rebuilt(mock_factory, open_page):
    mock = mock_factory()
    page = open_page(mock)
    wait_for_stream(page)
    script = """async (id) => {
      const gl = document.getElementById(id).getContext('webgl2');
      const lose = gl.getExtension('WEBGL_lose_context');
      lose.loseContext();
      await new Promise((resolve) => setTimeout(resolve, 200));
      lose.restoreContext();
      await new Promise((resolve) => setTimeout(resolve, 1500));
      const pixel = new Uint8Array(4);
      gl.readPixels(Math.floor(gl.drawingBufferWidth / 2), gl.drawingBufferHeight - 3, 1, 1, gl.RGBA,
        gl.UNSIGNED_BYTE, pixel);
      return { lost: gl.isContextLost(), pixel: Array.from(pixel) };
    }"""
    for canvas_id in ("waterfall", "spectrum"):
        result = page.evaluate(script, canvas_id)
        assert not result["lost"], canvas_id
    assert page.evaluate("window.zsdr.rows") > 0
    waterfall_pixel = page.evaluate(script, "waterfall")["pixel"]
    assert sum(waterfall_pixel[:3]) > 0, "the waterfall stays black after the restore"
    assert not page.errors, page.errors


def test_a_new_fft_size_does_not_leak_vertex_arrays(mock_factory, open_page):
    counting = """(() => {
      window.__vaos = 0;
      const proto = WebGL2RenderingContext.prototype;
      const create = proto.createVertexArray, remove = proto.deleteVertexArray;
      proto.createVertexArray = function () { window.__vaos++; return create.call(this); };
      proto.deleteVertexArray = function (vao) { if (vao) window.__vaos--; return remove.call(this, vao); };
    })();"""
    mock = mock_factory()
    page = open_page(mock, init_script=counting)
    wait_for_stream(page)
    page.select_option("#fft", "512")
    time.sleep(0.5)
    baseline = page.evaluate("window.__vaos")
    for size in ("2048", "256", "4096", "1024"):
        page.select_option("#fft", size)
        time.sleep(0.5)
    assert page.evaluate("window.__vaos") == baseline


DRIFT_PPM = 20000          # 2 percent: the lag of 20 ppm over hours in seconds, 100 ms per 5 s
DRIFT_RUN_S = 9            # 180 ms of lag against a fixed anchor, above the 150 ms limit
STALL_MS = 2500            # above the 2 s the old worker took for a new time base
CATCH_UP_S = 6
LAG_LIMIT_MS = 150


def test_clock_drift_between_board_and_browser_is_not_lag(mock_factory, open_page):
    mock = mock_factory("--clock-ppm", str(DRIFT_PPM))
    page = open_page(mock)
    wait_for_stream(page)
    time.sleep(DRIFT_RUN_S)
    assert page.evaluate("window.zsdr.batches_dropped") == 0
    assert page.evaluate("window.zsdr.lag_ms") < LAG_LIMIT_MS
    assert not page.errors, page.errors


def test_a_stalled_browser_sheds_its_backlog_and_catches_up(mock_factory, open_page):
    mock = mock_factory()
    page = open_page(mock)
    wait_for_stream(page)
    assert page.evaluate("window.zsdr.batches_dropped") == 0
    page.evaluate(f"window.zsdr.stall_worker_ms({STALL_MS})")
    page.wait_for_function("window.zsdr.batches_dropped > 100", timeout=int(CATCH_UP_S * 1000) + STALL_MS)
    page.wait_for_function(f"window.zsdr.lag_ms < {LAG_LIMIT_MS} && window.zsdr.busy < 0.9", timeout=CATCH_UP_S * 1000)
    dropped = page.evaluate("window.zsdr.batches_dropped")
    time.sleep(1.5)
    assert page.evaluate("window.zsdr.batches_dropped") == dropped, "still dropping after the catch up"
    assert_analysis_advances(page)


def test_a_refused_tune_does_not_keep_the_stream_from_starting(mock_factory, open_page):
    mock = mock_factory("--refuse-tune")
    page = open_page(mock)
    wait_for_stream(page)
    page.wait_for_function("document.getElementById('status-message').textContent.includes('board:')", timeout=5000)
    mock.stop()
    page.wait_for_function("document.getElementById('status-connection').textContent.includes('closed')",
                           timeout=10000)
    mock.start()
    page.wait_for_function("window.zsdr.stats.frames_analysed > 0", timeout=15000)
    assert_analysis_advances(page)
    assert_stream_clean_since_reconnect(page)
    assert not page.errors, page.errors


def test_many_small_messages_arrive_as_batches_without_a_gap(mock_factory, open_page):
    # 200-sample messages at 640 kS/s: about 3200 messages/s, several per batch. The page's rate is the mock's, so
    # the mock never has to restart its stream (mock_server.py does when it falls a second behind).
    mock = mock_factory("--pkts-per-msg", "1", "--pkt-bytes", "400", "--rate", "640000")
    page = open_page(mock, hash_text="#rate=640000&fft=1024&rps=60&window=1&running=1")
    wait_for_stream(page)
    before = stats(page)["samples"]
    time.sleep(SETTLE_S)
    s = stats(page)
    if s["samples"] - before < 0.95 * 640000 * SETTLE_S:
        pytest.skip("the Python mock cannot keep pace with 3200 messages/s on this machine")
    messages, batches = page.evaluate("[window.zsdr.rx_messages, window.zsdr.rx_batches]")
    assert batches > 0 and messages > 1.5 * batches, (messages, batches)
    assert s["gaps"] == 0 and s["loss"] == 0 and s["parse_errors"] == 0 and s["frames_dropped"] == 0, s
    assert not page.errors, page.errors


BAD_EVERY = 10


def test_a_bad_message_in_a_batch_costs_only_itself(mock_factory, open_page):
    # small messages, several per batch: a bad message sits in the middle of a batch
    mock = mock_factory("--bad-every", str(BAD_EVERY), "--pkts-per-msg", "1", "--pkt-bytes", "400", "--rate", "640000")
    page = open_page(mock, hash_text="#rate=640000&fft=1024&rps=60&window=1&running=1")
    wait_for_stream(page)
    time.sleep(SETTLE_S)
    s, handled, messages, batches = page.evaluate("[JSON.parse(JSON.stringify(window.zsdr.stats)), "
                                                  "window.zsdr.messages_handled, window.zsdr.rx_messages, "
                                                  "window.zsdr.rx_batches]")
    assert messages > 1.5 * batches, (messages, batches)
    assert s["parse_errors"] == pytest.approx(handled / BAD_EVERY, rel=0.15, abs=3), (s, handled)
    # every packet of a bad message is good and the next message is not damaged: nothing is lost
    assert s["gaps"] == 0 and s["loss"] == 0 and s["frames_dropped"] == 0, s
    assert_analysis_advances(page)
    assert not page.errors, page.errors


def test_an_ack_does_not_overtake_older_data_in_a_batch(mock_factory, open_page):
    # Small messages keep several in every batch. If the ack were forwarded ahead of the batch before it, the core
    # would expect the new epoch while old data still arrives: those samples would be gated and the count would jump.
    mock = mock_factory("--pkts-per-msg", "1", "--pkt-bytes", "400", "--rate", "640000")
    page = open_page(mock, hash_text="#rate=640000&fft=1024&rps=60&window=1&running=1")
    wait_for_stream(page)
    for mhz in (2412, 2437, 2462, 2412, 2437):
        change_tune(page, mhz)
        time.sleep(0.7)
    s = stats(page)
    assert s["samples_gated"] == 0 and s["gaps"] == 0 and s["parse_errors"] == 0, s
    assert page.evaluate("window.zsdr.rx_messages") > 1.5 * page.evaluate("window.zsdr.rx_batches")


DISCARD_LIMIT_BYTES = 256 * 1024   # 0.1 s of the mock's 2.5 MB/s: the 16 MiB default would take 7 s of stall
FFT_SIZE = 1024


def test_a_stalled_dsp_worker_makes_the_rx_worker_discard_not_queue(mock_factory, open_page):
    mock = mock_factory()
    page = open_page(mock)
    wait_for_stream(page)
    page.evaluate(f"window.zsdr.set_rx_limit_bytes({DISCARD_LIMIT_BYTES})")
    page.evaluate(f"window.zsdr.stall_worker_ms({STALL_MS})")
    page.wait_for_function("window.zsdr.rx_discarded_messages > 100", timeout=int(CATCH_UP_S * 1000) + STALL_MS)
    page.wait_for_function(f"window.zsdr.lag_ms < {LAG_LIMIT_MS} && window.zsdr.busy < 0.9", timeout=CATCH_UP_S * 1000)
    time.sleep(1.2)   # the rx worker's counter reaches the page in reports up to 500 ms apart: let the last ones in
    discarded = page.evaluate("window.zsdr.rx_discarded_messages")
    time.sleep(1.5)
    assert page.evaluate("window.zsdr.rx_discarded_messages") == discarded, "still discarding after the catch up"
    # the queue between the workers never held more than the limit (a batch is added whole, below it)
    assert page.evaluate("window.zsdr.rx_peak_outstanding_bytes") <= DISCARD_LIMIT_BYTES
    assert page.evaluate("window.zsdr.rx_discarded_bytes") > 1e6
    assert_analysis_advances(page)
    # stop the stream: every message received is either handled by the core or counted as discarded
    page.click("#startstop")
    time.sleep(1.5)
    # the two sides report separately (the rx worker's figures arrive up to 500 ms late, a context still comes
    # every second), so wait for the books to agree instead of reading them once
    page.wait_for_function("window.zsdr.rx_messages === window.zsdr.rx_discarded_messages + "
                           "window.zsdr.messages_handled + window.zsdr.messages_refused", timeout=5000)
    s = stats(page)
    assert 0 <= s["samples"] - (s["frames_analysed"] + s["frames_dropped"]) * FFT_SIZE - s["samples_discarded"] < FFT_SIZE, s
    # no assertion on gaps: the packet counter has 4 bits, so a discard of a multiple of 16 packets is invisible
    assert not page.errors, page.errors
