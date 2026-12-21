# SPDX-License-Identifier: GPL-3.0-or-later
"""The web build's stop of apps/vrt_49_2 (mode_stop(), net_stop_input(), net_stop_output(), vrt_app_stop()) and the
live state of apps/multiapp/ext/vrt_ext.c (info_json(), in_use()) compiled with gcc. The functions are cut out of the
real sources and built against stubs of the kernel and the net stack: a join returns what the test says and every
sleep advances a clock, so the order, the bounds and the error codes can be read."""

import json
import re
import shutil
import subprocess
import textwrap

import pytest

from conftest import REPO

pytestmark = pytest.mark.skipif(shutil.which("gcc") is None, reason="needs gcc")

VRT = REPO / "apps/vrt_49_2/src"
EXT = REPO / "apps/multiapp/ext/vrt_ext.c"
GATE = REPO / "apps/multiapp/include/multiapp/main_gate.h"

COMMON = textwrap.dedent("""\
    #include <errno.h>
    #include <stdbool.h>
    #include <stdint.h>
    #include <stdio.h>
    #define LOG_ERR(...) do { } while (0)
    #define K_MSEC(ms) (ms)
    #define K_NO_WAIT 0
    #define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
    typedef int k_timeout_t;
    typedef int atomic_t;
    #define ARG_UNUSED(x) (void)(x)
    static int atomic_get(const atomic_t *a) { return *a; }
    static void atomic_set(atomic_t *a, int v) { *a = v; }
    static void atomic_inc(atomic_t *a) { (*a)++; }
    static void atomic_dec(atomic_t *a) { (*a)--; }
    struct k_thread { int join_ret; int joins; int timeout_ms; };
    static char events[32];
    static int event_count;
    static void note(char c) { if (event_count < 30) { events[event_count++] = c; events[event_count] = 0; } }
    static void (*on_join)(void);
    static int k_thread_join(struct k_thread *t, k_timeout_t timeout)
    {
        if (on_join != NULL) { on_join(); }
        note('j');
        t->joins++;
        t->timeout_ms = timeout;
        return t->join_ret;
    }
    static int64_t now_ms;
    static void (*on_sleep)(void);
    static int k_msleep(int ms)
    {
        now_ms += ms;
        if (on_sleep != NULL) { on_sleep(); }
        return 0;
    }
""")

MODE = COMMON + textwrap.dedent("""\
    struct k_spinlock { int unused; };
    typedef int k_spinlock_key_t;
    static k_spinlock_key_t k_spin_lock(struct k_spinlock *l) { (void)l; return 0; }
    static void k_spin_unlock(struct k_spinlock *l, k_spinlock_key_t k) { (void)l; (void)k; }
    struct k_sem { int unused; };
    enum { VRT_MODE_IDLE, VRT_MODE_RX };
    enum { VRT_ACT_NONE, VRT_ACT_RX };
    static struct k_spinlock mlock;
    static struct { int state; bool stop_failed; } owner_state;
    static int cur_act;
    static atomic_t owner_quit;
    static bool owner_started;
    static struct k_thread owner_thread;
    static struct k_sem wake;
    static int sub_calls, rx_enable_calls, wakes, never_idles;
    static int idle_after_ms = -1;
    static void k_sem_give(struct k_sem *s) { (void)s; wakes++; }
    static void mode_sub(bool on) { sub_calls += on ? 100 : 1; }
    static void mode_rx_enable(bool on)
    {
        rx_enable_calls += on ? 100 : 1;
        if (never_idles) {
            owner_state.state = VRT_MODE_RX;
        }
    }
    @PART@
    static void go_idle_late(void)
    {
        if (now_ms >= idle_after_ms) {
            never_idles = 0;
            owner_state.state = VRT_MODE_IDLE;
        }
    }
    static void run(const char *name, bool started, bool never_idle, bool stop_failed, int join_ret)
    {
        on_sleep = idle_after_ms >= 0 ? go_idle_late : NULL;
        now_ms = 0; sub_calls = rx_enable_calls = wakes = 0; owner_quit = 0;
        owner_started = started; owner_state.state = VRT_MODE_IDLE; owner_state.stop_failed = stop_failed;
        cur_act = VRT_ACT_NONE; never_idles = never_idle;
        owner_thread = (struct k_thread){join_ret};
        int ret = mode_stop();
        printf("%s %d started %d quit %d wakes %d joins %d join_ms %d waited %lld sub %d rx %d\\n", name, ret,
               owner_started, owner_quit, wakes, owner_thread.joins, owner_thread.timeout_ms, (long long)now_ms,
               sub_calls, rx_enable_calls);
    }
    int main(void)
    {
        printf("bounds %d %d\\n", OWNER_IDLE_WAIT_MS, OWNER_JOIN_MS);
        run("never_started", false, false, false, 0);
        run("idle", true, false, false, 0);
        run("never_idle", true, true, false, 0);
        run("stop_failed", true, true, true, 0);
        idle_after_ms = 3000;
        run("stop_failed_then_idle", true, true, true, 0);
        run("join_fails", true, false, false, -11);
        return 0;
    }
""")

