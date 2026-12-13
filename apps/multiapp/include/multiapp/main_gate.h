/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file
 * The gap between an app's start and its stop in the web build. The host queues a stop that is asked for while an app
 * is still "starting" right behind the start, so multiapp_app_stop() can run before main() has set anything up (or
 * while it does): main() would then start threads and register callbacks of an app that is being unloaded. An app
 * keeps one flag, sets it when main() has run to its end (multiapp_main_done()) and lets its stop hook wait for it
 * first (multiapp_main_wait(); -EBUSY if main() does not end, then the stop fails and the host reboots).
 */

#ifndef MULTIAPP_MAIN_GATE_H_
#define MULTIAPP_MAIN_GATE_H_

#include <errno.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>

/** The longest main() takes to bring an app up, with room to spare. */
#define MULTIAPP_MAIN_WAIT_MS 5000
#define MULTIAPP_MAIN_POLL_MS 10

/** main() has run to its end (on every path): call it just before main() returns. */
static inline void multiapp_main_done(atomic_t *finished)
{
	atomic_set(finished, 1);
}

/** Wait, bounded by MULTIAPP_MAIN_WAIT_MS, until multiapp_main_done(); 0, or -EBUSY on the timeout. */
static inline int multiapp_main_wait(const atomic_t *finished)
{
	for (int waited_ms = 0; !atomic_get(finished); waited_ms += MULTIAPP_MAIN_POLL_MS) {
		if (waited_ms >= MULTIAPP_MAIN_WAIT_MS) {
			return -EBUSY;
		}
		k_msleep(MULTIAPP_MAIN_POLL_MS);
	}
	return 0;
}

#endif /* MULTIAPP_MAIN_GATE_H_ */
