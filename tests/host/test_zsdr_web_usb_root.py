# SPDX-License-Identifier: GPL-3.0-or-later
"""apps/zsdr-web/src/usb_root.h: what the poll thread does about the stick and when the page comes from it. The
header is pure C: every input combination is compiled in with gcc and printed."""

import itertools
import shutil
import subprocess
import textwrap

import pytest

from conftest import REPO

pytestmark = pytest.mark.skipif(shutil.which("gcc") is None, reason="needs gcc")

PROGRAM = textwrap.dedent("""\
    #include <stdio.h>
    #include "usb_root.h"
    int main(void)
    {
        for (int bits = 0; bits < 32; bits++) {
            bool a = bits & 1, b = bits & 2, c = bits & 4, d = bits & 8, e = bits & 16;
            printf("%d %d\\n", usb_next_act(a, b, c, e), usb_pick_root(a, b, c, d, e));
        }
        return 0;
    }
""")


def key(bits):
    return tuple(bool(bits & (1 << i)) for i in range(5))


@pytest.fixture(scope="module")
def table(tmp_path_factory):
    work = tmp_path_factory.mktemp("usb_root")
    src = work / "t.c"
    src.write_text(PROGRAM)
    exe = work / "t"
    subprocess.run(["gcc", "-Wall", "-Werror", "-I", str(REPO / "apps/zsdr-web/src"), str(src), "-o", str(exe)],
                   check=True)
    out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout.split("\n")[:-1]
    return {key(bits): tuple(map(int, line.split())) for bits, line in enumerate(out)}


NONE, MOUNT, UNMOUNT, REFRESH = 0, 1, 2, 3
FLASH, STICK, NOPAGE = 0, 1, 2
FALSE_TRUE = (False, True)


def test_mount_when_ready_and_not_mounted(table):
    for stale, other in itertools.product(FALSE_TRUE, repeat=2):
        assert table[(True, False, stale, other, False)][0] == MOUNT


def test_gives_up_after_a_failed_mount_until_replugged(table):
    for stale, other in itertools.product(FALSE_TRUE, repeat=2):
        assert table[(True, False, stale, other, True)][0] == NONE
        assert table[(False, False, stale, other, False)][0] == NONE


def test_unmount_when_gone_or_after_a_failed_unmount(table):
    for other, gave_up in itertools.product(FALSE_TRUE, repeat=2):
        assert table[(False, True, False, other, gave_up)][0] == UNMOUNT
        assert table[(False, True, True, other, gave_up)][0] == UNMOUNT
        assert table[(True, True, True, other, gave_up)][0] == UNMOUNT
        assert table[(True, True, False, other, gave_up)][0] == REFRESH


def test_page_from_the_stick_only_when_healthy_and_with_index(table):
    for flash in FALSE_TRUE:
        for ready, mounted, stale, page in itertools.product(FALSE_TRUE, repeat=4):
            want = STICK if (ready and mounted and not stale and page) else (FLASH if flash else NOPAGE)
            assert table[(ready, mounted, stale, page, flash)][1] == want


CP_PROGRAM = textwrap.dedent("""\
    #include <stdio.h>
    #include "usb_root.h"
    int main(void)
    {
        const char *cases[][2] = {
            {"/USB:/www/zsdr-web", "/USB:/www"}, {"/USB:/www", "/USB:/www"}, {"/USB:/www/", "/USB:/www"},
            {"/USB:/www/a/b", "/USB:/www/"}, {"/USB:/www2", "/USB:/www"}, {"/USB:/www", "/FLASH:/www"},
            {"/USB:/www", "/USB:/www/zsdr-web"}, {"/USB:/", "/USB:/www"}, {"/x", "/"},
            {"/USB:/www/A", "/USB:/www/a"}, {"/USB:/WWW/zsdr-web", "/usb:/www"}, {"/USB:/www\\\\zsdr-web", "/USB:/www"},
            {"/USB:/www\\\\", "/USB:/www/"}, {"/USB:/www2", "/USB:/WWW"},
        };
        for (unsigned int i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            printf("%d\\n", path_is_inside(cases[i][0], cases[i][1]));
        }
        return 0;
    }
""")


