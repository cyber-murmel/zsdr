# SPDX-License-Identifier: GPL-3.0-or-later
"""The parsers and limits of the desk scenario of the web build (apps/multiapp/pytest/web_hil.py), without a board."""
import importlib.util
import json
import time
from pathlib import Path

MODULE = Path(__file__).parents[2] / "apps/multiapp/pytest/web_hil.py"
spec = importlib.util.spec_from_file_location("web_hil", MODULE)
hil = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hil)

INFO = """\x1b[1;32muart:~$ \x1b[mmultiapp info\r
host 0.4.0 (g1), build 2bfb4c10
uptime 107149 ms
heap module_heap: free 6988 largest 6974 used 9300 peak 9300
heap kernel: free 2688 largest 2667 used 332 peak 2212
area: owner none, app none
"""
THREADS = """Threads:
 0x2f0607f8 ws_radio  
\toptions: 0x0, priority: 2
 0x2f0449e0 idle 01   
\tstate: pending
"""
VRT_SUMMARY = ("vrt_udp: 3335083 packets, 2401259760 samples; lost on the network: 0 packets / 0 samples; "
               "dropped by the board: 25 packets / 57960 samples; restarts: 0")
PROBE_SUMMARY = ("msgs 6 bytes 24912 rate 20.000 MS/s gaps 0 lossflags 2 ctx 66 avg msg 4152 B packets 18 "
                 "gapat [] lossat [[1, 0.5]]")


def test_parse_info_reads_uptime_and_every_heap():
    snapshot = hil.parse_info(hil.strip_ansi(INFO))
    assert snapshot.uptime_ms == 107149
    assert snapshot.heap_free == {"module_heap": 6988, "kernel": 2688}


def test_parse_info_of_a_broken_listing_is_none():
    assert hil.parse_info("uptime 5 ms\n") is None
    assert hil.parse_info("heap kernel: free 5 largest 3\n") is None


def test_thread_names_keep_a_name_with_a_space():
    assert hil.parse_thread_names(THREADS) == ["idle 01", "ws_radio"]


def test_boot_banner_is_seen():
    assert hil.saw_boot("rst:0xc (SW_CPU_RESET),boot:0x58")
    assert not hil.saw_boot("[00:00:01.000,000] <inf> vrt: subscriber 1.2.3.4")


def test_heap_losses_name_the_heap_and_the_bytes():
    before = hil.Snapshot(1, {"kernel": 2688, "psram_ext": 100})
    after = hil.Snapshot(2, {"kernel": 2652, "psram_ext": 120})
    assert hil.heap_losses(before, after) == {"kernel": 36}


def test_vrt_summary_and_loss_fraction():
    summary = hil.parse_vrt_udp_summary(VRT_SUMMARY)
    assert summary["board_dropped_samples"] == 57960
    assert abs(hil.lost_fraction(summary) - 57960 / (2401259760 + 57960)) < 1e-12


def test_loss_limits_by_rate():
    summary = hil.parse_vrt_udp_summary(VRT_SUMMARY)
    assert hil.vrt_loss_verdict(20_000_000, summary) != ""
    assert hil.vrt_loss_verdict(40_000_000, summary) == ""
    assert hil.vrt_loss_verdict(80_000_000, summary) == "", "80 MS/s has the 40 MS/s limit"
    summary["board_dropped_samples"] = 20_000_000
    assert hil.vrt_loss_verdict(40_000_000, summary) != ""
    assert hil.vrt_loss_verdict(80_000_000, summary) != ""


def test_a_run_without_samples_fails():
    summary = hil.parse_vrt_udp_summary(VRT_SUMMARY)
    summary["samples"] = 0
    summary["board_dropped_samples"] = 0
    assert "no samples" in hil.vrt_loss_verdict(80_000_000, summary)


def test_web_stream_verdict_at_80_mss_needs_the_delivery_of_one_byte_samples():
    clean = hil.parse_probe_summary(PROBE_SUMMARY.replace("rate 20.000", "rate 79.900").replace("lossflags 2", "lossflags 0"))
    assert hil.web_stream_verdict(80_000_000, clean, min_delivery=hil.WEB_RX80_MIN_DELIVERY) == ""
    slow = hil.parse_probe_summary(PROBE_SUMMARY.replace("rate 20.000", "rate 78.000").replace("lossflags 2", "lossflags 0"))
    assert "delivered" in hil.web_stream_verdict(80_000_000, slow, min_delivery=hil.WEB_RX80_MIN_DELIVERY)


def test_ws_probe_counts_a_byte_a_sample_at_80_mss():
    probe_spec = importlib.util.spec_from_file_location("ws_probe", hil.WS_PROBE)
    ws_probe = importlib.util.module_from_spec(probe_spec)
    probe_spec.loader.exec_module(ws_probe)
    assert ws_probe.bytes_per_sample(80_000_000) == 1
    assert ws_probe.bytes_per_sample(40_000_000) == 2


def test_web_stream_verdict_counts_flags_and_delivery():
    summary = hil.parse_probe_summary(PROBE_SUMMARY)
    assert summary["lossflags"] == 2
    assert "2 loss flags" in hil.web_stream_verdict(20_000_000, summary), "2 of 18 packets"
    within = dict(summary, packets=20_000, lossflags=10)
    assert hil.web_stream_verdict(20_000_000, within) == "", "0.05 % is the limit"
    assert "11 loss flags" in hil.web_stream_verdict(20_000_000, dict(within, lossflags=11))
    assert "1 gaps" in hil.web_stream_verdict(20_000_000, dict(within, gaps=1)), "no gap is allowed"
    clean = dict(summary, lossflags=0)
    assert hil.web_stream_verdict(20_000_000, clean) == ""
    assert "delivered" in hil.web_stream_verdict(40_000_000, clean)


