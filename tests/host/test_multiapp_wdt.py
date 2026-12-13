# SPDX-License-Identifier: GPL-3.0-or-later
"""The web build's watchdog (apps/multiapp/src/watchdog.c, doc/apps/multiapp/web-build.md "Watchdog"): the part that
needs no Zephyr (src/wdtcore.h) is compiled and run, and the Kconfig defaults are held to its rule; the watchdog
exists in the web image only."""

import re
import shutil
import subprocess
import textwrap

import pytest

from conftest import REPO

APP = REPO / "apps/multiapp"
SRC = APP / "src"

PROGRAM = textwrap.dedent("""\
    #include <stdio.h>
    #include <string.h>
    #include "wdtcore.h"

    int main(void)
    {
        char line[256];

        while (fgets(line, sizeof(line), stdin) != NULL) {
            line[strcspn(line, "\\n")] = '\\0';
            printf("%d\\n", wdtcore_reply_ok(line, strlen(line)));
        }
        printf("request %zu\\n", sizeof(WDTCORE_REQUEST) - 1);
        return 0;
    }
""")


@pytest.fixture(scope="module")
def reply_ok(tmp_path_factory):
    cc = shutil.which("cc") or shutil.which("gcc")
    if cc is None:
        pytest.skip("no C compiler")
    work = tmp_path_factory.mktemp("wdtcore")
    (work / "driver.c").write_text(PROGRAM)
    subprocess.run([cc, "-O1", "-Wall", "-Werror", "-I", str(SRC), "-o", str(work / "driver"), str(work / "driver.c")],
                   check=True)

    def run(lines):
        out = subprocess.run([str(work / "driver")], input="\n".join(lines) + "\n", text=True, capture_output=True,
                             check=True).stdout.split("\n")
        return [line == "1" for line in out[:len(lines)]]

    return run


def test_only_a_200_status_line_is_an_answer(reply_ok):
    answers = reply_ok(["HTTP/1.1 200 OK", "HTTP/1.1 200", "HTTP/1.1 404 Not Found", "HTTP/1.1 500", "HTTP/1.1 20",
                        "garbage", "http/1.1 200 OK"])
    assert answers == [True, True, False, False, False, False, False]


def test_an_empty_reply_is_no_answer(reply_ok):
    assert reply_ok([""]) == [False]


def kconfig_default(symbol):
    text = (APP / "Kconfig").read_text()
    block = re.search(rf"config {symbol}\n(.*?)(?=\n(?:config|endif|if) )", text, re.S)
    assert block, symbol
    return int(re.search(r"default (\d+)", block.group(1)).group(1))


def macro(name):
    text = (SRC / "wdtcore.h").read_text()
    return int(re.search(rf"#define {name} (\d+)", text).group(1))


def watchdog_constant(name):
    return int(re.search(rf"#define {name}\s+(\d+)", (SRC / "watchdog.c").read_text()).group(1))


def test_each_channel_keeps_its_margin_of_feeds():
    feeds = macro("WDTCORE_FEEDS_PER_TIMEOUT")
    probe_round = watchdog_constant("PROBE_PERIOD_MS") + watchdog_constant("PROBE_WAIT_MS")
    assert kconfig_default("MULTIAPP_WDT_CPU0_MS") >= feeds * watchdog_constant("CPU0_FEED_MS")
    assert kconfig_default("MULTIAPP_WDT_HTTP_MS") >= feeds * probe_round
    assert watchdog_constant("TICK_MS") >= feeds * watchdog_constant("TICK_FEED_MS")


def test_the_worker_timeout_outlasts_the_hooks_a_failed_stop_and_the_start():
    stop = kconfig_default("MULTIAPP_STOP_TIMEOUT_MS")
    legal_switch = macro("WDTCORE_STOP_HOOKS_MS") + 2 * stop + macro("WDTCORE_LOAD_START_MS")
    assert kconfig_default("MULTIAPP_WDT_WORKER_MS") >= legal_switch