def test_a_copy_into_its_own_source_is_refused_and_siblings_are_not(tmp_path):
    src = tmp_path / "t.c"
    src.write_text(CP_PROGRAM)
    exe = tmp_path / "t"
    subprocess.run(["gcc", "-Wall", "-Werror", "-I", str(REPO / "apps/zsdr-web/src"), str(src), "-o", str(exe)],
                   check=True)
    out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout.split()
    assert out == ["1", "1", "1", "1", "0", "0", "0", "0", "1", "1", "1", "1", "1", "0"]


def test_the_cp_command_refuses_before_it_takes_the_lock_or_touches_a_file():
    body = (REPO / "apps/zsdr-web/src/usb_disk.c").read_text()
    cmd = body[body.index("static int cmd_cp"):]
    cmd = cmd[:cmd.index("\n}\n")]
    assert cmd.index("path_is_inside(dst, src)") < cmd.index("k_mutex_lock") < cmd.index("copy_tree(")


RM_PROGRAM = textwrap.dedent("""\
    #include <stdio.h>
    #include "usb_root.h"
    int main(void)
    {
        const char *paths[] = {"/USB:/www/zsdr-web/zsdr-web", "/USB:/www/a", "/USB:/www", "/USB:/www/", "/USB:/",
                               "/FLASH:/www/a", "/USB:/www/../x", "/USB:/wwwx/a", "/USB:/www//", "/USB:/www/\\\\",
                               "/USB:/www/a\\\\b"};
        for (unsigned int i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
            printf("%d\\n", path_is_removable(paths[i]));
        }
        return 0;
    }
""")


def test_rm_takes_only_a_path_below_the_sticks_page_directory(tmp_path):
    src = tmp_path / "t.c"
    src.write_text(RM_PROGRAM)
    exe = tmp_path / "t"
    subprocess.run(["gcc", "-Wall", "-Werror", "-I", str(REPO / "apps/zsdr-web/src"), str(src), "-o", str(exe)],
                   check=True)
    out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout.split()
    assert out == ["1", "1", "0", "0", "0", "0", "0", "0", "0", "0", "0"]


def test_the_rm_command_checks_the_path_before_it_takes_the_lock():
    body = (REPO / "apps/zsdr-web/src/usb_disk.c").read_text()
    cmd = body[body.index("static int cmd_rm"):]
    cmd = cmd[:cmd.index("\n}\n")]
    assert cmd.index("path_is_removable(argv[1])") < cmd.index("k_mutex_lock") < cmd.index("remove_tree(")


def test_cp_rm_and_mkfs_hold_the_unload_off_and_are_refused_once_it_is_agreed():
    body = (REPO / "apps/zsdr-web/src/usb_disk.c").read_text()
    for name, first in (("cmd_cp", "k_mutex_lock"), ("cmd_rm", "k_mutex_lock"), ("run_disk_command", "command(sh)")):
        cmd = body[body.index("static int " + name):]
        cmd = cmd[:cmd.index("\n}\n")]
        assert cmd.index("begin_disk_command(sh)") < cmd.index(first) < cmd.index("usb_disk_command_end()"), name
    assert "run_disk_command(sh, flash ? format_flash : format_stick)" in body


GATE_PROGRAM = textwrap.dedent("""\
    #include <errno.h>
    #include <stdbool.h>
    #include <stdio.h>
    struct k_spinlock { int x; };
    #define K_SPINLOCK(l) for (int once_ = ((void)(l), 1); once_; once_ = 0)
    @GATE@
    int main(void)
    {
        /* a command running: the check and the close are refused, and nothing is agreed */
        int first, second;
        (void)usb_disk_command_begin();
        first = usb_disk_unload_check(false);
        second = usb_disk_unload_check(true);
        printf("running %d %d\\n", first, second);
        usb_disk_command_end();
        /* nothing runs: the check does not close, the close agrees, then a start is refused */
        first = usb_disk_unload_check(false);
        second = usb_disk_command_begin();
        printf("idle %d start %d\\n", first, second);
        usb_disk_command_end();
        first = usb_disk_unload_check(true);
        second = usb_disk_command_begin();
        printf("close %d start %d\\n", first, second);
        usb_disk_unload_reopen();
        printf("reopened %d\\n", usb_disk_command_begin());
        /* a command that spans an app start (which takes no gate) leaves the counter at 0 */
        usb_disk_command_end();
        (void)usb_disk_command_begin();
        usb_disk_command_end();
        first = usb_disk_unload_check(true);
        printf("after span %d\\n", first);
        return 0;
    }
""")