NET = COMMON + textwrap.dedent("""\
    struct net_context { int id; };
    #define SLOTS 2
    static struct { struct { atomic_t busy; } slots[SLOTS]; } net;
    static struct net_context ctx_a, ctx_b;
    static struct net_context *ctl_contexts[2];
    static atomic_t ctl_closing, ctl_quit, recv_active;
    static bool ctl_started;
    static struct k_thread ctl_thread;
    static int recv_cleared, puts_done, busy_clears_after_ms, active_clears_after_ms;
    static int net_context_recv(struct net_context *c, void *cb, int t, void *u)
    {
        (void)c; (void)t; (void)u;
        recv_cleared += cb == NULL;
        note(ctl_closing != 0 ? 'r' : 'X');   /* a port is closed before the stop says it is closing: wrong */
        return 0;
    }
    static int net_context_put(struct net_context *c) { (void)c; puts_done++; note('p'); return 0; }
    static void ncm_tx_close(void) { }   /* the USB network's send path (ncm_tx.c): not under test */
    static void note_quit(void) { note(ctl_quit != 0 ? 'Q' : 'q'); }
    @PART@
    static void run(const char *name, bool started, int active_ms, int join_ret)
    {
        now_ms = 0; recv_cleared = puts_done = 0; ctl_quit = ctl_closing = 0;
        event_count = 0; events[0] = 0; on_join = note_quit;
        ctl_started = started; ctl_contexts[0] = &ctx_a; ctl_contexts[1] = &ctx_b;
        recv_active = active_ms != 0;
        ctl_thread = (struct k_thread){join_ret};
        int ret = net_stop_input();
        printf("%s %d closing %d quit %d started %d cleared %d puts %d joins %d join_ms %d waited %lld\\n", name, ret,
               ctl_closing, ctl_quit, ctl_started, recv_cleared, puts_done, ctl_thread.joins, ctl_thread.timeout_ms,
               (long long)now_ms);
        printf("%s_order x%s\\n", name, events);
    }
    static void run_output(const char *name, int busy)
    {
        now_ms = 0; net.slots[1].busy = busy;
        int ret = net_stop_output();
        printf("%s %d waited %lld\\n", name, ret, (long long)now_ms);
    }
    int main(void)
    {
        printf("bounds %d %d %d\\n", RECV_WAIT_MS, CTL_JOIN_MS, SLOTS_WAIT_MS);
        run("never_started", false, 0, 0);
        run("clean", true, 0, 0);
        run("callback_stays", true, 1000, 0);
        run("join_fails", true, 0, -11);
        run_output("slots_free", 0);
        run_output("slot_hangs", 1);
        return 0;
    }
""")

