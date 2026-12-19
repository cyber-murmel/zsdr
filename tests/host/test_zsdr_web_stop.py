# SPDX-License-Identifier: GPL-3.0-or-later
"""The stop paths of apps/zsdr-web (stream_stop(), ring_detach() and ring_stop(), radio_stop()) compiled with gcc.
The functions are cut out of the real sources and built against stubs of the kernel and the TCP stack: a thread
join returns what the test says and every sleep advances a clock, so the bounds and the error codes can be read."""

import re
import shutil
import subprocess
import textwrap

import pytest

from conftest import REPO

pytestmark = pytest.mark.skipif(shutil.which("gcc") is None, reason="needs gcc")

SRC = REPO / "apps/zsdr-web/src"

COMMON = textwrap.dedent("""\
    #include <errno.h>
    #include <stdbool.h>
    #include <stdint.h>
    #include <stdio.h>
    #define MIN(a, b) ((a) < (b) ? (a) : (b))
    #define LOG_ERR(...) (printf("log_err " __VA_ARGS__), printf("\\n"))
    #define K_MSEC(ms) (ms)
    #define K_NO_WAIT 0
    #define K_SECONDS(s) ((s) * 1000)
    typedef int k_timeout_t;
    typedef int atomic_t;
    static int atomic_get(const atomic_t *a) { return *a; }
    static void atomic_set(atomic_t *a, int v) { *a = v; }
    static void atomic_clear(atomic_t *a) { *a = 0; }
    static bool atomic_cas(atomic_t *a, int old, int v) { if (*a != old) return false; *a = v; return true; }
    /* a thread: what its join returns and the timeout it was given (the first and the second join) */
    struct k_thread { int join_ret[2]; int joins; int timeout_ms[2]; };
    static int k_thread_join(struct k_thread *t, k_timeout_t timeout)
    {
        int n = t->joins < 2 ? t->joins : 1;
        t->timeout_ms[n] = timeout;
        t->joins++;
        return t->join_ret[n];
    }
    static int64_t now_ms;
    static int k_msleep(int ms) { now_ms += ms; return 0; }
    static int64_t k_uptime_get(void) { return now_ms; }
""")

STREAM = COMMON + textwrap.dedent("""\
    @BOUNDS@
    static atomic_t quit;
    static bool conn_started, teardown_hung, send_started;
    static struct k_thread conn_thread, send_thread;
    #define ZVFS_F_GETFL 3
    #define ZVFS_F_SETFL 4
    #define ZVFS_O_NONBLOCK 0x4000
    static int fd_flags, fd_set_calls;
    static int zsock_fcntl(int fd, int cmd, ...)
    {
        (void)fd;
        if (cmd == ZVFS_F_SETFL) {
            fd_set_calls++;
        }
        return cmd == ZVFS_F_GETFL ? fd_flags : 0;
    }
    #include "part.c"
    static void run(const char *name, bool conn, bool hung, bool sender, int conn_ret, int send_ret)
    {
        quit = 0; conn_started = conn; teardown_hung = hung; send_started = sender;
        conn_thread = (struct k_thread){{conn_ret, conn_ret}}; send_thread = (struct k_thread){{send_ret, send_ret}};
        int ret = stream_stop();
        printf("%s %d quit %d sender_flag %d conn_timeout %d\\n", name, ret, quit, send_started,
               conn_thread.timeout_ms[0]);
    }
    int main(void)
    {
        printf("bounds %d %d\\n", STOP_JOIN_MS, RING_DETACH_MAX_MS);
        fd_flags = 0x1;
        make_sends_bounded(7);
        printf("nonblocking_set_calls %d\\n", fd_set_calls);
        run("no_client", false, false, false, 0, 0);
        run("live_ends", true, false, true, 0, 0);
        run("conn_join_times_out", true, false, false, -EAGAIN, 0);
        run("hung_slot", true, true, false, 0, 0);
        run("sender_does_not_end", true, false, true, 0, -EAGAIN);
        return 0;
    }
""")

