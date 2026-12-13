/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "log_drain.h"

#include <zephyr/logging/log_ctrl.h>
#include <zephyr/shell/shell.h>
#include <zephyr/shell/shell_log_backend.h>
#include <zephyr/sys/mpsc_pbuf.h>

#define POLL_MS 2

/*
 * Whether the backend's buffer still holds a message: one that is claimed for printing counts until it is freed,
 * which mpsc_pbuf_is_pending() does not say (it counts only what is not claimed yet).
 */
static bool shell_queue_holds_message(const struct shell *sh)
{
	const struct shell_log_backend *backend = sh->log_backend;
	uint32_t size_bytes;
	uint32_t used_bytes;

	if (!IS_ENABLED(CONFIG_SHELL_LOG_BACKEND) || backend == NULL ||
	    backend->control_block->state != SHELL_LOG_BACKEND_ENABLED) {
		return false;
	}
	mpsc_pbuf_get_utilization(backend->mpsc_buffer, &size_bytes, &used_bytes);
	return used_bytes != 0U;
}

static void shell_queue_print(const struct shell *sh)
{
	if (!IS_ENABLED(CONFIG_SHELL_LOG_BACKEND)) {
		return;
	}
	while (z_shell_log_backend_process(sh->log_backend)) {
		/* each call prints one message and frees it */
	}
}

/*
 * Whether the log core's buffer still holds a message. log_data_pending() is not enough: the log thread claims a message
 * before it dispatches it, and from then on it is not "pending" although a backend is still formatting it. The buffer
 * usage drops only when the message is freed, after the dispatch. It is not available in immediate mode, which has
 * no buffer.
 */
static bool core_holds_message(void)
{
	uint32_t size_bytes;
	uint32_t used_bytes;

	if (log_mem_get_usage(&size_bytes, &used_bytes) == 0 && used_bytes != 0U) {
		return true;
	}
	return log_data_pending();
}

/* The log core is checked first: a message it has handed on is already in the shell's queue when it says empty. */
static bool messages_remain(bool (*is_blocked)(k_tid_t thread))
{
	bool remain = core_holds_message();

	STRUCT_SECTION_FOREACH(shell, sh) {
		if (!shell_queue_holds_message(sh)) {
			continue;
		}
		remain = true;
		if (is_blocked != NULL && is_blocked(sh->thread)) {
			shell_queue_print(sh);
		}
	}
	return remain;
}

int multiapp_log_drain(bool (*is_blocked)(k_tid_t thread), int bound_ms)
{
	const int64_t end_ms = k_uptime_get() + bound_ms;

	/* the log thread may sleep up to a second before it looks at the buffer */
	log_thread_trigger();
	while (messages_remain(is_blocked)) {
		if (k_uptime_get() >= end_ms) {
			return -EBUSY;
		}
		if (!IS_ENABLED(CONFIG_LOG_PROCESS_THREAD)) {
			(void)log_process();
		}
		k_msleep(POLL_MS);
	}
	return 0;
}
