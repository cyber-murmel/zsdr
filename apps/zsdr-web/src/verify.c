/* SPDX-License-Identifier: GPL-3.0-or-later */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

#include <zsdr/zsdr_diag16.h>
#include <zsdr/zsdr_place.h>

#include "ring.h"
#include "verify.h"

#ifdef CONFIG_ZSDR_WEB_RX80_VERIFY

LOG_MODULE_DECLARE(radio);

/* interrupt frames land on the helper's stack too (vrt_49_2: a test thread of 1 KiB lost the ring in half the boots) */
#define STACK_BYTES 4096
#define PRIO        K_PRIO_PREEMPT(3)
/*
 * How long the sink waits for the answer before it takes the run unchecked, and how long ws_verify_settle() waits for
 * the thread: the worst case of zsdr_diag16_ring_verify(), ZSDR_DIAG16_VERIFY_TRIES tries that compare (213 ms at the
 * most measured in vrt_49_2, 300 taken) and the rest spoilt by the timing (the hold's longest wait and a few ms).
 */
#define COMPARE_MS 300U
#define SPOILT_MS  (RING_HOLD_MAX_MS + 10U)
#define WAIT_MS    (ZSDR_DIAG16_VERIFY_TRIES * COMPARE_MS + \
		    (ZSDR_DIAG16_VERIFY_ATTEMPTS - ZSDR_DIAG16_VERIFY_TRIES) * SPOILT_MS)
/* a request in progress finishes before the helper sees the quit */
#define QUIT_JOIN_MS (WAIT_MS + 1000U)

ZSDR_STACK_DEFINE(zsdr_web_verify_stack, STACK_BYTES);
#if defined(MULTIAPP_NAME) && defined(CONFIG_ZSDR_DIAG16_WIDE4)
/* the thread object of the bursts' caller is outside TCM group 3 (the host defines it), as its stack (place.h) */
ZSDR_RAM_BUF_DEFINE(struct k_thread, helper, , __alignof__(struct k_thread));
#else
static struct k_thread helper;
#endif
ZSDR_BUF_DEFINE(BULK, uint8_t, zsdr_web_verify_scratch, [ZSDR_DIAG16_VERIFY_SCRATCH], 4, NOINIT);
static K_SEM_DEFINE(request, 0, 1);

/*
 * OFF: no check; ARMED: an 80 MS/s run, not asked yet; BUSY: the helper has the request; DONE: answered, the sink has
 * not taken it. The helper's move to DONE and the sink's timeout (to OFF) are compare-and-swaps: one of them wins.
 */
enum { OFF, ARMED, BUSY, DONE };
static atomic_t state;
/* a request is with the helper (set by the sink before it gives the semaphore, cleared by the helper) */
static atomic_t helper_busy;
static atomic_t quit;
static bool thread_started;
static atomic_t verdict_wrong;
static int64_t asked_ms;
static unsigned int run_edge;
static unsigned int run_lsb;
static bool wrong_run;

static void verify_once(void)
{
	struct zsdr_diag16_verify result = {0};
	const int ret = zsdr_diag16_ring_verify(zsdr_web_verify_scratch, sizeof(zsdr_web_verify_scratch), ring_hold, NULL,
						&result);
	const bool wrong = ret == -EIO;

	if (wrong) {
		LOG_WRN("ring: 80 MS/s run on edge %u is NOT the engine's (%u of %u samples wrong at best, %u tries compared, "
			"%u skipped)", run_edge, result.bad, ZSDR_DIAG16_VERIFY_REF, result.tried, result.skipped);
	} else if (ret == 0 && result.verified) {
		LOG_INF("ring: 80 MS/s run verified against the engine (edge %u, lsb %u, %u tries, %u skipped)", run_edge,
			run_lsb, result.tried, result.skipped);
	} else {
		LOG_WRN("ring: 80 MS/s run not verified (%d, %u tries compared, %u skipped): it goes on", ret, result.tried,
			result.skipped);
	}
	atomic_set(&verdict_wrong, wrong);
	if (!atomic_cas(&state, BUSY, DONE)) {
		LOG_WRN("ring: the check of an 80 MS/s run answered after its run ended or the wait was over: discarded");
	}
}