def test_state_order_needs_starting_first():
    assert hil.state_order_is_starting_then_running(["stopped", "starting", "running"])
    assert not hil.state_order_is_starting_then_running(["stopped", "running"])


def test_only_runs_ignores_stopped_and_failed_apps():
    apps = {"a": {"state": "running"}, "b": {"state": "failed"}, "c": {"state": "stopped"}}
    assert hil.only_runs(apps, "a")
    apps["b"]["state"] = "starting"
    assert not hil.only_runs(apps, "a")


def test_app_states_reads_the_apps_body():
    body = json.dumps({"apps": [{"name": "x", "state": "running"}]})
    assert hil.app_states(body) == {"x": "running"}


def test_error_lines_leave_out_the_missing_app_file():
    text = "[00:01:55.253,000] <err> fs: file open error (-2)\n[00:01:56.000,000] <err> vrt: stop failed (-16)\n"
    assert hil.error_log_lines(text) == ["[00:01:56.000,000] <err> vrt: stop failed (-16)"]


WATCHDOG_BOOT = """multiapp 0.4.0 (g1)
multiapp: reset cause 0x2 software
multiapp: the previous boot ended in a watchdog reset: channel http not fed for 180000 ms, at uptime 91234 ms
"""


def test_the_boots_watchdog_report_names_the_channel_and_its_timeout():
    assert hil.parse_watchdog_report(WATCHDOG_BOOT) == ("http", 180000)
    assert hil.parse_watchdog_report("multiapp 0.4.0 (g1)\nmultiapp: reset cause 0x1 power-on\n") is None


def test_the_watchdogs_own_message_counts_as_a_watchdog_reset():
    assert hil.saw_watchdog_reset("multiapp: watchdog: channel cpu0 not fed for 10000 ms, resetting")
    assert hil.saw_watchdog_reset(WATCHDOG_BOOT)
    assert hil.saw_watchdog_reset("multiapp: the previous boot ended in a hardware watchdog reset (the tick ...)")
    assert not hil.saw_watchdog_reset("uart:~$ multiapp info")


def test_the_forced_hang_limits_are_the_kconfig_timeouts():
    kconfig = (MODULE.parents[1] / "Kconfig").read_text()
    for channel, symbol in (("cpu0", "MULTIAPP_WDT_CPU0_MS"), ("http", "MULTIAPP_WDT_HTTP_MS"),
                            ("worker", "MULTIAPP_WDT_WORKER_MS")):
        block = kconfig.split(f"config {symbol}\n")[1]
        default_ms = int(block.split("default ", 1)[1].split()[0])
        assert hil.WDT_TIMEOUT_S[channel] * 1000 == default_ms, channel


def test_a_probe_that_went_on_after_its_pause_passes_and_one_that_ended_at_it_fails():
    # 20 s probe, 6 s pause, 4 MS/s: going on averages about 3 MS/s, ending at the pause about 0.5
    assert hil.paused_stream_verdict(4_000_000, {"msps": 3.0}, 20, 6) == ""
    assert "pause" in hil.paused_stream_verdict(4_000_000, {"msps": 0.5}, 20, 6)
    assert "ended" in hil.paused_stream_verdict(4_000_000, None, 20, 6)


def test_the_web_client_argument_for_the_silence_it_accepts_is_optional():
    assert hil.web_client_argv("h", 4e6, 10)[-2:] == ["10", "4000000"]
    assert hil.web_client_argv("h", 4e6, 10, recv_limit_s=16)[-1] == "16"


class FakeBoard:
    """download() of a board that serves every file whole except those named in `broken`."""

    def __init__(self, sizes, broken=()):
        self.sizes, self.broken, self.asked = sizes, set(broken), []

    def download(self, path, limit_s, stop=None):
        name = path.rsplit("/", 1)[1]
        self.asked.append(name)
        if name in self.broken:
            return 200, b"x"
        return 200, b"x" * self.sizes[name]


def run_loader(board, sizes, rounds):
    loader = hil.PageLoader(board, sizes)
    loader.start()
    while len(board.asked) < rounds * len(sizes):
        time.sleep(0.01)
    return loader.finish()


def test_the_page_loader_counts_whole_files_and_names_the_short_ones():
    sizes = {"a": 3, "b": 5}
    done, problems = run_loader(FakeBoard(sizes, broken=["b"]), sizes, 2)
    assert done >= 2 and {problem[0] for problem in problems} == {"b"}
    assert problems[0] == ("b", 200, 1, 5)


def test_the_page_loader_does_not_count_a_file_that_the_stop_cut_off():
    sizes = {"a": 3}
    board = FakeBoard(sizes)
    loader = hil.PageLoader(board, sizes)
    loader._stop.set()
    loader.start()
    assert loader.finish() == (0, [])


def test_the_gzip_only_page_is_served_under_the_plain_names():
    listing = {"index.html.gz": 900, "zsdr_qt.wasm.gz": 7_420_000, "readme.txt": 5}
    assert hil.served_files(listing) == {"index.html": 900, "zsdr_qt.wasm": 7_420_000, "readme.txt": 5}
