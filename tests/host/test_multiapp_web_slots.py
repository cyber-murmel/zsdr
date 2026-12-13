# SPDX-License-Identifier: GPL-3.0-or-later
"""The slot code of apps/multiapp/src/web.c (register, unregister, drop, detach) compiled with gcc: the two parts of
the file that hold it are cut out of the real source and built against stubs of the kernel, so the web server
itself is not needed. A running callback is a counted entry whose leave a stubbed sleep performs after a set time."""

import re
import shutil
import subprocess
import textwrap

import pytest

from conftest import REPO

pytestmark = pytest.mark.skipif(shutil.which("gcc") is None, reason="needs gcc")

WEB_C = REPO / "apps/multiapp/src/web.c"

PROGRAM = textwrap.dedent("""\
    #include <errno.h>
    #include <stdint.h>
    #include <stdio.h>
    #include <string.h>
    #include <multiapp/web.h>

    #define ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))
    #define LOG_ERR(...) printf("log_err " __VA_ARGS__), printf("\\n")
    #define LOG_WRN(...) printf("log_wrn " __VA_ARGS__), printf("\\n")
    #define K_SPINLOCK(lock) for (int once_ = 1; once_; once_ = 0)
    struct k_spinlock { int unused; };

    static int64_t now_ms;
    static int leave_at_ms = -1;      /* the running callback of the first slot returns at this time */
    static int entered;
    int64_t k_uptime_get(void) { return now_ms; }
    void multiapp_call_enter(void) { entered++; }
    void multiapp_call_leave(void) { entered--; }
    int k_msleep(int ms);

    #include "slot_part.c"

    static struct web_slot slot_a = {.name = "app_a"};
    static struct web_slot slot_b = {.name = "app_b"};
    static struct web_slot *const slots[] = {&slot_a, &slot_b};
    #include "drop_part.c"

    int k_msleep(int ms)
    {
        now_ms += ms;
        if (leave_at_ms >= 0 && now_ms >= leave_at_ms) {
            slot_leave(&slot_a);
            leave_at_ms = -1;
        }
        return 0;
    }

    static struct multiapp_web_app app_a = {.name = "app_a"};
    static struct multiapp_web_app other_a = {.name = "app_a"};
    static struct multiapp_web_app app_b = {.name = "app_b"};
    static struct multiapp_web_app stranger = {.name = "nobody"};

    static bool in_a(const void *obj, void *ctx) { (void)ctx; return obj == &app_a; }

    static void reset(void)
    {
        slot_a.app = NULL; slot_a.running = 0; slot_b.app = NULL; slot_b.running = 0;
        now_ms = 0; leave_at_ms = -1; entered = 0;
    }

    static void start_callback(int leave_after_ms)
    {
        (void)slot_enter(&slot_a);
        leave_at_ms = leave_after_ms;
    }

    int main(void)
    {
        int ret;

        reset();
        multiapp_web_register(&app_a);
        ret = multiapp_web_detach("app_a", in_a, NULL);
        printf("detach_then_unregister %d %d %d\\n", ret, multiapp_web_unregister(&app_a), slot_a.app == NULL);

        reset();
        printf("never_registered %d\\n", multiapp_web_unregister(&app_a));

        reset();
        multiapp_web_register(&app_a);
        start_callback(40);
        ret = multiapp_web_unregister(&app_a);
        printf("unregister_waits %d %lld %d\\n", ret, (long long)now_ms, entered);

        reset();
        multiapp_web_register(&app_a);
        start_callback(-1);
        ret = multiapp_web_unregister(&app_a);
        printf("unregister_times_out %d %d\\n", ret, now_ms >= MULTIAPP_WEB_UNREGISTER_TIMEOUT_MS);

        reset();
        multiapp_web_register(&app_a);
        printf("other_apps_pointer %d %d\\n", multiapp_web_unregister(&other_a), slot_a.app == &app_a);

        reset();
        printf("unknown_name %d\\n", multiapp_web_unregister(&stranger));

        reset();
        multiapp_web_register(&app_a);
        start_callback(25);
        ret = multiapp_web_detach("app_a", in_a, NULL);
        printf("detach_empty_slot_waits %d %lld\\n", ret, (long long)now_ms);

        reset();
        multiapp_web_register(&app_a);
        multiapp_web_detach("app_a", in_a, NULL);
        printf("register_after_detach %d\\n", multiapp_web_register(&app_a));

        reset();
        multiapp_web_register(&app_a);
        multiapp_web_register(&app_b);
        multiapp_web_detach("app_a", in_a, NULL);
        printf("detach_leaves_others %d %d\\n", slot_a.app == NULL, slot_b.app == &app_b);

        reset();
        multiapp_web_register(&app_a);
        ret = multiapp_web_drop("app_a", in_a, NULL);
        printf("drop_warns %d\\n", ret);

        reset();
        multiapp_web_register(&app_a);
        ret = multiapp_web_detach("app_a", in_a, NULL);
        printf("detach_is_quiet %d\\n", ret);
        return 0;
    }
""")


def cut(text, start, end):
    first = text.index(start)
    return text[first:text.index(end, first)]


@pytest.fixture(scope="module")
def lines(tmp_path_factory):
    work = tmp_path_factory.mktemp("web_slots")
    source = WEB_C.read_text()
    (work / "slot_part.c").write_text(cut(source, "struct web_slot {", "/* ---- replies ---- */"))
    (work / "drop_part.c").write_text(
        cut(source, "static struct web_slot *slot_find", "bool multiapp_web_app_in_use"))
    (work / "t.c").write_text(PROGRAM)
    exe = work / "t"
    build = subprocess.run(["gcc", "-Wall", "-Werror", "-Wno-unused-function", "-I", str(work),
                    "-I", str(REPO / "apps/multiapp/include"), str(work / "t.c"), "-o", str(exe)],
                   capture_output=True, text=True)
    assert build.returncode == 0, build.stderr
    out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout
    result = {line.split()[0]: line.split()[1:] for line in out.splitlines()}
    result["warnings"] = [line for line in out.splitlines() if line.startswith("log_wrn")]
    return result


def test_detach_then_unregister_gives_zero(lines):
    assert lines["detach_then_unregister"] == ["0", "0", "1"]


def test_never_registered_gives_zero(lines):
    assert lines["never_registered"] == ["0"]


def test_unregister_during_a_running_callback_waits_for_it(lines):
    assert lines["unregister_waits"] == ["0", "40", "0"]


def test_unregister_gives_busy_when_the_callback_does_not_return(lines):
    assert lines["unregister_times_out"] == ["-16", "1"]


def test_another_apps_pointer_gives_noent_and_stays_registered(lines):
    assert lines["other_apps_pointer"] == ["-2", "1"]


def test_a_name_without_a_slot_gives_noent(lines):
    assert lines["unknown_name"] == ["-2"]


def test_detach_of_an_empty_slot_with_a_running_callback_waits(lines):
    assert lines["detach_empty_slot_waits"] == ["0", "25"]


def test_register_works_after_a_detach(lines):
    assert lines["register_after_detach"] == ["0"]


def test_detach_leaves_other_slots_alone(lines):
    assert lines["detach_leaves_others"] == ["1", "1"]


def test_drop_warns_once_and_detach_does_not(lines):
    assert lines["drop_warns"] == ["0"] and lines["detach_is_quiet"] == ["0"]
    assert len(lines["warnings"]) == 1
