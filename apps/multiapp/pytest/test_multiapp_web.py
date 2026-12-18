# SPDX-License-Identifier: GPL-3.0-or-later
"""Desk scenario of the web build of multiapp on the ESP32-S31-Function-CoreBoard-1 (sample.zsdr.multiapp.web.hil).

The board runs the web image (SB_CONFIG_MULTIAPP_WEB=y), is on the LAN, and its UART0 shell is on this PC. Settings:

  ZSDR_HIL_HOST      the board's address (required: without it the module is skipped)
  ZSDR_HIL_CONSOLE   the UART's device (for the tests that read uptime, heaps, threads and boot messages)
  ZSDR_HIL_STREAM_S  seconds of each stream run, default 30 (a soak: 300)
  ZSDR_VRT_UDP       a built vrt_udp (default: compiled from apps/vrt_49_2/tools/vrt_udp.c)

    ZSDR_HIL_HOST=192.168.178.151 ZSDR_HIL_CONSOLE=/dev/ttyUSB0 python3 -m pytest apps/multiapp/pytest/test_multiapp_web.py

The limits: no loss at 20 MS/s and below, at most 0.5 % at 40 and 80 MS/s (vrt_49_2's 4+4 bit mode) (doc/apps/multiapp/web-build.md). A run that
misses its limit fails; the numbers of every run go to the report (-rP)."""
import os
import sys
import time
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).parent))
import web_hil as hil  # noqa: E402

HOST = os.environ.get("ZSDR_HIL_HOST")
STREAM_S = int(os.environ.get("ZSDR_HIL_STREAM_S", "30"))
SWITCHES = 50
BACKGROUND_STREAM_S = 600
BACKGROUND_RATE_SPS = 8_000_000
CLIENT_START_LIMIT_S = 20.0
REPLACE_STREAM_S = 10
PAUSE_S = 6
PAUSE_RATE_SPS = 4_000_000
PAUSE_STREAM_S = 20

pytestmark = pytest.mark.skipif(HOST is None, reason="ZSDR_HIL_HOST (the board's address) is not set")


@pytest.fixture(scope="module")
def board():
    return hil.Board(HOST)


@pytest.fixture(scope="module")
def console():
    path = os.environ.get("ZSDR_HIL_CONSOLE")
    if not path:
        pytest.fail("ZSDR_HIL_CONSOLE (the UART's device) is not set")
    shell = hil.Console(path)
    yield shell
    shell.close()


@pytest.fixture(scope="module")
def vrt_udp(tmp_path_factory):
    prebuilt = os.environ.get("ZSDR_VRT_UDP")
    if prebuilt:
        return Path(prebuilt)
    return hil.build_vrt_udp(tmp_path_factory.mktemp("vrt_udp") / "vrt_udp")


@pytest.fixture
def clients(tmp_path):
    """Starts stream clients; every one is gone after the test, also when it failed."""
    started = []

    def start(argv):
        client = hil.Client(argv, tmp_path / f"client{len(started)}.log")
        started.append(client)
        return client

    yield start
    for client in started:
        client.finish()


@pytest.fixture(autouse=True)
def no_unplanned_reset(request):
    """No test but the forced hangs of section 7 sees the watchdog reset the board. A switch that changes the bank
    reboots the board on purpose (apps.c reboot_into), so a boot alone is no failure."""
    if request.node.get_closest_marker("resets") is not None or not os.environ.get("ZSDR_HIL_CONSOLE"):
        yield
        return
    console = request.getfixturevalue("console")
    mark = console.mark()
    yield
    text = console.text_since(mark)
    assert not hil.saw_watchdog_reset(text), f"the watchdog reset the board: {text[-400:]}"


@pytest.fixture
def idle_board(board):
    """No app runs when a test starts."""
    assert board.stop_all(), f"the board does not stop its apps: {board.apps()}, last stop reply {board.last_stop_reply}"
    return board