static void helper_main(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	for (;;) {
		(void)k_sem_take(&request, K_FOREVER);
		if (atomic_get(&quit) != 0) {
			return;
		}
		verify_once();
		atomic_clear(&helper_busy);
	}
}

int ws_verify_start(void)
{
	if (thread_started) {
		return 0;
	}
	atomic_clear(&quit);
	atomic_clear(&helper_busy);
	atomic_set(&state, OFF);
	/* a host object: it outlives an unload, so the thread of the last load is still in it */
	memset(&helper, 0, sizeof(helper));
	k_thread_create(&helper, zsdr_web_verify_stack, K_THREAD_STACK_SIZEOF(zsdr_web_verify_stack), helper_main, NULL, NULL,
			NULL, PRIO, 0, K_FOREVER);
	k_thread_name_set(&helper, "ws_verify");
#if defined(CONFIG_SMP) && defined(CONFIG_SCHED_CPU_MASK)
	/* PSRAM: CPU 0 (the radio thread, on CPU 1 for the PIE unit, is the sink's) */
	(void)k_thread_cpu_pin(&helper, 0);
#endif
	thread_started = true;
	k_thread_start(&helper);
	return 0;
}

int ws_verify_end(void)
{
	int ret;

	if (!thread_started) {
		return 0;
	}
	atomic_set(&quit, 1);
	k_sem_give(&request);
	ret = k_thread_join(&helper, K_MSEC(QUIT_JOIN_MS));
	if (ret == 0) {
		thread_started = false;
	}
	return ret;
}

void ws_verify_arm(bool wide)
{
	/* a request of the last run that the helper is still on cannot be shared: this run goes on unchecked */
	const bool busy = wide && atomic_get(&helper_busy) != 0;

	if (busy) {
		LOG_WRN("ring: the check of the last 80 MS/s run is still going: this run goes on unchecked");
	}
	wrong_run = false;
	atomic_set(&state, wide && !busy ? ARMED : OFF);
}

static enum ws_verify_step ask(void)
{
	struct zsdr_diag16_mode mode;

	(void)zsdr_diag16_mode_get(&mode);
	run_edge = mode.sync_edge;
	run_lsb = mode.lsb;
	asked_ms = k_uptime_get();
	atomic_set(&helper_busy, 1);
	atomic_set(&state, BUSY);
	k_sem_give(&request);
	return WS_VERIFY_WAIT;
}

static enum ws_verify_step take_answer(void)
{
	if (atomic_get(&verdict_wrong) != 0) {
		wrong_run = true;
		return WS_VERIFY_STOP;
	}
	atomic_set(&state, OFF);
	return WS_VERIFY_GO;
}

enum ws_verify_step ws_verify_step(void)
{
	switch (atomic_get(&state)) {
	case ARMED:
		return ask();
	case BUSY:
		if (k_uptime_get() - asked_ms > (int64_t)WAIT_MS && atomic_cas(&state, BUSY, OFF)) {
			LOG_WRN("ring: the check of the 80 MS/s run did not answer in %u ms: the run goes on unchecked", WAIT_MS);
			return WS_VERIFY_GO;
		}
		return WS_VERIFY_WAIT;
	case DONE:
		return take_answer();
	default:
		return WS_VERIFY_GO;
	}
}

void ws_verify_settle(void)
{
	/* the run is over: an answer that has not come is of no use (the helper's move to DONE fails, it says so) */
	(void)atomic_cas(&state, BUSY, OFF);
	for (unsigned int ms = 0U; ms < WAIT_MS && atomic_get(&helper_busy) != 0; ms++) {
		k_msleep(1);
	}
	if (atomic_get(&helper_busy) != 0) {
		LOG_WRN("ring: the check of the 80 MS/s run is still going %u ms after the run", WAIT_MS);
	}
	/* an answer that came after the sink's last node of the run is not a verdict on a start */
	(void)atomic_cas(&state, DONE, OFF);
}

bool ws_verify_take_wrong(unsigned int *edge)
{
	const bool wrong = wrong_run;

	wrong_run = false;
	*edge = run_edge;
	return wrong;
}

#endif /* CONFIG_ZSDR_WEB_RX80_VERIFY */
