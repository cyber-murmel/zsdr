# SPDX-License-Identifier: GPL-3.0-or-later
"""apps/multiapp/src/log_drain.c: what an unload waits for before the regions of an extension are freed. The file is
compiled with gcc against stubs of the log core and the shell's log backend; a stub clock advances with every sleep
and a hook lets the "log thread" and the "shell thread" empty their queues after a given number of polls."""

import shutil
import subprocess
import textwrap

import pytest

from conftest import REPO

pytestmark = pytest.mark.skipif(shutil.which("gcc") is None, reason="needs gcc")

STUBS = {
    "zephyr/kernel.h": """
        #pragma once
        #include <stddef.h>
        #include <stdbool.h>
        #include <stdint.h>
        #include <errno.h>
        #define IS_ENABLED(option) Z_IS_ENABLED1(option)
        #define Z_IS_ENABLED1(option) Z_IS_ENABLED2(_XXXX##option)
        #define _XXXX1 _YYYY,
        #define Z_IS_ENABLED2(one_or_two) Z_IS_ENABLED3(one_or_two 1, 0)
        #define Z_IS_ENABLED3(ignore, value, ...) value
        typedef void *k_tid_t;
        struct k_thread { int unused; };
        int64_t k_uptime_get(void);
        int k_msleep(int ms);
        #define STRUCT_SECTION_FOREACH(type, var) \\
            for (struct type *var = test_##type##_list; var < test_##type##_list + test_##type##_count; var++)
        """,
    "zephyr/logging/log_ctrl.h": "#include <stdbool.h>\nbool log_data_pending(void);\nbool log_process(void);\nvoid log_thread_trigger(void);\nint log_mem_get_usage(uint32_t *buf_size, uint32_t *usage);\n",
    "zephyr/shell/shell_log_backend.h": """
        #pragma once
        #include <stdbool.h>
        #include <stdint.h>
        enum shell_log_backend_state { SHELL_LOG_BACKEND_DISABLED, SHELL_LOG_BACKEND_ENABLED };
        struct shell_log_backend_control_block { enum shell_log_backend_state state; };
        struct mpsc_pbuf_buffer { uint32_t used_bytes; };
        struct shell_log_backend {
            struct shell_log_backend_control_block *control_block;
            struct mpsc_pbuf_buffer *mpsc_buffer;
        };
        bool z_shell_log_backend_process(const struct shell_log_backend *backend);
        """,
    "zephyr/shell/shell.h": """
        #include <zephyr/kernel.h>
        #include <zephyr/shell/shell_log_backend.h>
        struct shell { const struct shell_log_backend *log_backend; struct k_thread *thread; };
        extern struct shell test_shell_list[];
        extern int test_shell_count;
        """,
    "zephyr/sys/mpsc_pbuf.h": """
        #include <zephyr/shell/shell_log_backend.h>
        void mpsc_pbuf_get_utilization(struct mpsc_pbuf_buffer *buffer, uint32_t *size, uint32_t *now);
        """,
}

