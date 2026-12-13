/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Test app of the web build (CONFIG_MULTIAPP_WEB_TEST): registers web callbacks (include/multiapp/web.h) and runs
 * a thread on each core, so that switching in place can be tested on two cores without vrt_49_2.
 * Shell: "webtest use on|off" makes in_use() answer yes or no ("use late": no once, yes from then on: the client that
 * arrives between a request and the job's turn), "webtest slow <ms>" makes info() take that long
 * (a callback that is running while the stop waits), "webtest sleep <ms>" is a shell command that takes that long (an
 * unload waits for it), "webtest keep on" makes the stop hook leave the web callbacks registered (the host removes them
 * at the unload).
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/net/socket.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/printk.h>

#include <multiapp/web.h>

#define THREAD_STACK_BYTES 1024
#define CPU_COUNT          2
#define STOP_TIMEOUT_MS    2000
#define USER_ADDRESS       "192.0.2.77"

static K_THREAD_STACK_ARRAY_DEFINE(stacks, CPU_COUNT, THREAD_STACK_BYTES);
static struct k_thread threads[CPU_COUNT];
static atomic_t ticks[CPU_COUNT];
static volatile bool quit;
static volatile bool in_use_now;
static volatile bool in_use_late;
static volatile int slow_ms;
static volatile bool keep_registered;

static void tick_loop(void *cpu_ptr, void *p2, void *p3)
{
	int cpu = (int)(intptr_t)cpu_ptr;

	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	while (!quit) {
		atomic_inc(&ticks[cpu]);
		k_msleep(1);
	}
}

static int info(char *buffer, size_t size)
{
	if (slow_ms != 0) {
		k_msleep(slow_ms);
	}
	return snprintf(buffer, size, "{\"app\":\"webtest\",\"ticks\":[%ld,%ld]}", (long)atomic_get(&ticks[0]),
			(long)atomic_get(&ticks[1]));
}

static int ws_accept(int ws_socket)
{
	return zsock_close(ws_socket);
}

static bool in_use(char *who, size_t size)
{
	if (in_use_late) {
		in_use_late = false;
		in_use_now = true;
		return false;
	}
	if (in_use_now) {
		(void)snprintf(who, size, "%s", USER_ADDRESS);
	}
	return in_use_now;
}

static const struct multiapp_web_app web_app = {
	.name = "webtest",
	.info = info,
	.ws_accept = ws_accept,
	.in_use = in_use,
};

static int cmd_webtest(const struct shell *sh, size_t argc, char **argv)
{
	if (argc == 3 && strcmp(argv[1], "use") == 0) {
		in_use_late = strcmp(argv[2], "late") == 0;
		in_use_now = strcmp(argv[2], "on") == 0;
	} else if (argc == 3 && strcmp(argv[1], "slow") == 0) {
		slow_ms = atoi(argv[2]);
	} else if (argc == 3 && strcmp(argv[1], "keep") == 0) {
		keep_registered = strcmp(argv[2], "on") == 0;
	} else if (argc == 3 && strcmp(argv[1], "sleep") == 0) {
		k_msleep(atoi(argv[2]));
	}
	shell_print(sh, "webtest: ticks %ld %ld, in use %d, info takes %d ms", (long)atomic_get(&ticks[0]),
		    (long)atomic_get(&ticks[1]), in_use_now, slow_ms);
	return 0;
}

SHELL_CMD_ARG_REGISTER(webtest, NULL, "[use on|off|late | slow <ms> | keep on|off | sleep <ms>]: the web test app", cmd_webtest, 1, 2);

int main(void)
{
	int ret;

	quit = false;
	for (int cpu = 0; cpu < CPU_COUNT; cpu++) {
		k_thread_create(&threads[cpu], stacks[cpu], THREAD_STACK_BYTES, tick_loop, (void *)(intptr_t)cpu,
				NULL, NULL, K_PRIO_PREEMPT(10), 0, K_FOREVER);
		k_thread_name_set(&threads[cpu], cpu == 0 ? "webtest0" : "webtest1");
#if defined(CONFIG_SMP) && defined(CONFIG_SCHED_CPU_MASK)
		(void)k_thread_cpu_pin(&threads[cpu], cpu);
#endif
		k_thread_start(&threads[cpu]);
	}
	ret = multiapp_web_register(&web_app);
	printk("webtest: running, web callbacks %d\n", ret);
	return ret;
}

/*
 * The web callbacks first (none runs after that, so the stop can free what they use), then the threads, which are
 * joined, so that nothing of the app runs on either core when the host frees its memory.
 */
int multiapp_app_stop(void)
{
	int ret = keep_registered ? 0 : multiapp_web_unregister(&web_app);

	quit = true;
	for (int cpu = 0; ret == 0 && cpu < CPU_COUNT; cpu++) {
		ret = k_thread_join(&threads[cpu], K_MSEC(STOP_TIMEOUT_MS));
	}
	return ret;
}