APP = COMMON + textwrap.dedent("""\
    struct net_mgmt_event_callback { int unused; };
    static struct net_mgmt_event_callback addr_cb;
    static bool addr_cb_added;
    static int step, order[8], fail_step, removed;
    static atomic_t main_finished;
    @GATE@
    static int step_result(int id) { order[step++] = id; return fail_step == id ? -16 : 0; }
    static int net_stop_input(void) { return step_result(1); }
    static void rxs_unsubscribe(void) { order[step++] = 2; }
    static int mode_stop(void) { return step_result(3); }
    static int net_stop_output(void) { return step_result(4); }
    static int net_mgmt_del_event_callback(struct net_mgmt_event_callback *c) { (void)c; removed++; return 0; }
    @PART@
    static void run(const char *name, int fail, bool callback)
    {
        step = removed = 0; fail_step = fail; addr_cb_added = callback; now_ms = 0; main_finished = 1;
        if (name[1] == 'a') {
            main_finished = 0;
        }
        int ret = vrt_app_stop();
        printf("%s %d order", name, ret);
        for (int k = 0; k < step; k++) {
            printf(" %d", order[k]);
        }
        printf(" removed %d settled %lld callback_flag %d\\n", removed, (long long)now_ms, addr_cb_added);
    }
    int main(void)
    {
        run("all_ok", 0, true);
        run("no_callback", 0, false);
        run("input_fails", 1, true);
        run("mode_fails", 3, true);
        run("output_fails", 4, true);
        run("main_running", 0, true);
        return 0;
    }
""")

# The quit flags and the drop of the receive callback, from the real functions: recv_cb() and ctl_wanted() of net.c, the
# quit test of owner_loop() of mode.c (the loop around it is a stub that the semaphore stub ends).
LOOPS = COMMON + textwrap.dedent("""\
    #define CONFIG_MULTIAPP_WEB 1
    struct net_context { int id; };
    struct net_pkt { int id; };
    union net_ip_header { int unused; };
    union net_proto_header { int unused; };
    struct k_sem { int unused; };
    typedef int net_sa_family_t;
    static atomic_t ctl_closing, ctl_quit, recv_active, owner_quit;
    static int unrefs, handled, active_inside, takes, quit_after_takes;
    static struct k_sem wake;
    #define RETRY_MS 100
    static void net_pkt_unref(struct net_pkt *p) { (void)p; unrefs++; }
    static void recv_packet(struct net_pkt *p, union net_ip_header *i, union net_proto_header *h, int status)
    {
        (void)p; (void)i; (void)h; (void)status;
        handled++;
        active_inside = recv_active;
    }
    static int k_sem_take(struct k_sem *s, int timeout)
    {
        (void)s; (void)timeout;
        if (++takes >= quit_after_takes) {
            owner_quit = 1;
        }
        return 0;
    }
    @CTL@
    @RECV@
    static void owner_loop(void)
    {
        for (;;) {
            const int tmo = k_sem_take(&wake, RETRY_MS);
            (void)tmo;
@OWNER@
        }
    }
    static void deliver(const char *name, bool closing, bool has_packet)
    {
        struct net_pkt pkt;

        ctl_closing = closing; unrefs = handled = active_inside = 0; recv_active = 0;
        recv_cb(NULL, has_packet ? &pkt : NULL, NULL, NULL, 0, NULL);
        printf("%s unref %d handled %d inside %d active_after %d\\n", name, unrefs, handled, active_inside, recv_active);
    }
    int main(void)
    {
        ctl_quit = 0;
        printf("wanted_running %d\\n", ctl_wanted());
        ctl_quit = 1;
        printf("wanted_quit %d\\n", ctl_wanted());
        deliver("open", false, true);
        deliver("closing", true, true);
        deliver("empty", false, false);
        takes = 0; owner_quit = 0; quit_after_takes = 3;
        owner_loop();
        printf("owner_takes %d\\n", takes);
        return 0;
    }
""")


def cut(text, start, end):
    first = text.index(start)
    return text[first:text.index(end, first)]


def build_and_run(work, program, part):
    (work / "t.c").write_text(program.replace("@PART@", part))
    exe = work / "t"
    build = subprocess.run(["gcc", "-Wall", "-Werror", "-Wno-unused-function", "-Wno-unused-variable", str(work / "t.c"),
                            "-o", str(exe)], capture_output=True, text=True)
    assert build.returncode == 0, build.stderr
    out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout
    return {line.split()[0]: line.split()[1:] for line in out.splitlines()}


