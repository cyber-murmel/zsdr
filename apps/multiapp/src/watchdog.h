/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The web build's watchdog (src/watchdog.c, doc/apps/multiapp/web-build.md "Watchdog"). Without
 * CONFIG_MULTIAPP_WEB_WATCHDOG the functions do nothing.
 */

#ifndef MULTIAPP_WATCHDOG_H_
#define MULTIAPP_WATCHDOG_H_

#include <zephyr/shell/shell.h>

#if defined(CONFIG_MULTIAPP_WEB_WATCHDOG)

/* Print what ended the previous boot, if it was a watchdog; early in main(), before anything else runs. */
void multiapp_wdt_report_reset(void);

/* Arm the watchdog: the CPU 0 feeder, the HTTP probe and the worker's channel. After the HTTP server started. */
void multiapp_wdt_start(void);

/* The worker (src/apps.c) is alive: when idle every second, and as a job begins. */
void multiapp_wdt_worker_feed(void);

/* A reboot is scheduled: the worker stops feeding, so that a reboot that never comes still ends in a reset. */
void multiapp_wdt_worker_retire(void);

#if defined(CONFIG_MULTIAPP_WEB_TEST)
/* `multiapp wdt_test cpu0|worker|tick`: hang that part on purpose, the board must reset. */
int multiapp_wdt_test(const struct shell *sh, size_t argc, char **argv);
#endif

#else

static inline void multiapp_wdt_report_reset(void)
{
}

static inline void multiapp_wdt_start(void)
{
}

static inline void multiapp_wdt_worker_feed(void)
{
}

static inline void multiapp_wdt_worker_retire(void)
{
}

#endif

#endif /* MULTIAPP_WATCHDOG_H_ */
