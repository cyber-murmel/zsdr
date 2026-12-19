# SPDX-License-Identifier: GPL-3.0-or-later
"""apps/zsdr-web/src/app.c: the app without its HTTP service. Its stop runs the logic of the three parts in a fixed
order and reports the first error; its info is copied or refused. app.c is compiled with gcc against stubs of the
parts (radio, stream, ring, ctl) and of the Zephyr headers, and the order of the calls is read from a trace."""

import shutil
import subprocess
import textwrap

import pytest

from conftest import REPO

pytestmark = pytest.mark.skipif(shutil.which("gcc") is None, reason="needs gcc")

STUBS = {
    "zephyr/app_version.h": '#define APP_VERSION_STRING "9.9"\n',
    "zephyr/kernel.h": "",
    "zephyr/logging/log.h": "#define LOG_MODULE_DECLARE(x)\n#define LOG_ERR(...) ((void)0)\n",
    "ctl.h": "#include <stddef.h>\nint ctl_info(char *b, size_t n, const char *board, const char *ver, int gain, int lsb);\n",
    "radio.h": "#include <stdbool.h>\nint radio_init(void);\nint radio_stop(void);\nint radio_gain_max(void);\n"
               "int radio_lsb_window(bool agc_gain);\n",
    "ring.h": "int ring_stop(void);\n",
    "stream.h": "#include <stdbool.h>\n#include <stddef.h>\nint stream_accept(int fd);\n"
                "bool stream_in_use(char *who, size_t size);\nint stream_stop(void);\n",
}

PROGRAM = textwrap.dedent("""\
    #include <errno.h>
    #include <stdio.h>
    #include <string.h>
    #include "app.h"
    #include "ctl.h"
    #include "radio.h"
    #include "ring.h"
    #include "stream.h"

    static char trace[64];
    static int fail_stream, fail_radio, fail_ring, radio_up_result;

    int ctl_info(char *b, size_t n, const char *board, const char *ver, int gain, int lsb)
    { return snprintf(b, n, "{\\"b\\":\\"%s\\",\\"v\\":\\"%s\\",\\"g\\":%d,\\"l\\":%d}", board, ver, gain, lsb); }
    int radio_init(void) { return radio_up_result; }
    int radio_gain_max(void) { return 7; }
    int radio_lsb_window(bool agc_gain) { return agc_gain ? 3 : 1; }
    int radio_stop(void) { strcat(trace, "r"); return fail_radio; }
    int stream_stop(void) { strcat(trace, "s"); return fail_stream; }
    int ring_stop(void) { strcat(trace, "g"); return fail_ring; }
    int stream_accept(int fd) { return fd == 5 ? 0 : -ESHUTDOWN; }
    bool stream_in_use(char *w, size_t n) { snprintf(w, n, "10.0.0.1"); return true; }

    int main(void)
    {
        char buf[128], small[4];
        printf("start %d\\n", zsdr_web_start());
        int len = zsdr_web_info(buf, sizeof(buf));
        printf("info %d %s\\n", len, buf);
        printf("small %d\\n", zsdr_web_info(small, sizeof(small)));
        printf("accept %d %d\\n", zsdr_web_accept(5), zsdr_web_accept(6));
        printf("use %d %s\\n", zsdr_web_in_use(buf, sizeof(buf)), buf);
        printf("stop %d %s\\n", zsdr_web_stop(), trace);
        trace[0] = 0; fail_stream = -EBUSY; fail_radio = -ETIMEDOUT;
        printf("stop %d %s\\n", zsdr_web_stop(), trace);
        trace[0] = 0; fail_stream = 0; fail_radio = 0; fail_ring = -EBUSY;
        printf("stop %d %s\\n", zsdr_web_stop(), trace);
        trace[0] = 0; fail_ring = 0; fail_radio = -ETIMEDOUT;
        printf("stop %d %s\\n", zsdr_web_stop(), trace);
        return 0;
    }
""")


@pytest.fixture(scope="module")
def lines(tmp_path_factory):
    work = tmp_path_factory.mktemp("zsdr_web_app")
    for name, text in STUBS.items():
        path = work / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
    # app.c copied next to the stubs: its quoted includes then find the stubs, not the real headers
    shutil.copy(REPO / "apps/zsdr-web/src/app.c", work / "app.c")
    shutil.copy(REPO / "apps/zsdr-web/src/app.h", work / "app.h")
    (work / "t.c").write_text(PROGRAM)
    exe = work / "t"
    subprocess.run(["gcc", "-Wall", "-Werror", "-I", str(work), str(work / "t.c"), str(work / "app.c"),
                    "-o", str(exe)], check=True)
    return subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout.splitlines()


def test_start_builds_the_info_json_with_the_board_and_version(lines):
    assert lines[0] == "start 0"
    assert lines[1].startswith("info ") and '"b":"ESP32-S31 CoreBoard","v":"9.9","g":7,"l":3' in lines[1]


def test_info_into_a_small_buffer_is_refused(lines):
    assert lines[2] == "small -28"


def test_accept_and_in_use_pass_through(lines):
    assert lines[3] == "accept 0 -108"
    assert lines[4] == "use 1 10.0.0.1"


def test_stop_ends_the_stream_before_the_radio_and_the_radio_before_the_ring(lines):
    assert lines[5] == "stop 0 srg"


def test_a_failed_part_does_not_keep_the_others_from_stopping(lines):
    assert lines[6] == "stop -16 srg"   # the stream's error comes first
    assert lines[7] == "stop -16 srg"    # the ring's alone
    assert lines[8] == "stop -110 srg"   # the radio's alone