RING = COMMON + textwrap.dedent("""\
    @BOUNDS@
    struct k_spinlock { int unused; };
    typedef int k_spinlock_key_t;
    struct rt_state { uint32_t wnd; };
    struct k_sem { int unused; };
    static atomic_t is_active, detach_busy, drain, stop, closed, isr_armed, outstanding;
    static bool thread_started, thread_aborted, abort_lost_race, detached, rt_ready, rt_inited;
    static int64_t drain_until;
    static struct k_spinlock lock;
    static struct k_thread thread;
    static struct k_sem wake;
    static struct rt_state rt;
    static int pool, conn, eth_obj, flushes, abort_calls, detach_calls, hook_cleared;
    static int detach_result, abort_result;
    static void *eth;
    static k_spinlock_key_t k_spin_lock(struct k_spinlock *l) { (void)l; return 0; }
    static void k_spin_unlock(struct k_spinlock *l, k_spinlock_key_t key) { (void)l; (void)key; }
    static void k_sem_give(struct k_sem *s) { (void)s; }
    static void rs_set_gen(int *p, uint32_t gen) { (void)p; (void)gen; }
    static void rx_spent_release(void) { }
    static void rt_flush(struct rt_state *r) { (void)r; flushes++; }
    static void print_stats(void) { }
    static int net_tcp_ext_detach(int c, uint16_t wnd) { (void)c; (void)wnd; detach_calls++; return detach_result; }
    static int net_tcp_ext_abort(int c, int err) { (void)c; (void)err; abort_calls++; return abort_result; }
    static int dwmac_rx_hook_set(void *e, void *a, void *b, void *c) { (void)e; (void)a; (void)b; (void)c; hook_cleared++; return 0; }
    #include "part.c"

    static void reset(void)
    {
        is_active = 1; detach_busy = 0; drain = 0; stop = 0; closed = 0; isr_armed = 1; outstanding = 0;
        thread_started = true; thread_aborted = false; detached = false; rt_ready = true; rt_inited = true;
        now_ms = 0; flushes = 0; abort_calls = 0; detach_calls = 0; hook_cleared = 0; detach_result = 0; abort_result = 0; abort_lost_race = false;
        thread = (struct k_thread){{0, 0}}; eth = &eth_obj;
    }

    int main(void)
    {
        int ret;

        reset(); is_active = 0;
        ret = ring_detach();
        printf("detach_never_attached %d joins %d\\n", ret, thread.joins);

        reset();
        ret = ring_detach();
        printf("detach_clean %d active %d busy %d detach_calls %d\\n", ret, is_active, detach_busy, detach_calls);

        reset(); thread.join_ret[0] = -EAGAIN;
        ret = ring_detach();
        printf("detach_first_join_late %d stop %d second_timeout %d active %d\\n", ret, stop, thread.timeout_ms[1],
               is_active);

        reset(); thread.join_ret[0] = -EAGAIN; thread.join_ret[1] = -EAGAIN;
        ret = ring_detach();
        printf("detach_hung %d busy %d active %d detach_calls %d\\n", ret, detach_busy, is_active, detach_calls);

        reset(); detach_busy = 1;
        ret = ring_detach();
        printf("detach_second_caller %d joins %d busy %d\\n", ret, thread.joins, detach_busy);

        reset(); thread.join_ret[0] = -EAGAIN; thread.join_ret[1] = -EAGAIN;
        (void)ring_detach();
        thread.join_ret[0] = 0; thread.join_ret[1] = 0; thread.joins = 0;
        ret = ring_detach();
        printf("detach_retry_after_hang %d active %d\\n", ret, is_active);

        reset(); detach_result = -ENOENT;
        ret = ring_detach();
        printf("detach_stack_took_ext %d waited_ms %d active %d aborts %d\\n", ret, (int)now_ms, is_active, abort_calls);
        closed = 1; /* the callback comes late: a retry ends it */
        ret = ring_detach();
        printf("detach_stack_took_ext_retry %d active %d\\n", ret, is_active);

        /* the peer-gone abort lost against the stack: its closed callback is waited for, bounded */
        reset(); thread_aborted = true; abort_lost_race = true;
        ret = ring_detach();
        printf("detach_abort_lost_race %d waited_ms %d active %d\\n", ret, (int)now_ms, is_active);

        reset(); closed = 1;
        ret = ring_detach();
        printf("detach_stack_closed %d detach_calls %d waited_ms %d\\n", ret, detach_calls, (int)now_ms);

        reset(); detach_result = -EINVAL;
        ret = ring_detach();
        printf("detach_aborts %d abort_calls %d waited_ms %d\\n", ret, abort_calls, (int)now_ms);

        /* the detach failed, then the abort found the extension taken: the closed callback is waited for */
        reset(); detach_result = -EINVAL; abort_result = -ENOENT;
        ret = ring_detach();
        printf("detach_then_abort_lost %d abort_calls %d waited_ms %d active %d\\n", ret, abort_calls, (int)now_ms, is_active);

        reset(); thread_started = false; is_active = 0;
        ret = ring_stop();
        printf("stop_never_attached %d hook %d\\n", ret, hook_cleared);

        reset();
        ret = ring_stop();
        printf("stop_clean %d hook %d eth_null %d isr %d\\n", ret, hook_cleared, eth == NULL, isr_armed);

        reset(); outstanding = 3;
        ret = ring_stop();
        printf("stop_frames_outstanding %d waited_ms %d\\n", ret, (int)now_ms);

        reset(); thread.join_ret[0] = -EAGAIN; thread.join_ret[1] = -EAGAIN;
        ret = ring_stop();
        printf("stop_sender_hangs %d hook %d\\n", ret, hook_cleared);
        return 0;
    }
""")

