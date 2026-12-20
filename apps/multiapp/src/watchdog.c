/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The web build's watchdog (doc/apps/multiapp/web-build.md, "Watchdog"). Zephyr's task watchdog has three channels,
 * and the board resets (after a note in RTC memory, reported at the next boot) when one is not fed in time:
 *
 *  - cpu0: a thread one step above the lowest priority, pinned to CPU 0, feeds it every second. A thread that spins
 *    on CPU 0 starves the network threads that are pinned there, and this one with them (the hang that e342af47
 *    fixed). A shell command that computes runs at the lowest priority and does not starve it.
 *  - http: fed by progress of the HTTP server (any response it sent, counted at http_server_sendall(), which a slow
 *    download of the page's files also passes once per block) and, when there was none for a period, by a probe: a
 *    thread on CPU 0 asks the server for its page, and a server that answers, or that accepts and closes at once
 *    (all its slots are taken), is alive. A server that is stuck in a send to a client that does not read has no
 *    progress and no answer: the board resets, on purpose, because the server would serve nobody else.
 *  - worker: the thread that starts and stops apps (src/apps.c) feeds it while idle and as a job begins; a switch
 *    that hangs does not feed it, and neither does a worker once a reboot is scheduled.
 *
 * CPU 1 is not watched: it is the radio's, and its thread runs flat out at every sample rate.
 *
 * The task watchdog's own timer runs in the tick interrupt and calls expired(), which records the channel and
 * reboots through sys_reboot(), so that the ring's DMA stops first (src/reboot_s31.c). A timer in the same
 * interrupt feeds the hardware watchdog; when the tick is gone its first stage interrupts after TICK_MS and
 * tick_expired() reboots the same way. A CPU 0 that has interrupts locked gets the hardware reset a stage later.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/task_wdt/task_wdt.h>

#include <esp_attr.h>

#include "app_cpu.h"
#include "app_crash.h"
#include "apps.h"
#include "watchdog.h"
#include "wdtcore.h"

LOG_MODULE_REGISTER(multiapp_wdt, LOG_LEVEL_INF);

#define CPU0_MS    CONFIG_MULTIAPP_WDT_CPU0_MS
#define HTTP_MS    CONFIG_MULTIAPP_WDT_HTTP_MS
#define WORKER_MS  CONFIG_MULTIAPP_WDT_WORKER_MS
/* The CPU 0 feeder sleeps this long between feeds. */
#define CPU0_FEED_MS 1000
/* The probe sleeps this long between asks, and gives up on one after PROBE_WAIT_MS. */
#define PROBE_PERIOD_MS 5000
#define PROBE_WAIT_MS   15000
/* The hardware watchdog's first stage, and how often the tick's timer feeds it. */
#define TICK_MS      15000
#define TICK_FEED_MS 5000
/* The feeders run one step above the lowest priority, where the shell and the other long commands do. */
#define FEEDER_PRIO (K_LOWEST_APPLICATION_THREAD_PRIO - 1)

BUILD_ASSERT(WDTCORE_TIMEOUT_OK(CPU0_MS, CPU0_FEED_MS), "the cpu0 channel needs three feeds in its timeout");
BUILD_ASSERT(WDTCORE_TIMEOUT_OK(HTTP_MS, PROBE_PERIOD_MS + PROBE_WAIT_MS),
	     "the http channel needs three probes in its timeout");
BUILD_ASSERT(WDTCORE_TIMEOUT_OK(TICK_MS, TICK_FEED_MS), "the hardware watchdog needs three feeds in its first stage");
BUILD_ASSERT(WDTCORE_WORKER_TIMEOUT_OK(WORKER_MS, CONFIG_MULTIAPP_STOP_TIMEOUT_MS),
	     "the stop hooks, a failed stop with the reboot fallback and the start must fit in the worker's timeout");

/* The task watchdog's channels, then the hardware watchdog's first stage (a note's channel, not a task channel). */
enum channel {
	CH_CPU0,
	CH_HTTP,
	CH_WORKER,
	CH_TASKS,
	CH_TICK = CH_TASKS,
	CH_COUNT,
};

static const char *const channel_names[CH_COUNT] = {"cpu0", "http", "worker", "tick"};
static const uint32_t channel_ms[CH_COUNT] = {CPU0_MS, HTTP_MS, WORKER_MS, TICK_MS};
/* Task watchdog ids; negative until multiapp_wdt_start() added the channel. */
static atomic_t channel_ids[CH_TASKS] = {ATOMIC_INIT(-1), ATOMIC_INIT(-1), ATOMIC_INIT(-1)};
/* Set once a reboot is scheduled: the worker's channel is not fed from then on. */
static atomic_t worker_retired;
/* Responses the HTTP server sent: its progress (the wrappers at the end of this file). */
static atomic_t server_progress;

/* What the expiry leaves for the next boot: the board's RTC memory keeps it through the reset. */
#define NOTE_MAGIC 0x57445431U /* "WDT1" */
static RTC_NOINIT_ATTR struct {
	uint32_t magic;
	uint32_t channel;
	uint32_t uptime_ms;
} note;

static void feed(enum channel channel)
{
	int id = (int)atomic_get(&channel_ids[channel]);

	if (id >= 0) {
		(void)task_wdt_feed(id);
	}
}

/* In an interrupt: the board does not feed this channel any more. */
static void reset_for(uintptr_t channel)
{
	note.channel = channel;
	note.uptime_ms = k_uptime_get_32();
	note.magic = NOTE_MAGIC;
	printk("multiapp: watchdog: channel %s not fed for %u ms, resetting\n", channel_names[channel],
	       channel_ms[channel]);
	app_crash_note_watchdog();
	sys_reboot(SYS_REBOOT_COLD);
}

static void expired(int id, void *user_data)
{
	ARG_UNUSED(id);
	reset_for((uintptr_t)user_data);
}

void multiapp_wdt_report_reset(void)
{
	bool task_note = note.magic == NOTE_MAGIC && note.channel < CH_COUNT;
	uint32_t cause = 0;

	if (hwinfo_get_reset_cause(&cause) == 0) {
		printk("multiapp: reset cause 0x%x%s%s%s%s\n", cause, (cause & RESET_WATCHDOG) ? " watchdog" : "",
		       (cause & RESET_SOFTWARE) ? " software" : "", (cause & RESET_POR) ? " power-on" : "",
		       (cause & RESET_PIN) ? " pin" : "");
	}
	if (task_note) {
		printk("multiapp: the previous boot ended in a watchdog reset: channel %s not fed for %u ms, at uptime %u ms\n",
		       channel_names[note.channel], channel_ms[note.channel], note.uptime_ms);
	} else if ((cause & RESET_WATCHDOG) != 0) {
		printk("multiapp: the previous boot ended in a hardware watchdog reset (the tick was gone too)\n");
	}
	note.magic = 0;
}

void multiapp_wdt_worker_feed(void)
{
	if (atomic_get(&worker_retired) == 0) {
		feed(CH_WORKER);
	}
}

void multiapp_wdt_worker_retire(void)
{
	atomic_set(&worker_retired, 1);
}

/* ---- cpu0 ---- */

K_THREAD_STACK_DEFINE(cpu0_stack, 768);
static struct k_thread cpu0_thread;

static void cpu0_main(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	app_cpu_pin_self(0);
	for (;;) {
		feed(CH_CPU0);
		k_sleep(K_MSEC(CPU0_FEED_MS));
	}
}

/* ---- http ---- */

K_THREAD_STACK_DEFINE(http_stack, CONFIG_MULTIAPP_WDT_PROBE_STACK_SIZE);
static struct k_thread http_thread;

/* Wait until @p sock has one of @p events (or hangs up) or the clock reaches @p end_ms: the events found, 0 on timeout. */
static int16_t wait_for(int sock, int16_t events, int64_t end_ms)
{
	struct zsock_pollfd pfd = {.fd = sock, .events = events};
	int64_t left = end_ms - k_uptime_get();

	if (left <= 0 || zsock_poll(&pfd, 1, (int)left) != 1) {
		return 0;
	}
	return pfd.revents;
}

/* The server's own thread closed the connection: it accepted it, and has no slot for it. */
static bool closed_by_server(void)
{
	return errno == ECONNRESET || errno == EPIPE;
}

/* How far a probe got: PROBE_OK is an answer. The step it failed at goes in the log. */
enum probe_step {
	PROBE_OK,
	PROBE_CONNECT,
	PROBE_CONNECTED,
	PROBE_SEND,
	PROBE_REPLY,
	PROBE_STATUS,
};

/* The server's thread is alive when it answered with a page, or when it accepted and closed at once. */
static enum probe_step exchange(int sock, const struct sockaddr_in *server, int64_t end_ms)
{
	char reply[16];
	int error = 0;
	socklen_t size = sizeof(error);
	ssize_t got;

	(void)zsock_fcntl(sock, ZVFS_F_SETFL, zsock_fcntl(sock, ZVFS_F_GETFL) | ZVFS_O_NONBLOCK);
	if (zsock_connect(sock, (const struct sockaddr *)server, sizeof(*server)) != 0 && errno != EINPROGRESS) {
		return PROBE_CONNECT;
	}
	if (wait_for(sock, ZSOCK_POLLOUT, end_ms) == 0 || zsock_getsockopt(sock, SOL_SOCKET, SO_ERROR, &error, &size) != 0 ||
	    error != 0) {
		return PROBE_CONNECTED;
	}
	if (zsock_send(sock, WDTCORE_REQUEST, sizeof(WDTCORE_REQUEST) - 1, 0) != sizeof(WDTCORE_REQUEST) - 1) {
		return closed_by_server() ? PROBE_OK : PROBE_SEND;
	}
	if (wait_for(sock, ZSOCK_POLLIN, end_ms) == 0) {
		return PROBE_REPLY;
	}
	got = zsock_recv(sock, reply, sizeof(reply), 0);
	if (got > 0) {
		return wdtcore_reply_ok(reply, (size_t)got) ? PROBE_OK : PROBE_STATUS;
	}
	return got == 0 || closed_by_server() ? PROBE_OK : PROBE_REPLY;
}

/*
 * The board's own server answers on its own address (the packets go through the network stack, the server's
 * socket loop and back, not out of the Ethernet port): the lease's address, else the preferred 169.254 address of
 * the address fallback (a direct cable has no lease, and its server must be checked too). Without either (no
 * cable, nothing taken yet) nobody can ask the server: nothing to check.
 */
static bool http_answers(void)
{
	struct net_if *iface = net_if_get_default();
	const struct in_addr *own = net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED);
	struct sockaddr_in server = {.sin_family = AF_INET, .sin_port = htons(multiapp_web_port())};
	int64_t end_ms = k_uptime_get() + PROBE_WAIT_MS;
	enum probe_step step = PROBE_CONNECT;
	int error = 0;
	int sock;

	if (own == NULL) {
		own = net_if_ipv4_get_ll(iface, NET_ADDR_PREFERRED);
	}
	if (own == NULL) {
		return true;
	}
	server.sin_addr = *own;
	sock = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (sock >= 0) {
		step = exchange(sock, &server, end_ms);
		error = errno;
		(void)zsock_close(sock);
	}
	if (step != PROBE_OK) {
		LOG_WRN("http probe failed at step %d, errno %d", step, error);
	}
	return step == PROBE_OK;
}