def start_stream(board, clients, vrt_udp, app, rate_sps=BACKGROUND_RATE_SPS, seconds=BACKGROUND_STREAM_S):
    """Open `app` and connect a client that streams from it; returns the client once the app is in use."""
    assert board.switch(app) is not None, f"{app} does not start"
    if app == hil.APP_VRT:
        client = clients(hil.vrt_client_argv(vrt_udp, HOST, rate_sps, seconds))
    else:
        client = clients(hil.web_client_argv(HOST, rate_sps, seconds))
    taken = board.wait_for(lambda apps: apps[app]["in_use"], CLIENT_START_LIMIT_S)
    assert taken is not None, f"{app} is not in use {CLIENT_START_LIMIT_S} s after its client started: {client.output()}"
    return client


# ---- 1. Fifty switches ----

def test_fifty_switches_keep_the_board_and_its_memory(idle_board, console):
    board = idle_board
    for app in (hil.APP_VRT, hil.APP_WEB, hil.APP_VRT):  # warm-up: first loads fill caches and pools
        assert board.switch(app) is not None, f"warm-up switch to {app} failed"
    before = console.snapshot()
    mark = console.mark()
    failed = []
    for index in range(SWITCHES):
        app = hil.APP_WEB if index % 2 == 0 else hil.APP_VRT
        if board.switch(app) is None:
            failed.append((index, app, board.apps()))
    after = console.snapshot()
    shell_text = console.text_since(mark)
    assert not failed, failed
    assert not hil.saw_boot(shell_text), "the board rebooted during the switches"
    assert after.uptime_ms > before.uptime_ms, f"uptime {before.uptime_ms} -> {after.uptime_ms} ms: a reset"
    assert hil.heap_losses(before, after) == {}, f"heap: {before.heap_free} -> {after.heap_free}"
    assert after.threads == before.threads, f"threads: {before.threads} -> {after.threads}"
    assert hil.error_log_lines(shell_text) == []


# ---- 2. A switch during a running stream ----

@pytest.mark.parametrize("running", [hil.APP_VRT, hil.APP_WEB])
def test_a_switch_during_a_stream_needs_force(idle_board, clients, vrt_udp, running):
    board = idle_board
    client = start_stream(board, clients, vrt_udp, running)
    user = board.apps()[running]["user"]
    assert user, "the app in use names no user"
    other = hil.OTHER_APP[running]

    status, body = board.run(other, force=False)
    assert status == 409 and user in body, (status, body)
    assert board.apps()[running]["state"] == "running" and client.alive(), "the refused switch disturbed the stream"

    status, body = board.run(other, force=True)
    assert status in (200, 202), (status, body)
    assert board.wait_for(lambda apps: hil.only_runs(apps, other), hil.SWITCH_LIMIT_S) is not None, board.apps()


# ---- 3. A client that disappears ----

@pytest.mark.parametrize("app,limit_s", [(hil.APP_VRT, hil.VRT_CLIENT_GONE_LIMIT_S),
                                         (hil.APP_WEB, hil.WEB_CLIENT_GONE_LIMIT_S)])
def test_an_app_is_free_again_after_its_client_is_killed(idle_board, clients, vrt_udp, app, limit_s):
    board = idle_board
    client = start_stream(board, clients, vrt_udp, app)
    client.vanish()
    freed_s = board.wait_for(lambda apps: not apps[app]["in_use"], limit_s + 5)
    print(f"{app}: free {freed_s} s after the client was killed (limit {limit_s} s)")
    assert freed_s is not None and freed_s <= limit_s, f"{app} still in use {limit_s} s after its client died"
    assert board.switch(hil.OTHER_APP[app], force=False) is not None, "a switch without force fails after the client left"


def test_zsdr_web_is_free_again_after_its_client_stops_reading(idle_board, clients, vrt_udp):
    board = idle_board
    client = start_stream(board, clients, vrt_udp, hil.APP_WEB, rate_sps=10_000_000)
    time.sleep(3)
    client.freeze()
    freed_s = board.wait_for(lambda apps: not apps[hil.APP_WEB]["in_use"], hil.WEB_CLIENT_STALLED_LIMIT_S + 10)
    print(f"zsdr_web: free {freed_s} s after the client stopped reading (limit {hil.WEB_CLIENT_STALLED_LIMIT_S} s)")
    assert freed_s is not None and freed_s <= hil.WEB_CLIENT_STALLED_LIMIT_S
    assert board.switch(hil.APP_VRT, force=False) is not None