RADIO = COMMON + textwrap.dedent("""\
    @BOUNDS@
    struct k_sem { int unused; };
    static atomic_t quit;
    static bool thread_started;
    static struct k_thread radio_thread;
    static struct k_sem kick;
    static int turned_off, diag_stops, kicks, verify_ends;
    static int radio_set_on(bool on) { if (!on) turned_off++; return 0; }
    static void zsdr_diag16_stop(void) { diag_stops++; }
    static void k_sem_give(struct k_sem *s) { (void)s; kicks++; }
    static int ws_verify_end(void) { verify_ends++; return 0; }
    #include "part.c"
    static void run(const char *name, bool started, int join_ret)
    {
        quit = 0; thread_started = started; turned_off = diag_stops = kicks = verify_ends = 0;
        radio_thread = (struct k_thread){{join_ret, join_ret}};
        int ret = radio_stop();
        printf("%s %d quit %d off %d kicks %d started %d timeout %d verify_ends %d\\n", name, ret, quit, turned_off,
               kicks, thread_started, radio_thread.timeout_ms[0], verify_ends);
    }
    int main(void)
    {
        run("never_started", false, 0);
        run("running", true, 0);
        run("does_not_end", true, -EAGAIN);
        return 0;
    }
""")


def cut(text, start, end):
    first = text.index(start)
    return text[first:text.index(end, first)]


def define_lines(text, names):
    """The `#define` lines of these names, as the source has them (continuation lines included)."""
    found = re.findall(r"^#define (?:%s)\b(?:.*\\\n)*.*$" % "|".join(names), text, re.M)
    assert len(found) == len(names), (names, found)
    return "\n".join(found)


# The bounds are the source's own: a changed value changes what the tests expect, not a copy of it in this file.
def stream_bounds():
    stream_c = (SRC / "stream.c").read_text()
    ring_h = (SRC / "ring.h").read_text()
    return "\n".join([
        "#define MAX(a, b) ((a) > (b) ? (a) : (b))",
        "#define CONFIG_ZSDR_WEB_RING 1",
        "#define CONFIG_NET_SOCKET_MAX_SEND_WAIT 10000",
        define_lines(stream_c, ["SEND_MS", "RECV_MS", "CLOSE_SEND_MS"]),
        cut(ring_h, "#define RING_DRAIN_MS", "#ifdef CONFIG_ZSDR_WEB_RING"),
        cut(stream_c, "#define RUN_WAIT_MS", "BUILD_ASSERT(ZSDR_DIAG16"),
    ])