/* Feed on progress of the server (a download of any speed, requests of any number of clients), else on a probe. */
static void http_main(void *p1, void *p2, void *p3)
{
	atomic_val_t seen = atomic_get(&server_progress);

	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	app_cpu_pin_self(0);
	for (;;) {
		if (atomic_get(&server_progress) != seen || http_answers()) {
			feed(CH_HTTP);
		}
		/* after the probe: its own page is no progress of the next period */
		seen = atomic_get(&server_progress);
		k_sleep(K_MSEC(PROBE_PERIOD_MS));
	}
}

/* ---- the hardware watchdog behind the tick ---- */

static const struct device *tick_device;
static int tick_channel;
static struct k_timer tick_timer;

/* In the tick interrupt: the tick is alive. */
static void tick_feed(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	(void)wdt_feed(tick_device, tick_channel);
}

/* In the watchdog's interrupt, a stage after the tick stopped feeding. */
static void tick_expired(const struct device *device, int channel)
{
	ARG_UNUSED(device);
	ARG_UNUSED(channel);
	reset_for(CH_TICK);
}

static int tick_install(const struct device *device)
{
	struct wdt_timeout_cfg config = {
		.flags = WDT_FLAG_RESET_SOC,
		.window = {.min = 0U, .max = TICK_MS},
		.callback = tick_expired,
	};

	tick_device = device;
	tick_channel = wdt_install_timeout(device, &config);
	return tick_channel < 0 ? tick_channel : 0;
}