@pytest.fixture(scope="module")
def mode(tmp_path_factory):
    part = cut((VRT / "mode.c").read_text(), "#define OWNER_IDLE_WAIT_MS", "\n#endif")
    return build_and_run(tmp_path_factory.mktemp("mode"), MODE, part)


@pytest.fixture(scope="module")
def net(tmp_path_factory):
    part = cut((VRT / "net.c").read_text(), "#define RECV_WAIT_MS", "\n#endif")
    return build_and_run(tmp_path_factory.mktemp("net"), NET, part)


@pytest.fixture(scope="module")
def loops(tmp_path_factory):
    netc = (VRT / "net.c").read_text()
    ctl = cut(netc, "static bool ctl_wanted(void)", "#else")
    recv = cut(netc, "static void recv_cb(", "static int open_ctx")
    owner = cut((VRT / "mode.c").read_text(), "#if defined(CONFIG_MULTIAPP_WEB)\n\t\tif (atomic_get(&owner_quit)", "\n\t\tfor (int i = 0; i < 16")
    work = tmp_path_factory.mktemp("loops")
    program = LOOPS.replace("@CTL@", ctl).replace("@RECV@", recv).replace("@OWNER@", owner)
    return build_and_run(work, program, "")


@pytest.fixture(scope="module")
def app(tmp_path_factory):
    part = cut((VRT / "main.c").read_text(), "#define STOP_SETTLE_MS", "\n#endif")
    gate = re.sub(r"^#include.*\n", "", GATE.read_text(), flags=re.M)
    return build_and_run(tmp_path_factory.mktemp("app"), APP.replace("@GATE@", gate), part)


def test_the_bounds_are_the_sources_own(mode, net):
    assert mode["bounds"] == ["8000", "5000"]
    assert net["bounds"] == ["500", "12000", "500"]


def test_mode_stop_of_an_owner_that_never_started_does_nothing(mode):
    got = dict(zip(mode["never_started"][1::2], mode["never_started"][2::2]))
    assert mode["never_started"][0] == "0" and got["sub"] == "0" and got["rx"] == "0" and got["joins"] == "0"


def test_mode_stop_ends_the_subscription_and_the_receive_then_joins_the_owner(mode):
    got = dict(zip(mode["idle"][1::2], mode["idle"][2::2]))
    assert mode["idle"][0] == "0"
    assert got["started"] == "0" and got["quit"] == "1" and got["wakes"] == "1" and got["joins"] == "1"
    assert got["join_ms"] == "5000" and got["sub"] == "1" and got["rx"] == "1"


def test_mode_stop_gives_busy_when_the_owner_does_not_go_idle_within_its_bound(mode):
    got = dict(zip(mode["never_idle"][1::2], mode["never_idle"][2::2]))
    assert mode["never_idle"][0] == "-16" and int(got["waited"]) >= 8000 and got["joins"] == "0" and got["started"] == "1"


def test_mode_stop_waits_out_the_bound_for_an_owner_whose_old_stop_failed(mode):
    got = dict(zip(mode["stop_failed"][1::2], mode["stop_failed"][2::2]))
    assert mode["stop_failed"][0] == "-16" and int(got["waited"]) >= 8000 and got["joins"] == "0"


def test_mode_stop_succeeds_when_an_owner_whose_old_stop_failed_goes_idle_within_the_bound(mode):
    got = dict(zip(mode["stop_failed_then_idle"][1::2], mode["stop_failed_then_idle"][2::2]))
    assert mode["stop_failed_then_idle"][0] == "0" and 3000 <= int(got["waited"]) < 8000 and got["joins"] == "1"


def test_mode_stop_gives_busy_when_the_owner_thread_does_not_end(mode):
    got = dict(zip(mode["join_fails"][1::2], mode["join_fails"][2::2]))
    assert mode["join_fails"][0] == "-16" and got["started"] == "1" and got["joins"] == "1"


def test_net_stop_input_of_a_control_thread_never_started_does_nothing(net):
    assert net["never_started"][0] == "0" and net["never_started"][2] == "0" and net["never_started"][12] == "0"