def test_the_gate_refuses_a_stop_while_a_command_runs_and_a_command_once_the_stop_is_agreed(tmp_path):
    body = (REPO / "apps/zsdr-web/src/usb_disk.c").read_text()
    gate = body[body.index("static struct k_spinlock command_lock"):body.index("#if defined(CONFIG_ZSDR_WEB_USB_STICK)\nstatic K_THREAD_STACK_DEFINE(usb_stack")]
    src = tmp_path / "t.c"
    src.write_text(GATE_PROGRAM.replace("@GATE@", gate))
    exe = tmp_path / "t"
    subprocess.run(["gcc", "-Wall", "-Werror", str(src), "-o", str(exe)], check=True)
    out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout.splitlines()
    assert out == ["running -16 -16", "idle 0 start 0", "close 0 start -16", "reopened 0", "after span 0"]


RUN_JOB_PROGRAM = textwrap.dedent("""\
    #include <errno.h>
    #include <stdbool.h>
    #include <stdio.h>
    #include <string.h>
    struct k_spinlock { int x; };
    #define K_SPINLOCK(l) for (int once_ = ((void)(l), 1); once_; once_ = 0)
    @GATE@
    enum { JOB_RUN, JOB_STOP };
    enum jobs_plan { JOBS_PLAN_RUN, JOBS_PLAN_STOP, JOBS_PLAN_DONE_RUNNING, JOBS_PLAN_DONE_NOT_LOADED,
                     JOBS_PLAN_REFUSE_IN_USE, JOBS_PLAN_REFUSE_CLOSED };
    #define MULTIAPP_WEB_WHO_BYTES 48
    struct job { int operation; char name[16]; };
    struct multiapp_embedded { const char *name; };
    static const struct multiapp_embedded some_app = { "other" };
    static const struct multiapp_embedded *loaded_def;
    static enum jobs_plan next_plan;
    static int next_ret;
    static int app_index(const struct multiapp_embedded *def) { (void)def; return 0; }
    static int job_app(const struct job *job) { (void)job; return 1; }
    static bool multiapp_web_app_in_use(const char *name, char *who, size_t size)
    { (void)name; (void)who; (void)size; return false; }
    static enum jobs_plan job_begin(const struct job *job, bool in_use)
    { (void)job; (void)in_use; return next_plan; }
    static void job_end(int app, int result) { (void)app; (void)result; }
    static int multiapp_web_unload_gate(bool close) { return usb_disk_unload_check(close); }
    static void multiapp_web_unload_open(void) { usb_disk_unload_reopen(); }
    static int request_now(const char *name) { (void)name; return next_ret; }
    static int stop_now(void) { return next_ret; }
    @RUN@
    static void try(const char *what, enum jobs_plan plan, int result, int loaded)
    {
        struct job job = { JOB_STOP, "" };
        int ret;
        loaded_def = loaded ? &some_app : NULL;
        next_plan = plan;
        next_ret = result;
        ret = run_app_job(&job);
        /* gate open again: a command may start (and is ended at once) */
        int started = usb_disk_command_begin();
        printf("%s ret %d gate %d\\n", what, ret, started);
        if (started == 0) {
            usb_disk_command_end();
        }
        usb_disk_unload_reopen();
    }
    int main(void)
    {
        try("stop ok", JOBS_PLAN_STOP, 0, 1);
        try("stop failed", JOBS_PLAN_STOP, -5, 1);
        try("switch ok", JOBS_PLAN_RUN, 0, 1);
        try("run failed", JOBS_PLAN_RUN, -5, 1);
        try("start none running", JOBS_PLAN_RUN, 0, 0);
        try("reboot", JOBS_PLAN_RUN, 1, 1);
        try("start failed none running", JOBS_PLAN_RUN, -5, 0);
        try("reboot none running", JOBS_PLAN_RUN, 1, 0);
        /* a command runs: nothing is stopped, whatever the app, and the command is not disturbed */
        loaded_def = &some_app;
        next_plan = JOBS_PLAN_STOP;
        next_ret = 0;
        (void)usb_disk_command_begin();
        {
            struct job job = { JOB_STOP, "" };
            printf("busy ret %d\\n", run_app_job(&job));
        }
        usb_disk_command_end();
        printf("after busy %d\\n", usb_disk_unload_check(true));
        usb_disk_unload_reopen();
        /* a command runs and no app does: a start that could end in a reboot waits too */
        loaded_def = NULL;
        next_plan = JOBS_PLAN_RUN;
        next_ret = 1;
        (void)usb_disk_command_begin();
        {
            struct job job = { JOB_RUN, "other" };
            printf("busy start ret %d\\n", run_app_job(&job));
        }
        usb_disk_command_end();
        printf("after busy start %d\\n", usb_disk_unload_check(false));
        return 0;
    }
""")