/* ---- start ---- */

static int add_channel(enum channel channel)
{
	int id = task_wdt_add(channel_ms[channel], expired, (void *)(uintptr_t)channel);

	if (id < 0) {
		LOG_ERR("watchdog channel %s: %d", channel_names[channel], id);
		return id;
	}
	atomic_set(&channel_ids[channel], id);
	return 0;
}

/* The channels before @p count: all of them or none, so that no channel is armed without its feeder. */
static void drop_channels(int count)
{
	for (int channel_id = 0; channel_id < count; channel_id++) {
		(void)task_wdt_delete((int)atomic_set(&channel_ids[channel_id], -1));
	}
}

static int add_channels(void)
{
	for (int channel_id = 0; channel_id < CH_TASKS; channel_id++) {
		int ret = add_channel((enum channel)channel_id);

		if (ret != 0) {
			drop_channels(channel_id);
			return ret;
		}
	}
	return 0;
}

static void start_feeders(void)
{
	k_thread_create(&cpu0_thread, cpu0_stack, K_THREAD_STACK_SIZEOF(cpu0_stack), cpu0_main, NULL, NULL, NULL,
			FEEDER_PRIO, 0, K_NO_WAIT);
	k_thread_name_set(&cpu0_thread, "wdt_cpu0");
	k_thread_create(&http_thread, http_stack, K_THREAD_STACK_SIZEOF(http_stack), http_main, NULL, NULL, NULL,
			FEEDER_PRIO, 0, K_NO_WAIT);
	k_thread_name_set(&http_thread, "wdt_http");
}