def test_zsdr_web_serves_a_new_client_while_the_old_one_is_frozen(idle_board, console, clients):
    """e342af47: the close to a replaced client whose window is shut used to spin on CPU 0 (the websocket's sendmsg_all
    never looks at its deadline when poll() says ready) and hang the board. Now the new client gets the stream at
    once, the uptime keeps rising and the console shows no boot."""
    board = idle_board
    assert board.switch(hil.APP_WEB) is not None
    old = clients(hil.web_client_argv(HOST, 10_000_000, 60))
    assert board.wait_for(lambda apps: apps[hil.APP_WEB]["in_use"], CLIENT_START_LIMIT_S) is not None, old.output()
    time.sleep(2)
    before = console.snapshot()
    mark = console.mark()
    old.freeze()
    time.sleep(1)
    new = clients(hil.web_client_argv(HOST, 4_000_000, REPLACE_STREAM_S))
    new.process.wait(timeout=hil.SWITCH_LIMIT_S)
    summary = hil.parse_probe_summary(new.output())
    print(f"new client after the replace: {summary}")
    assert summary is not None, new.output()
    assert hil.web_stream_verdict(4_000_000, summary, min_delivery=0.8) == "", (summary, new.output())
    after = console.snapshot()
    shell_text = console.text_since(mark)
    assert after.uptime_ms > before.uptime_ms, f"uptime {before.uptime_ms} -> {after.uptime_ms} ms: a reset"
    assert not hil.saw_boot(shell_text), shell_text[-400:]


def test_zsdr_web_keeps_a_reader_that_pauses_for_six_seconds(idle_board, console, clients):
    """A reader that stops for less than RT_ZERO_WINDOW_MS (10 s) keeps its connection and is served on it after."""
    board = idle_board
    assert board.switch(hil.APP_WEB) is not None
    client = clients(hil.web_client_argv(HOST, PAUSE_RATE_SPS, PAUSE_STREAM_S, recv_limit_s=PAUSE_S + 10))
    assert board.wait_for(lambda apps: apps[hil.APP_WEB]["in_use"], CLIENT_START_LIMIT_S) is not None, client.output()
    time.sleep(3)
    mark = console.mark()
    client.freeze()
    time.sleep(PAUSE_S)
    still_in_use = board.apps()[hil.APP_WEB]["in_use"]
    client.thaw()
    client.process.wait(timeout=PAUSE_STREAM_S + 30)
    summary = hil.parse_probe_summary(client.output())
    print(f"paused {PAUSE_S} s: {summary}")
    assert still_in_use, "the board let go of the paused reader"
    verdict = hil.paused_stream_verdict(PAUSE_RATE_SPS, summary, PAUSE_STREAM_S, PAUSE_S)
    assert verdict == "", (verdict, client.output())
    assert "peer gone" not in console.text_since(mark)


# ---- 4. A start during a disk command ----

DISK_COPY_SOURCE = "/USB:/www/zsdr-web"
DISK_COPY_TARGET = "/USB:/www/hilcopy"
COPY_LIMIT_S = 120


def listing_sizes(console, path):
    """{name: size} of `zsdr_web ls <path>`."""
    sizes = {}
    for line in console.command(f"zsdr_web ls {path}").splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[0].isdigit():
            sizes[parts[1]] = int(parts[0])
    return sizes


@pytest.fixture
def stick_copy(console):
    """A copy of the stick's page that a disk command writes. Afterwards the command is waited out (a stop is refused
    while it runs) and the copy removed."""
    mark = console.mark()
    console.command(f"zsdr_web rm {DISK_COPY_TARGET}")
    yield
    if "zsdr_web cp" in console.text_since(mark):
        console.wait_for(r"copied \d+ bytes", mark, COPY_LIMIT_S)
    console.command(f"zsdr_web rm {DISK_COPY_TARGET}", limit_s=30)