def ring_bounds():
    ring_c = (SRC / "ring.c").read_text()
    ring_h = (SRC / "ring.h").read_text()
    return "\n".join([
        cut(ring_h, "#define RING_DRAIN_MS", "#ifdef CONFIG_ZSDR_WEB_RING"),
        define_lines(ring_c, ["DRAIN_MS", "FORCE_JOIN_MS", "CLOSED_WAIT_MS", "CLOSED_SETTLE_MS", "STOP_FRAMES_MS"]),
    ])


def radio_bounds():
    return define_lines((SRC / "radio.c").read_text(), ["STOP_JOIN_MS"])


def build_and_run(work, program, part, bounds):
    (work / "part.c").write_text(part)
    (work / "t.c").write_text(program.replace("@BOUNDS@", bounds))
    exe = work / "t"
    build = subprocess.run(["gcc", "-Wall", "-Werror", "-Wno-unused-function", "-I", str(work), str(work / "t.c"),
                            "-o", str(exe)], capture_output=True, text=True)
    assert build.returncode == 0, build.stderr
    out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout
    return {line.split()[0]: line.split()[1:] for line in out.splitlines()}


@pytest.fixture(scope="module")
def stream(tmp_path_factory):
    source = (SRC / "stream.c").read_text()
    part = cut(source, "static void make_sends_bounded", "/* returns false when the sender") + cut(
        source, "int stream_stop", "int stream_accept")
    return build_and_run(tmp_path_factory.mktemp("stream"), STREAM, part, stream_bounds())


@pytest.fixture(scope="module")
def ring(tmp_path_factory):
    source = (SRC / "ring.c").read_text()
    part = cut(source, "static int wait_stack_callbacks", "/* ---- the producer ---- */")
    return build_and_run(tmp_path_factory.mktemp("ring"), RING, part, ring_bounds())


@pytest.fixture(scope="module")
def radio(tmp_path_factory):
    source = (SRC / "radio.c").read_text()
    part = source[source.index("int radio_stop"):]
    return build_and_run(tmp_path_factory.mktemp("radio"), RADIO, part, radio_bounds())


def test_stream_stop_without_a_client_is_zero_and_sets_quit(stream):
    assert stream["no_client"][:3] == ["0", "quit", "1"]


def test_stream_stop_with_a_live_client_joins_the_connection_and_the_sender(stream):
    assert stream["live_ends"] == ["0", "quit", "1", "sender_flag", "0", "conn_timeout", stream["bounds"][0]]


def test_stream_stop_gives_the_join_error_when_the_connection_thread_stays(stream):
    assert stream["conn_join_times_out"][0] == str(-11)


def test_stream_stop_gives_busy_for_a_hung_slot(stream):
    assert stream["hung_slot"][0] == "-16"


def test_stream_stop_gives_busy_when_the_sender_thread_does_not_end(stream):
    assert stream["sender_does_not_end"][0] == "-16"


def test_ring_detach_of_a_ring_that_never_attached_does_nothing(ring):
    assert ring["detach_never_attached"] == ["0", "joins", "0"]


def test_ring_detach_ends_the_session_and_clears_the_busy_flag(ring):
    assert ring["detach_clean"] == ["0", "active", "0", "busy", "0", "detach_calls", "1"]


def test_ring_detach_forces_the_thread_with_a_bounded_second_join(ring):
    assert ring["detach_first_join_late"] == ["0", "stop", "1", "second_timeout", "2000", "active", "0"]


def test_ring_detach_gives_busy_for_a_thread_that_does_not_end_and_stays_active(ring):
    assert ring["detach_hung"] == ["-16", "busy", "0", "active", "1", "detach_calls", "0"]


def test_a_second_thread_in_ring_detach_is_turned_away_without_joining(ring):
    assert ring["detach_second_caller"] == ["-16", "joins", "0", "busy", "1"]


def test_ring_detach_can_be_retried_after_a_hang(ring):
    assert ring["detach_retry_after_hang"] == ["0", "active", "0"]