PROGRAM = textwrap.dedent("""\
    #include <stdio.h>
    #include <zephyr/shell/shell.h>
    #include <zephyr/logging/log_ctrl.h>
    #include <zephyr/sys/mpsc_pbuf.h>
    #include "log_drain.h"

    static int64_t now_ms;
    static int core_polls_left;          /* the log thread needs this many polls to hand everything on */
    static struct k_thread shell_thread[2];
    static struct shell_log_backend_control_block control[2];
    static struct mpsc_pbuf_buffer buffer[2];
    static struct shell_log_backend backend[2] = {{&control[0], &buffer[0]}, {&control[1], &buffer[1]}};
    static int shell_polls_left[2] = {-1, -1};  /* -1: the shell thread never prints (it is blocked) */
    struct shell test_shell_list[2];
    int test_shell_count;
    static int printed_by_us;

    int64_t k_uptime_get(void) { return now_ms; }
    /* the core's buffer: a message claimed by the log thread is not pending but is in use until it is freed */
    static int core_claimed_polls_left;
    static int triggered;
    bool log_data_pending(void) { return core_polls_left > 0; }
    void log_thread_trigger(void) { triggered++; }
    int log_mem_get_usage(uint32_t *buf_size, uint32_t *usage)
    { *buf_size = 2048; *usage = core_claimed_polls_left > 0 ? 64 : 0; return 0; }
    bool log_process(void) { return false; }
    int k_msleep(int ms)
    {
        now_ms += ms;
        if (core_polls_left > 0) core_polls_left--;
        if (core_claimed_polls_left > 0) core_claimed_polls_left--;
        for (int i = 0; i < 2; i++) {
            if (shell_polls_left[i] > 0 && --shell_polls_left[i] == 0) buffer[i].used_bytes = 0;
        }
        return 0;
    }
    void mpsc_pbuf_get_utilization(struct mpsc_pbuf_buffer *b, uint32_t *size, uint32_t *now)
    { *size = 1024; *now = b->used_bytes; }
    bool z_shell_log_backend_process(const struct shell_log_backend *b)
    {
        if (b->mpsc_buffer->used_bytes == 0) return false;
        b->mpsc_buffer->used_bytes = 0;
        printed_by_us++;
        return true;
    }

    static bool blocked_0(k_tid_t t) { return t == &shell_thread[0]; }
    static bool blocked_both(k_tid_t t) { return t == &shell_thread[0] || t == &shell_thread[1]; }

    static void setup(int shells)
    {
        now_ms = 0; core_polls_left = 0; core_claimed_polls_left = 0; triggered = 0; printed_by_us = 0; test_shell_count = shells;
        for (int i = 0; i < 2; i++) {
            control[i].state = SHELL_LOG_BACKEND_ENABLED; buffer[i].used_bytes = 0; shell_polls_left[i] = -1;
            test_shell_list[i].log_backend = &backend[i]; test_shell_list[i].thread = &shell_thread[i];
        }
    }

    int main(void)
    {
        int ret;
        setup(1);
        ret = multiapp_log_drain(NULL, 3000);
        printf("empty %d %lld\\n", ret, (long long)now_ms);

        setup(1); core_polls_left = 5;
        ret = multiapp_log_drain(NULL, 3000);
        printf("core %d %lld\\n", ret, (long long)now_ms);

        setup(1); buffer[0].used_bytes = 40; shell_polls_left[0] = 7;
        ret = multiapp_log_drain(NULL, 3000);
        printf("shell_thread_prints %d %lld\\n", ret, (long long)now_ms);

        /* the log thread has claimed a message and is formatting it: not pending, but not freed either */
        setup(0); core_claimed_polls_left = 6;
        ret = multiapp_log_drain(NULL, 3000);
        printf("core_claimed %d %lld triggered %d\\n", ret, (long long)now_ms, triggered);

        /* a message the shell thread has claimed and is printing is not "pending" but still in the buffer */
        setup(1); buffer[0].used_bytes = 40;
        ret = multiapp_log_drain(NULL, 100);
        printf("claimed_never_freed %d %lld\\n", ret, (long long)now_ms);

        setup(1); buffer[0].used_bytes = 40;
        ret = multiapp_log_drain(blocked_0, 3000);
        printf("blocked_shell %d %lld printed %d\\n", ret, (long long)now_ms,
               printed_by_us);

        /* the shell that asked is printed by us, another shell's queue is left to its own thread */
        setup(2); buffer[0].used_bytes = 40; buffer[1].used_bytes = 40;
        ret = multiapp_log_drain(blocked_0, 100);
        printf("two_shells %d %lld printed %d left %u\\n", ret, (long long)now_ms, printed_by_us,
               buffer[1].used_bytes);

        /* two shells wait (one asked for the stop, one sits behind it in job_submit): both queues are printed */
        setup(2); buffer[0].used_bytes = 40; buffer[1].used_bytes = 40;
        ret = multiapp_log_drain(blocked_both, 100);
        printf("both_blocked %d %lld printed %d\\n", ret, (long long)now_ms, printed_by_us);

        setup(1); control[0].state = SHELL_LOG_BACKEND_DISABLED; buffer[0].used_bytes = 40;
        ret = multiapp_log_drain(NULL, 3000);
        printf("disabled_backend %d\\n", ret);

        setup(0); core_polls_left = 1000;
        ret = multiapp_log_drain(NULL, 50);
        printf("core_never_empties %d %lld\\n", ret, (long long)now_ms);
        return 0;
    }
""")


@pytest.fixture(scope="module")
def lines(tmp_path_factory):
    work = tmp_path_factory.mktemp("log_drain")
    for name, text in STUBS.items():
        path = work / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(textwrap.dedent(text))
    shutil.copy(REPO / "apps/multiapp/src/log_drain.c", work / "log_drain.c")
    shutil.copy(REPO / "apps/multiapp/src/log_drain.h", work / "log_drain.h")
    (work / "t.c").write_text(PROGRAM)
    exe = work / "t"
    build = subprocess.run(["gcc", "-Wall", "-Werror", "-DCONFIG_SHELL_LOG_BACKEND=1", "-DCONFIG_LOG_PROCESS_THREAD=1",
                    "-I", str(work), str(work / "t.c"), str(work / "log_drain.c"), "-o", str(exe)], capture_output=True, text=True)
    assert build.returncode == 0, build.stderr
    out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout
    return {line.split()[0]: line.split()[1:] for line in out.splitlines()}


def test_nothing_queued_returns_at_once(lines):
    assert lines["empty"] == ["0", "0"]


def test_it_waits_for_the_log_core_to_hand_its_messages_on(lines):
    assert lines["core"][0] == "0" and int(lines["core"][1]) >= 4


def test_it_waits_for_the_shell_thread_to_print_its_queue(lines):
    assert lines["shell_thread_prints"][0] == "0" and int(lines["shell_thread_prints"][1]) >= 12


def test_a_message_the_log_thread_has_claimed_but_not_freed_is_waited_for_and_the_thread_is_woken(lines):
    assert lines["core_claimed"][0] == "0" and int(lines["core_claimed"][1]) >= 10
    assert lines["core_claimed"][3] == "1"


def test_a_message_that_is_claimed_but_not_freed_still_counts_and_the_bound_ends_the_wait(lines):
    assert lines["claimed_never_freed"][0] == "-16" and int(lines["claimed_never_freed"][1]) >= 100


def test_the_shell_that_asked_for_the_stop_is_printed_by_the_caller(lines):
    assert lines["blocked_shell"] == ["0", "2", "printed", "1"]


def test_another_shells_queue_is_not_touched_and_ends_in_busy_when_it_stays(lines):
    assert lines["two_shells"][0] == "-16" and lines["two_shells"][2:] == ["printed", "1", "left", "40"]


def test_every_shell_that_waits_for_the_unload_is_printed_by_the_caller(lines):
    assert lines["both_blocked"] == ["0", "2", "printed", "2"]


def test_a_disabled_backend_is_not_waited_for(lines):
    assert lines["disabled_backend"] == ["0"]


def test_a_core_that_never_empties_ends_in_busy_after_the_bound(lines):
    assert lines["core_never_empties"][0] == "-16" and int(lines["core_never_empties"][1]) >= 50