void multiapp_wdt_start(void)
{
	const struct device *device = DEVICE_DT_GET(DT_ALIAS(watchdog0));

	if (!device_is_ready(device) || task_wdt_init(NULL) != 0 || tick_install(device) != 0 || add_channels() != 0) {
		LOG_ERR("no watchdog: the board is not supervised");
		return;
	}
	k_timer_init(&tick_timer, tick_feed, NULL);
	if (wdt_setup(device, WDT_OPT_PAUSE_HALTED_BY_DBG) != 0) {
		drop_channels(CH_TASKS);
		LOG_ERR("no hardware watchdog: the board is not supervised");
		return;
	}
	k_timer_start(&tick_timer, K_MSEC(TICK_FEED_MS), K_MSEC(TICK_FEED_MS));
	start_feeders();
	LOG_INF("watchdog armed: cpu0 %d ms, http %d ms, worker %d ms, tick %d ms", CPU0_MS, HTTP_MS, WORKER_MS,
		TICK_MS);
}

/* ---- the server's progress ---- */

/*
 * The linker wraps the HTTP server's two send functions (CMakeLists.txt, --wrap): every block of a file the
 * server streams, and every response of a handler of ours, goes through one of them. The server thread sends to one
 * client at a time and blocks in the send when the client does not read, so a count that rises means that the
 * thread is alive and the client reads. Not counted: the WebSocket streams (they send from their own threads).
 */
struct http_client_ctx;
int __real_http_server_sendall(struct http_client_ctx *client, const void *buf, size_t len);
int __real_http_server_sendall_iov(struct http_client_ctx *client, struct net_iovec *iov, size_t iovlen);

int __wrap_http_server_sendall(struct http_client_ctx *client, const void *buf, size_t len)
{
	int ret = __real_http_server_sendall(client, buf, len);

	if (ret >= 0) {
		(void)atomic_inc(&server_progress);
	}
	return ret;
}

int __wrap_http_server_sendall_iov(struct http_client_ctx *client, struct net_iovec *iov, size_t iovlen)
{
	int ret = __real_http_server_sendall_iov(client, iov, iovlen);

	if (ret >= 0) {
		(void)atomic_inc(&server_progress);
	}
	return ret;
}

/* ---- the test hook ---- */

#if defined(CONFIG_MULTIAPP_WEB_TEST)

K_THREAD_STACK_DEFINE(spin_stack, 512);
static struct k_thread spin_thread;

/* As the thread that hung the board: above the feeders, on CPU 0, never yields. */
static void spin_main(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	app_cpu_pin_self(0);
	for (;;) {
		arch_nop();
	}
}

static int stuck_call(void *arg)
{
	ARG_UNUSED(arg);
	k_sleep(K_FOREVER);
	return 0;
}

int multiapp_wdt_test(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	if (strcmp(argv[1], "cpu0") == 0) {
		shell_print(sh, "a thread spins on CPU 0: the board resets in %d ms", CPU0_MS);
		k_thread_create(&spin_thread, spin_stack, K_THREAD_STACK_SIZEOF(spin_stack), spin_main, NULL, NULL, NULL,
				5, 0, K_NO_WAIT);
		return 0;
	}
	if (strcmp(argv[1], "tick") == 0) {
		shell_print(sh, "the tick stops feeding the hardware watchdog: the board resets in %d ms", TICK_MS);
		k_timer_stop(&tick_timer);
		return 0;
	}
	if (strcmp(argv[1], "worker") == 0) {
		shell_print(sh, "the worker blocks: the board resets in %d ms", WORKER_MS);
		(void)multiapp_exec(stuck_call, NULL);
		return 0;
	}
	shell_error(sh, "cpu0, worker or tick");
	return -EINVAL;
}

#endif /* CONFIG_MULTIAPP_WEB_TEST */