@pytest.mark.parametrize("running", [hil.APP_VRT, None])
def test_a_start_during_a_disk_command_is_refused_with_its_text(idle_board, console, stick_copy, running):
    board = idle_board
    if running:
        assert board.switch(running) is not None
    wanted = hil.APP_WEB if running == hil.APP_VRT else hil.APP_VRT
    source_sizes = listing_sizes(console, DISK_COPY_SOURCE)
    assert source_sizes, f"no page in {DISK_COPY_SOURCE}: is the stick in?"
    mark = console.mark()
    console.send(f"zsdr_web cp {DISK_COPY_SOURCE} {DISK_COPY_TARGET}")
    time.sleep(1.0)
    assert "copied" not in console.text_since(mark), "the copy ended before the start was requested"

    status, body = board.run(wanted, force=True)
    refused_text = body if status == 409 else None
    if status in (200, 202):
        board.wait_for(lambda apps: bool(apps[wanted]["error"]) or apps[wanted]["state"] == "running", 20)
        refused_text = board.apps()[wanted]["error"]
    # The request is refused at once (409) while the disk command holds the gate, with an app running or not (the
    # text then names "the running app" although none runs); a start that was queued before the command is refused by
    # the disk gate with the app's error text instead.
    expected_texts = (hil.RUNNING_APP_BUSY_TEXT, hil.DISK_GATE_TEXT)
    assert refused_text and any(text in refused_text for text in expected_texts), (status, body, board.apps())
    assert board.apps()[wanted]["state"] != "running"

    finished = console.wait_for(r"copied \d+ bytes: 0", mark, COPY_LIMIT_S)
    assert finished is not None, console.text_since(mark)
    assert not hil.saw_boot(console.text_since(mark)), "the board rebooted during the copy"
    assert listing_sizes(console, DISK_COPY_TARGET) == source_sizes, "the copy differs from its source"
    if running:
        assert board.apps()[running]["state"] == "running", "the refused start disturbed the running app"
    assert board.switch(wanted) is not None, "the start works after the disk command"


def test_zsdr_web_is_starting_before_it_is_running_in_a_switch(idle_board):
    """The state shows "starting" from the moment the start is queued. Only a switch keeps it visible: the stop of
    the other app comes first (about 90 ms); an app started on an idle board is running within one poll, and a switch
    to vrt_49_2 as well (measured, no `starting` seen)."""
    board = idle_board
    assert board.switch(hil.APP_VRT) is not None
    poller = hil.StatePoller(board, hil.APP_WEB)
    poller.start()
    status, body = board.run(hil.APP_WEB, force=True)
    assert status in (200, 202), (status, body)
    assert board.wait_for(lambda apps: hil.only_runs(apps, hil.APP_WEB), hil.SWITCH_LIMIT_S) is not None
    seen = poller.finish()
    print(f"states seen {seen}")
    assert hil.state_order_is_starting_then_running(seen), seen


# ---- 5. The streams ----

@pytest.mark.parametrize("rate_sps", [4_000_000, 10_000_000, 20_000_000])
def test_zsdr_web_stream_is_lossless(idle_board, clients, rate_sps):
    assert idle_board.switch(hil.APP_WEB) is not None
    client = clients(hil.web_client_argv(HOST, rate_sps, STREAM_S))
    client.process.wait(timeout=STREAM_S + 60)
    summary = hil.parse_probe_summary(client.output())
    assert summary is not None, client.output()
    print(f"zsdr_web {rate_sps / 1e6:.0f} MS/s {STREAM_S} s: {summary}")
    assert hil.web_stream_verdict(rate_sps, summary) == "", (hil.web_stream_verdict(rate_sps, summary), client.output())


WEB_RX80_RATE_SPS = 80_000_000
WEB_RX80_STARTS = 5
WEB_RX80_STREAM_S = 10