def ring_wait_ms():
    return int(re.search(r"^#define RING_CLOSED_WAIT_MS (\d+)", (SRC / "ring.h").read_text(), re.M).group(1))


def test_ring_detach_gives_busy_when_the_stacks_closed_callback_does_not_come_in_time(ring):
    took = ring["detach_stack_took_ext"]
    assert took[0] == "-16" and int(took[2]) >= ring_wait_ms()
    assert took[3:] == ["active", "1", "aborts", "0"], "-ENOENT means the stack is closing it, no abort on top"


def test_ring_detach_can_be_retried_when_the_closed_callback_came_late(ring):
    assert ring["detach_stack_took_ext_retry"] == ["0", "active", "0"]


def test_ring_detach_waits_for_the_closed_callback_after_an_abort_that_lost_against_the_stack(ring):
    lost = ring["detach_abort_lost_race"]
    assert lost[0] == "-16" and int(lost[2]) >= ring_wait_ms() and lost[3:] == ["active", "1"]


def test_ring_detach_waits_for_the_closed_callback_when_the_abort_after_a_failed_detach_finds_it_taken(ring):
    got = ring["detach_then_abort_lost"]
    assert got[0] == "-16" and got[1:3] == ["abort_calls", "1"] and int(got[4]) >= ring_wait_ms() and got[5:] == ["active", "1"]


def test_ring_detach_settles_after_the_closed_callback_ran(ring):
    assert ring["detach_stack_closed"] == ["0", "detach_calls", "0", "waited_ms", "2"]


def test_ring_detach_aborts_a_connection_it_cannot_hand_back_without_waiting(ring):
    assert ring["detach_aborts"] == ["0", "abort_calls", "1", "waited_ms", "0"]


def test_ring_stop_of_a_ring_never_attached_removes_nothing_that_was_not_there(ring):
    assert ring["stop_never_attached"][0] == "0"


def test_ring_stop_removes_the_interrupt_hook(ring):
    assert ring["stop_clean"] == ["0", "hook", "1", "eth_null", "1", "isr", "0"]


def test_ring_stop_gives_busy_when_frames_stay_in_the_macs_queue(ring):
    assert ring["stop_frames_outstanding"][0] == "-16" and int(ring["stop_frames_outstanding"][2]) >= 1000


def test_ring_stop_gives_busy_before_the_hook_is_touched_when_the_sender_hangs(ring):
    assert ring["stop_sender_hangs"] == ["-16", "hook", "0"]


def test_radio_stop_that_never_started_is_zero(radio):
    assert radio["never_started"][:3] == ["0", "quit", "0"]


def test_radio_stop_turns_the_radio_off_kicks_the_thread_and_joins_it(radio):
    assert radio["running"] == ["0", "quit", "1", "off", "1", "kicks", "1", "started", "0", "timeout", "3000",
                                "verify_ends", "1"]


def test_radio_stop_gives_the_join_error_when_the_thread_stays(radio):
    assert radio["does_not_end"][0] == "-11" and radio["does_not_end"][8] == "1"
    assert radio["does_not_end"][-2:] == ["verify_ends", "0"]   # the radio thread may still use the helper


def test_make_sends_bounded_compiles_and_sets_the_flag_on_the_socket(stream):
    assert stream["nonblocking_set_calls"] == ["1"]


def test_the_stop_wait_covers_the_longest_teardown_with_the_ring_and_without(stream):
    """STOP_JOIN_MS is the source's: it must hold the receive poll, the run wait, the close frame and either path."""
    stop_ms, ring_detach_ms = (int(value) for value in stream["bounds"])
    stream_c = (SRC / "stream.c").read_text()
    send_ms = int(re.search(r"^#define SEND_MS\s+(\d+)", stream_c, re.M).group(1))
    recv_ms = int(re.search(r"^#define RECV_MS\s+(\d+)", stream_c, re.M).group(1))
    ring_reply_ms = 10000 + send_ms  # the stack's longest hold of a send, then the library's poll
    assert stop_ms >= recv_ms + ring_reply_ms + ring_detach_ms + 2000
    assert stop_ms >= recv_ms + 2 * send_ms + send_ms + 2000 + 2000
