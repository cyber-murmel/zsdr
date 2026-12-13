# SPDX-License-Identifier: GPL-3.0-or-later
"""The stop of zsdr_web before its main() has run to its end (apps/zsdr-web/src/ext_main.c with the gate of
apps/multiapp/include/multiapp/main_gate.h) compiled with gcc. The host queues a stop that is asked for while the app is
"starting" right behind the start, so the stop hook can run before main() has started the app and registered its web
callbacks. The stop must wait for main(), bounded, and only then take things down; the order of the calls is read
(s start, R register, U unregister, S stop)."""

import re
import shutil
import subprocess
import textwrap

import pytest

from conftest import REPO

pytestmark = pytest.mark.skipif(shutil.which("gcc") is None, reason="needs gcc")

GATE = REPO / "apps/multiapp/include/multiapp/main_gate.h"
EXT_MAIN = REPO / "apps/zsdr-web/src/ext_main.c"

PROGRAM = textwrap.dedent("""\
    #include <errno.h>
    #include <stdbool.h>
    #include <stddef.h>
    #include <stdint.h>
    #include <stdio.h>
    #include <string.h>
    #define LOG_ERR(...) do { } while (0)
    #define LOG_INF(...) do { } while (0)
    typedef int atomic_t;
    static int atomic_get(const atomic_t *a) { return *a; }
    static void atomic_set(atomic_t *a, int v) { *a = v; }
    static int64_t now_ms;
    static char events[16];
    static int event_count;
    static void note(char c) { if (event_count < 15) { events[event_count++] = c; events[event_count] = 0; } }
    struct multiapp_web_app {
        const char *name;
        int (*info)(char *buffer, size_t size);
        int (*ws_accept)(int fd);
        bool (*in_use)(void);
    };
    static int zsdr_web_info(char *buffer, size_t size) { (void)buffer; (void)size; return 0; }
    static int zsdr_web_accept(int fd) { (void)fd; return 0; }
    static bool zsdr_web_in_use(void) { return false; }
    static int register_ret;
    static int zsdr_web_start(void) { note('s'); return 0; }
    static int zsdr_web_stop(void) { note('S'); return 0; }
    static int multiapp_web_register(const struct multiapp_web_app *app) { (void)app; note('R'); return register_ret; }
    static int multiapp_web_unregister(const struct multiapp_web_app *app) { (void)app; note('U'); return 0; }
    static int app_main(void);
    /* the thread that runs main() gets its turn after this many ms of the stop's waiting (-1: never) */
    static int main_at_ms = -1;
    static bool main_ran;
    static void run_main(void) { main_ran = true; (void)app_main(); }
    static int k_msleep(int ms)
    {
        now_ms += ms;
        if (main_at_ms >= 0 && !main_ran && now_ms >= main_at_ms) { run_main(); }
        return 0;
    }
    @GATE@
    @PART@
    int main(int argc, char **argv)
    {
        (void)argc;
        const char *name = argv[1];
        bool main_first = strcmp(name, "main_first") == 0 || strcmp(name, "main_failed") == 0;
        register_ret = strcmp(name, "main_failed") == 0 ? -12 : 0;
        main_at_ms = strcmp(name, "main_during_wait") == 0 ? 100 : -1;
        if (main_first) { run_main(); }
        int ret = multiapp_app_stop();
        /* a main() that has not run yet gets its turn after the stop returned (what an unfixed stop lets happen) */
        if (strcmp(name, "main_during_wait") == 0 && !main_ran) { run_main(); }
        printf("%d %s %lld\\n", ret, events, (long long)now_ms);
        return 0;
    }
""")


def run_scenario(work, name):
    out = subprocess.run([str(work / "t"), name], check=True, capture_output=True, text=True).stdout.split()
    ret, now_ms = int(out[0]), int(out[-1])
    return ret, out[1] if len(out) == 3 else "", now_ms


@pytest.fixture(scope="module")
def build(tmp_path_factory):
    gate = re.sub(r"^#include.*\n", "", GATE.read_text(), flags=re.M)
    part = EXT_MAIN.read_text()
    part = part[part.index("static const struct multiapp_web_app web_app"):]
    part = part.replace("int main(void)", "static int app_main(void)")
    program = PROGRAM.replace("@GATE@", gate).replace("@PART@", part)
    work = tmp_path_factory.mktemp("gate")
    (work / "t.c").write_text(program)
    build = subprocess.run(["gcc", "-Wall", "-Werror", "-Wno-unused-function", "-Wno-unused-variable", str(work / "t.c"),
                            "-o", str(work / "t")], capture_output=True, text=True)
    assert build.returncode == 0, build.stderr
    return work


def test_a_stop_before_main_has_run_waits_for_it_and_then_takes_down_what_main_set_up(build):
    ret, order, waited = run_scenario(build, "main_during_wait")
    assert (ret, order) == (0, "sRUS")
    assert 100 <= waited < 200


def test_a_stop_after_main_does_not_wait(build):
    assert run_scenario(build, "main_first") == (0, "sRUS", 0)


def test_a_stop_after_a_main_that_failed_does_not_wait_either(build):
    assert run_scenario(build, "main_failed") == (0, "sRUS", 0)


def test_a_stop_whose_main_never_ends_gives_busy_after_its_bound_and_touches_nothing(build):
    ret, order, waited = run_scenario(build, "main_never")
    assert (ret, order) == (-16, "")
    assert 5000 <= waited < 5100
