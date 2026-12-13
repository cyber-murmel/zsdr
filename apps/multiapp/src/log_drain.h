/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Deferred log messages keep the address of their format string and of any %s argument: for an extension these
 * point into its regions. Before the regions are freed, no message of the log core nor of the shell's log backend
 * (which queues every message again for its own thread) may be left.
 */
#ifndef MULTIAPP_LOG_DRAIN_H_
#define MULTIAPP_LOG_DRAIN_H_

#include <zephyr/kernel.h>

/* How long an unload waits for the messages: the shell's queue empties at the speed of its transport. */
#define MULTIAPP_LOG_DRAIN_MS 3000

/**
 * Wait until the log core and every enabled shell log backend hold no message, not even one being printed.
 *
 * @param is_blocked Tells whether a shell thread waits for this unload and so cannot print its shell's queue (the
 *        one that asked for the stop, or one queued behind it), or NULL. The queue of such a shell is printed here
 *        instead; any other is left to its own thread.
 * @param bound_ms How long to wait.
 * @return 0, or -EBUSY when messages are left after bound_ms: the caller must not free the regions then.
 */
int multiapp_log_drain(bool (*is_blocked)(k_tid_t thread), int bound_ms);

#endif