def test_zsdr_web_80_mss_starts_again_after_each_stop_and_switch(idle_board, console, clients):
    """The 80 MS/s 4+4 bit start of zsdr-web (the edge search and the verify, whose bursts own the kept region of TCM
    group 3, run from the extension's PSRAM stacks) is made again and again, between switches to vrt_49_2 and back:
    each run within the 40 MS/s loss limit of the web stream, and no heap lost."""
    assert idle_board.switch(hil.APP_WEB) is not None
    before = console.snapshot()
    mark = console.mark()
    for start in range(WEB_RX80_STARTS):
        client = clients(hil.web_client_argv(HOST, WEB_RX80_RATE_SPS, WEB_RX80_STREAM_S))
        client.process.wait(timeout=WEB_RX80_STREAM_S + 60)
        summary = hil.parse_probe_summary(client.output())
        assert summary is not None, (start, client.output())
        print(f"zsdr_web 80 MS/s start {start}: {summary}")
        assert hil.web_stream_verdict(WEB_RX80_RATE_SPS, summary, min_delivery=hil.WEB_RX80_MIN_DELIVERY) == "", (
            start, client.output())
        if start % 2 == 0:
            assert idle_board.switch(hil.APP_VRT) is not None
            assert idle_board.switch(hil.APP_WEB) is not None
    after = console.snapshot()
    shell_text = console.text_since(mark)
    assert not hil.saw_boot(shell_text), "the board rebooted during the starts"
    assert hil.heap_losses(before, after) == {}, f"heap: {before.heap_free} -> {after.heap_free}"
    assert hil.error_log_lines(shell_text) == []


@pytest.mark.parametrize("page_loads", [False, True], ids=["alone", "with_page_loads"])
@pytest.mark.parametrize("rate_sps", [8_000_000, 20_000_000, 40_000_000, 80_000_000])
def test_vrt_stream_stays_within_its_loss_limit(idle_board, console, clients, vrt_udp, rate_sps, page_loads):
    """Also while a browser fetches the page again and again (the web server's thread shares the CPU with the stream)."""
    assert idle_board.switch(hil.APP_VRT) is not None
    loader = None
    if page_loads:
        sizes = listing_sizes(console, DISK_COPY_SOURCE)
        assert sizes, f"no page in {DISK_COPY_SOURCE}: is the stick in?"
        loader = hil.PageLoader(idle_board, sizes)
        loader.start()
    client = clients(hil.vrt_client_argv(vrt_udp, HOST, rate_sps, STREAM_S))
    try:
        client.process.wait(timeout=STREAM_S + 60)
    finally:
        if loader:
            files_done, problems = loader.finish()
    if loader:
        print(f"page loads during the stream: {files_done} files whole, problems {problems}")
        assert not problems, problems
        assert files_done > 0, "the page did not load during the stream"
    summary = hil.parse_vrt_udp_summary(client.output())
    assert summary is not None, client.output()
    print(f"vrt_49_2 {rate_sps / 1e6:.0f} MS/s {STREAM_S} s: {summary} lost {hil.lost_fraction(summary) * 100:.5f} %")
    assert hil.vrt_loss_verdict(rate_sps, summary) == "", client.output()


VRT_RX80_RATE_SPS = 80_000_000
VRT_RX80_STARTS = 5
VRT_RX80_STREAM_S = 10


def test_vrt_80_mss_starts_again_after_each_stop_and_switch(idle_board, console, clients, vrt_udp):
    """The 80 MS/s start (the edge search and the verify, whose bursts own the kept region of TCM group 3) is made
    again and again, between switches to zsdr-web and back: each run within the 40 MS/s loss limit, and no heap lost."""
    assert idle_board.switch(hil.APP_VRT) is not None
    before = console.snapshot()
    mark = console.mark()
    for start in range(VRT_RX80_STARTS):
        client = clients(hil.vrt_client_argv(vrt_udp, HOST, VRT_RX80_RATE_SPS, VRT_RX80_STREAM_S))
        client.process.wait(timeout=VRT_RX80_STREAM_S + 60)
        summary = hil.parse_vrt_udp_summary(client.output())
        assert summary is not None, (start, client.output())
        print(f"vrt_49_2 80 MS/s start {start}: {summary} lost {hil.lost_fraction(summary) * 100:.5f} %")
        assert hil.vrt_loss_verdict(VRT_RX80_RATE_SPS, summary) == "", (start, client.output())
        if start % 2 == 0:
            assert idle_board.switch(hil.APP_WEB) is not None
            assert idle_board.switch(hil.APP_VRT) is not None
    after = console.snapshot()
    shell_text = console.text_since(mark)
    assert not hil.saw_boot(shell_text), "the board rebooted during the starts"
    assert hil.heap_losses(before, after) == {}, f"heap: {before.heap_free} -> {after.heap_free}"
    assert hil.error_log_lines(shell_text) == []