def test_a_download_of_the_page_fits_in_the_http_timeout_at_a_slow_modem_rate():
    wasm_bytes = 7_400_000
    assert kconfig_default("MULTIAPP_WDT_HTTP_MS") >= 180000
    assert wasm_bytes / 40_000 > 180, "a 40 kB/s client takes longer than the timeout: only progress feeds"


def test_the_hardware_watchdog_is_the_watchdogs_own_not_the_task_watchdogs_fallback():
    conf = (APP / "web.conf").read_text()
    assert re.search(r"^CONFIG_TASK_WDT_HW_FALLBACK=n", conf, re.M)
    assert int(re.search(r"^CONFIG_TASK_WDT_CHANNELS=(\d+)", conf, re.M).group(1)) >= 4, "three channels and a spare"
    assert watchdog_constant("TICK_MS") > kconfig_default("MULTIAPP_WDT_CPU0_MS")


def test_the_server_progress_is_counted_at_the_two_send_functions():
    cmake = (APP / "CMakeLists.txt").read_text()
    code = (SRC / "watchdog.c").read_text()
    for name in ("http_server_sendall", "http_server_sendall_iov"):
        assert f"-Wl,--wrap={name}" in cmake
        assert f"__wrap_{name}(" in code


def test_the_feeders_run_above_the_lowest_priority_of_the_shell():
    code = (SRC / "watchdog.c").read_text()
    assert "#define FEEDER_PRIO (K_LOWEST_APPLICATION_THREAD_PRIO - 1)" in code
    assert code.count("FEEDER_PRIO, 0, K_NO_WAIT") == 2


def test_a_reboot_retires_the_workers_channel():
    apps = (SRC / "apps.c").read_text()
    assert re.search(r"jobs_close\(&jobs\);\n\t}\n\tmultiapp_wdt_worker_retire\(\);", apps)


def test_a_stage_wait_is_cut_to_half_of_the_workers_timeout(tmp_path):
    cc = shutil.which("cc") or shutil.which("gcc")
    if cc is None:
        pytest.skip("no C compiler")
    (tmp_path / "t.c").write_text(
        '#include <stdio.h>\n#include "wdtcore.h"\n'
        'int main(void) { printf("%u %u %u\\n", wdtcore_cap_wait(2000, 90000), wdtcore_cap_wait(120000, 90000),'
        ' wdtcore_cap_wait(45000, 90000)); return 0; }\n')
    subprocess.run([cc, "-Wall", "-Werror", "-I", str(SRC), "-o", str(tmp_path / "t"), str(tmp_path / "t.c")], check=True)
    out = subprocess.run([str(tmp_path / "t")], capture_output=True, text=True, check=True).stdout
    assert out.split() == ["2000", "45000", "45000"]


def test_the_watchdog_is_the_web_builds_alone():
    kconfig = (APP / "Kconfig").read_text()
    block = re.search(r"config MULTIAPP_WEB_WATCHDOG\n(.*?)\nif MULTIAPP_WEB_WATCHDOG", kconfig, re.S).group(1)
    assert "depends on MULTIAPP_WEB\n" in block
    cmake = (APP / "CMakeLists.txt").read_text()
    assert cmake.count("src/watchdog.c") == 1
    assert "if(CONFIG_MULTIAPP_WEB_WATCHDOG)\n  target_sources(app PRIVATE src/watchdog.c)" in cmake
    for conf in APP.rglob("*.conf"):
        if conf.name != "web.conf":
            assert "MULTIAPP_WEB_WATCHDOG" not in conf.read_text(), conf


def test_the_test_hook_is_in_test_images_only():
    apps = (SRC / "apps.c").read_text()
    assert "#if defined(CONFIG_MULTIAPP_WEB_WATCHDOG) && defined(CONFIG_MULTIAPP_WEB_TEST)\n\tSHELL_CMD_ARG(wdt_test" in apps
    assert "#if defined(CONFIG_MULTIAPP_WEB_TEST)\n\nK_THREAD_STACK_DEFINE(spin_stack" in (SRC / "watchdog.c").read_text()
    web = (APP / "src/web.c").read_text()
    assert "#if defined(CONFIG_MULTIAPP_WEB_TEST)\n/* GET /wdt_test/http" in web