def test_net_stop_input_closes_both_ports_before_it_ends_the_thread(net):
    got = dict(zip(net["clean"][1::2], net["clean"][2::2]))
    assert net["clean"][0] == "0"
    assert got["closing"] == "1" and got["quit"] == "1" and got["started"] == "0"
    assert got["cleared"] == "2" and got["puts"] == "2" and got["joins"] == "1" and got["join_ms"] == "12000"
    # each port: its receive cleared with closing set, then put; and only then the quit flag, then the join
    assert net["clean_order"] == ["xrprpQj"]


def test_net_stop_input_gives_no_quit_and_no_join_when_a_callback_stays(net):
    assert net["callback_stays_order"] == ["xrprp"] and net["never_started_order"] == ["x"]


def test_net_stop_input_gives_busy_when_a_receive_callback_does_not_end(net):
    got = dict(zip(net["callback_stays"][1::2], net["callback_stays"][2::2]))
    assert net["callback_stays"][0] == "-16" and int(got["waited"]) >= 500
    assert got["joins"] == "0" and got["quit"] == "0" and got["started"] == "1"


def test_net_stop_input_gives_busy_when_the_control_thread_does_not_end(net):
    got = dict(zip(net["join_fails"][1::2], net["join_fails"][2::2]))
    assert net["join_fails"][0] == "-16" and got["started"] == "1"


def test_net_stop_output_waits_for_the_reply_frames_and_gives_busy_for_one_that_stays(net):
    assert net["slots_free"][0] == "0" and net["slots_free"][2] == "10"
    assert net["slot_hangs"][0] == "-16" and int(net["slot_hangs"][2]) >= 500


def test_vrt_app_stop_runs_input_subscription_mode_output_then_the_address_callback(app):
    assert app["all_ok"] == ["0", "order", "1", "2", "3", "4", "removed", "1", "settled", "10", "callback_flag", "0"]
    assert app["no_callback"][6:8] == ["removed", "0"]


@pytest.mark.parametrize("name,step,order", [("input_fails", 1, ["1"]), ("mode_fails", 3, ["1", "2", "3"]),
                                              ("output_fails", 4, ["1", "2", "3", "4"])])
def test_vrt_app_stop_gives_the_first_error_and_goes_no_further(app, name, step, order):
    assert app[name][0] == "-16" and app[name][2:2 + len(order)] == order
    assert app[name][2 + len(order):4 + len(order)] == ["removed", "0"]


def test_vrt_app_stop_before_main_has_finished_waits_its_bound_then_gives_busy_and_does_nothing_else(app):
    run = app["main_running"]
    assert run[0] == "-16" and run[1] == "order" and run[2] == "removed" and run[3] == "0"
    assert 5000 <= int(run[5]) < 5100 and run[-1] == "1"


def test_vrt_app_stop_leaves_the_address_callback_when_a_step_fails(app):
    assert app["output_fails"][-1] == "1"


# ---- the live state of the extension -------------------------------------------------------------------------------

INFO = COMMON + textwrap.dedent("""\
    #include <string.h>
    #define NET_AF_INET 2
    #define NET_AF_INET6 10
    struct peer { bool v6; uint8_t addr[16]; uint16_t port; };
    struct radio_state { uint64_t freq_hz; int gain; uint32_t rate_hz; bool on; uint8_t epoch; };
    #define CONFIG_APP_VRT_PORT 4992
    #define NET_IPV4_ADDR_LEN 16
    #define NET_INET6_ADDRSTRLEN 46
    struct vrt_cells { uint64_t lost_samples; };
    static struct vrt_cells cells;
    static bool subscribed, radio_on;
    static struct peer sub_peer;
    static struct radio_state radio_now;
    static const char *own_address = "192.0.2.10";
    static bool rxs_peer(struct peer *p) { *p = sub_peer; return subscribed; }
    static void radio_get(struct radio_state *s) { *s = radio_now; }
    static void ipv4_text(char *text, size_t size) { snprintf(text, size, "%s", own_address); }
    static void peer_text(const struct peer *p, char *text, size_t size)
    {
        snprintf(text, size, p->v6 ? "2001:db8::%u" : "192.0.2.%u", p->addr[0]);
    }
    @READER@
    @PART@
    int main(void)
    {
        char buffer[400];
        int len;
        radio_now = (struct radio_state){2437000000ULL, -1, 20000000, true, 1};
        cells.lost_samples = 5000000000ULL;
        len = info_json(buffer, sizeof(buffer));
        printf("none %d %s\\n", len, buffer);
        subscribed = true; sub_peer = (struct peer){false, {99}, 41000};
        len = info_json(buffer, sizeof(buffer));
        printf("subscribed %d %s\\n", len, buffer);
        own_address = "";
        len = info_json(buffer, 40);
        printf("small %d\\n", len);
        len = info_json(buffer, sizeof(buffer));
        printf("noaddress %d %s\\n", len, buffer);
        char who[16];
        printf("in_use %d %s\\n", in_use(who, sizeof(who)), who);
        subscribed = false;
        printf("free %d\\n", in_use(who, sizeof(who)));
        return 0;
    }
""")