# ---- 6. The page and the disk ----

PAGE_DOWNLOAD_LIMIT_S = 120


def test_the_zsdr_web_page_downloads_whole_from_the_stick(idle_board, console):
    """Every file of the page that the stick serves (the wasm of 7.4 MB among them) arrives complete, and the
    watchdog stays quiet (the autouse fixture) while the server's thread sends them."""
    sizes = listing_sizes(console, DISK_COPY_SOURCE)
    assert sizes, f"no page in {DISK_COPY_SOURCE}: is the stick in?"
    for name, size in sorted(sizes.items(), key=lambda item: item[1]):
        start = time.monotonic()
        status, body = idle_board.download(f"/zsdr-web/{name}", PAGE_DOWNLOAD_LIMIT_S)
        print(f"{name}: {size} bytes, status {status}, got {len(body)} in {time.monotonic() - start:.1f} s")
        assert (status, len(body)) == (200, size), (name, status, len(body), size)


# ---- 7. The watchdog resets a board that hangs (needs the test image: SB_CONFIG_MULTIAPP_WEB_TEST=y) ----

@pytest.fixture
def wdt_hook(console):
    if "wdt_test" not in console.command("multiapp"):
        pytest.skip("this image has no `multiapp wdt_test` (build with SB_CONFIG_MULTIAPP_WEB_TEST=y)")


def forced_hang(board, console, channel, trigger):
    """Hang `channel` with trigger(); the console must report the watchdog reset of that channel within its timeout
    and a boot, and the board then serves again with no app running."""
    limit_s = hil.WDT_TIMEOUT_S[channel] + hil.WDT_BOOT_S
    mark = console.mark()
    start = time.monotonic()
    trigger()
    text = console.wait_for(r"the previous boot ended in a watchdog reset: channel \w+", mark, limit_s + 60)
    elapsed = time.monotonic() - start
    assert text is not None, console.text_since(mark)[-600:]
    print(f"watchdog {channel}: report after {elapsed:.1f} s (timeout {hil.WDT_TIMEOUT_S[channel]} s)")
    assert hil.parse_watchdog_report(text)[0] == channel, text[-600:]
    assert "reset cause" in text
    assert elapsed <= limit_s, f"{elapsed:.1f} s > {limit_s} s"
    assert board.wait_for(lambda apps: bool(apps), 60) is not None, "the board does not serve after the reset"
    assert board.serves()
    assert all(entry["state"] == "stopped" for entry in board.apps().values()), board.apps()


@pytest.mark.resets
def test_a_thread_that_spins_on_cpu0_resets_the_board(wdt_hook, idle_board, console):
    assert idle_board.switch(hil.APP_WEB) is not None
    forced_hang(idle_board, console, "cpu0", lambda: console.send("multiapp wdt_test cpu0"))


@pytest.mark.resets
def test_a_worker_that_hangs_resets_the_board(wdt_hook, idle_board, console):
    forced_hang(idle_board, console, "worker", lambda: console.send("multiapp wdt_test worker"))


@pytest.mark.resets
def test_an_http_server_thread_that_hangs_resets_the_board(wdt_hook, idle_board, console):
    def trigger():
        idle_board.request("/wdt_test/http", timeout_s=2.0)

    forced_hang(idle_board, console, "http", trigger)


@pytest.mark.resets
def test_a_tick_that_stops_feeding_the_hardware_watchdog_resets_the_board(wdt_hook, idle_board, console):
    forced_hang(idle_board, console, "tick", lambda: console.send("multiapp wdt_test tick"))
