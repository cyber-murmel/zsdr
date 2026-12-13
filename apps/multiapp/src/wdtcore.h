/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file
 * The parts of the web build's watchdog (src/watchdog.c) that need no Zephyr, so that the host tests
 * (tests/host/test_multiapp_wdt.py) compile the same code: the probe's request, what counts as an answer, and the
 * rule that ties each channel's timeout to how often it is fed.
 */

#ifndef MULTIAPP_WDTCORE_H_
#define MULTIAPP_WDTCORE_H_

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* The probe asks for the board's page: a static resource, so only the HTTP server's own loop answers it. */
#define WDTCORE_REQUEST "GET / HTTP/1.1\r\nHost: board\r\nConnection: close\r\n\r\n"

/* Fewest feeds a channel gets within its timeout: one lost or late feed must not reset the board. */
#define WDTCORE_FEEDS_PER_TIMEOUT 3

/*
 * The channel's timeout leaves room for WDTCORE_FEEDS_PER_TIMEOUT rounds of its feeder, each of which may last
 * @p round_ms (the feeder's sleep plus the longest it may wait for what it checks).
 */
#define WDTCORE_TIMEOUT_OK(timeout_ms, round_ms) ((timeout_ms) >= WDTCORE_FEEDS_PER_TIMEOUT * (round_ms))

/* What the apps' stop hooks may take together (the Kconfig help of MULTIAPP_WDT_WORKER_MS counts them so). */
#define WDTCORE_STOP_HOOKS_MS 35000

/* What the load and the start of the next app may take. */
#define WDTCORE_LOAD_START_MS 30000

/*
 * The worker's timeout outlasts the longest legal switch: the stop hooks, a stop that ends in the reboot fallback
 * (the stop's own limit twice), then the load and the start.
 */
#define WDTCORE_WORKER_TIMEOUT_OK(timeout_ms, stop_ms) \
	((timeout_ms) >= WDTCORE_STOP_HOOKS_MS + 2 * (stop_ms) + WDTCORE_LOAD_START_MS)

/* How long a job on the worker may wait for something (a stage's sync point): half of the worker's timeout. */
static inline unsigned int wdtcore_cap_wait(unsigned int wait_ms, unsigned int worker_ms)
{
	return wait_ms < worker_ms / 2U ? wait_ms : worker_ms / 2U;
}

/* The start of the HTTP server's reply is a status line with the code 200. */
static inline bool wdtcore_reply_ok(const char *reply, size_t len)
{
	static const char status[] = "HTTP/1.1 200";

	return len >= sizeof(status) - 1 && memcmp(reply, status, sizeof(status) - 1) == 0;
}

#endif /* MULTIAPP_WDTCORE_H_ */