@pytest.fixture(scope="module")
def info(tmp_path_factory):
    part = cut(EXT.read_text(), "static int info_json", "static const struct multiapp_web_app")
    reader = cut((VRT / "vrt_cells.h").read_text(), "#define VRT_CELLS_LOST_READS", "\n#endif")
    work = tmp_path_factory.mktemp("info")
    (work / "t.c").write_text(INFO.replace("@PART@", part).replace("@READER@", reader))
    build = subprocess.run(["gcc", "-Wall", "-Werror", "-Wno-unused-function", "-Wno-unused-variable",
                            str(work / "t.c"), "-o", str(work / "t")], capture_output=True, text=True)
    assert build.returncode == 0, build.stderr
    out = subprocess.run([str(work / "t")], check=True, capture_output=True, text=True).stdout
    return {line.split()[0]: line.split(" ", 2)[1:] for line in out.splitlines()}


def test_info_without_a_subscriber_is_json_with_null_and_the_state_of_the_radio(info):
    len_text, body = info["none"]
    state = json.loads(body)
    assert int(len_text) == len(body)
    assert state == {"address": "192.0.2.10", "control_port": 4992, "subscriber": None, "subscriber_port": 0,
                     "rate_hz": 20000000, "frequency_hz": 2437000000, "gain": -1, "streaming": False,
                     "dropped_samples": 5000000000}


def test_info_with_a_subscriber_names_it_and_says_streaming(info):
    state = json.loads(info["subscribed"][1])
    assert state["subscriber"] == "192.0.2.99" and state["subscriber_port"] == 41000 and state["streaming"] is True


def test_info_that_does_not_fit_the_buffer_gives_an_error_not_a_cut_text(info):
    assert info["small"] == ["-28"]


def test_info_without_an_address_gives_an_empty_one(info):
    assert json.loads(info["noaddress"][1])["address"] == ""


def test_in_use_gives_the_address_of_the_subscriber_and_false_without_one(info):
    assert info["in_use"] == ["1", "192.0.2.99"] and info["free"] == ["0"]


def test_the_extension_has_no_websocket_accept():
    assert not re.search(r"^\s*\.ws_accept", EXT.read_text(), re.M)


def test_recv_cb_hands_a_datagram_on_while_the_port_is_open_and_counts_itself_active(loops):
    assert loops["open"] == ["unref", "0", "handled", "1", "inside", "1", "active_after", "0"]


def test_recv_cb_drops_a_datagram_that_arrives_after_the_stop_began(loops):
    assert loops["closing"] == ["unref", "1", "handled", "0", "inside", "0", "active_after", "0"]


def test_recv_cb_ignores_a_call_without_a_packet(loops):
    assert loops["empty"] == ["unref", "0", "handled", "0", "inside", "0", "active_after", "0"]


def test_the_control_loop_runs_until_the_quit_flag_is_set(loops):
    assert loops["wanted_running"] == ["1"] and loops["wanted_quit"] == ["0"]


def test_the_owner_loop_goes_on_until_the_quit_flag_is_set_then_returns(loops):
    assert loops["owner_takes"] == ["3"]