def test_the_host_opens_the_gate_after_every_job_but_a_reboot_and_refuses_a_busy_stop_of_any_app(tmp_path):
    body = (REPO / "apps/zsdr-web/src/usb_disk.c").read_text()
    gate = body[body.index("static struct k_spinlock command_lock"):body.index("#if defined(CONFIG_ZSDR_WEB_USB_STICK)\nstatic K_THREAD_STACK_DEFINE(usb_stack")]
    apps = (REPO / "apps/multiapp/src/apps.c").read_text()
    run = apps[apps.index("static int run_app_job"):]
    run = run[:run.index("\n}\n") + 3]
    src = tmp_path / "t.c"
    src.write_text(RUN_JOB_PROGRAM.replace("@GATE@", gate).replace("@RUN@", run))
    exe = tmp_path / "t"
    subprocess.run(["gcc", "-Wall", "-Werror", "-Wno-unused-function", str(src), "-o", str(exe)], check=True)
    out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout.splitlines()
    assert out == ["stop ok ret 0 gate 0", "stop failed ret -5 gate 0", "switch ok ret 0 gate 0",
                   "run failed ret -5 gate 0", "start none running ret 0 gate 0", "reboot ret 1 gate -16",
                   "start failed none running ret -5 gate 0", "reboot none running ret 1 gate -16",
                   "busy ret -26", "after busy 0", "busy start ret -26", "after busy start 0"]


def test_force_does_not_override_the_gate_and_the_early_checks_ask_it_first():
    apps = (REPO / "apps/multiapp/src/apps.c").read_text()
    run = apps[apps.index("static int run_app_job"):]
    run = run[:run.index("\n}\n")]
    assert run.index("multiapp_web_unload_gate(true)") < run.index("request_now(") and "-ETXTBSY" in run
    gate_if = run[run.index("if (multiapp_web_unload_gate(true)"):run.index("-ETXTBSY")]
    assert "force" not in gate_if and "old" not in gate_if, "force does not override the gate, and every run takes it"
    web = (REPO / "apps/multiapp/src/web.c").read_text()
    for act in ("static void act_run", "static void act_stop"):
        body = web[web.index(act):]
        body = body[:body.index("\n}\n")]
        assert body.index("multiapp_web_unload_gate(false)") < body.index("_async(") and "409" in body
    run_gate = web[web.index("static void act_run"):]
    run_gate = run_gate[:run_gate.index("\n}\n")]
    assert "other[0] != '\\0' && multiapp_web_unload_gate" not in run_gate, "a start with none running asks too"


def test_the_gate_belongs_to_the_host_not_to_an_app():
    web_h = (REPO / "apps/multiapp/include/multiapp/web.h").read_text()
    assert "unload_gate" not in web_h and "multiapp_gate" not in web_h
    ext = (REPO / "apps/zsdr-web/src/ext_main.c").read_text()
    assert "unload_gate" not in ext and "gate_reset" not in ext
