/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file
 * The bookkeeping of the start/stop jobs of the multiapp host (src/apps.c), without Zephyr, so that the host
 * tests (tests/host/test_multiapp_jobs.py) run the same code: which job may be queued, what the state of each app
 * is while jobs wait or run, what a job does when its turn comes (the app it meant may no longer be the one that
 * runs), and the error an app's last job ended with.
 *
 * The caller serialises the calls (apps.c holds a spinlock). Apps are numbered 0..count-1 (the order of the
 * embedded table); an app that is loaded is named by its number too, or JOBS_NONE.
 */

#ifndef MULTIAPP_JOBTABLE_H_
#define MULTIAPP_JOBTABLE_H_

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define JOBS_APPS_MAX 32
#define JOBS_NONE     (-1)

/* The values of enum multiapp_state (src/apps.h), which this header does not include. */
#define JOBS_STOPPED  0
#define JOBS_STARTING 1
#define JOBS_RUNNING  2
#define JOBS_STOPPING 3

enum jobs_op {
	JOBS_OP_RUN,
	JOBS_OP_STOP,
};

/* What a job does when it begins. */
enum jobs_plan {
	/* Start the app (a switch, if another runs). */
	JOBS_PLAN_RUN,
	/* Nothing to do: the app runs already. */
	JOBS_PLAN_DONE_RUNNING,
	/* End the app that runs. */
	JOBS_PLAN_STOP,
	/* Nothing to do: the app a stop meant does not run (another one may; it is left alone). */
	JOBS_PLAN_DONE_NOT_LOADED,
	/* The app that would be stopped has a client now and the job did not say force. */
	JOBS_PLAN_REFUSE_IN_USE,
	/* A reboot is scheduled: the next boot decides what runs, so the job queued before it does nothing. */
	JOBS_PLAN_REFUSE_CLOSED,
};

struct jobs_slot {
	uint8_t queued_run;
	uint8_t queued_stop;
	bool starting;
	bool stopping;
	int error;
};

struct jobs_table {
	struct jobs_slot slot[JOBS_APPS_MAX];
	size_t count;
	size_t depth;
	size_t queued;
	/* A reboot is scheduled: the next boot decides what runs, a job now would be lost or fight it. */
	bool closed;
};

static inline void jobs_init(struct jobs_table *table, size_t count, size_t depth)
{
	*table = (struct jobs_table){.count = count > JOBS_APPS_MAX ? JOBS_APPS_MAX : count, .depth = depth};
}

/* A job meant for app @p app (JOBS_NONE: "the one that runs") is queued; -EBUSY if the queue is full. */
static inline int jobs_announce(struct jobs_table *table, enum jobs_op operation, int app, int loaded)
{
	int target = operation == JOBS_OP_STOP && app == JOBS_NONE ? loaded : app;

	if (table->closed) {
		return -ESHUTDOWN;
	}
	if (table->queued >= table->depth) {
		return -EBUSY;
	}
	table->queued++;
	if (target == JOBS_NONE || (size_t)target >= table->count) {
		return 0;
	}
	table->slot[target].error = 0;
	if (operation == JOBS_OP_RUN) {
		table->slot[target].queued_run++;
	} else {
		table->slot[target].queued_stop++;
	}
	return 0;
}

/* The job could not be put in the queue after all: take the announcement back. */
static inline void jobs_withdraw(struct jobs_table *table, enum jobs_op operation, int app, int loaded)
{
	int target = operation == JOBS_OP_STOP && app == JOBS_NONE ? loaded : app;
	struct jobs_slot *slot;

	if (table->queued > 0U) {
		table->queued--;
	}
	if (target == JOBS_NONE || (size_t)target >= table->count) {
		return;
	}
	slot = &table->slot[target];
	if (operation == JOBS_OP_RUN && slot->queued_run > 0U) {
		slot->queued_run--;
	} else if (operation == JOBS_OP_STOP && slot->queued_stop > 0U) {
		slot->queued_stop--;
	}
}

/*
 * The job's turn. @p app is the app the job names (JOBS_NONE for a stop of "whatever runs"), @p loaded the one
 * that runs now, @p in_use whether it has a client, @p force whether the job overrides that. @p restart: a run of
 * the app that runs loads it again (the shell's "multiapp run", which is how a newly copied file is taken); without
 * it that run is done already (a web request). Takes the job off the queue count and marks the work as under way;
 * jobs_finish() ends it. A job refused for a client, or because a reboot is scheduled, leaves the app's error
 * for the page (-EADDRINUSE) or nothing (the reboot decides).
 */
static inline enum jobs_plan jobs_begin(struct jobs_table *table, enum jobs_op operation, int app, int loaded,
					bool in_use, bool force, bool restart)
{
	int target = operation == JOBS_OP_STOP && app == JOBS_NONE ? loaded : app;
	struct jobs_slot *slot = NULL;

	if (table->queued > 0U) {
		table->queued--;
	}
	if (target != JOBS_NONE && (size_t)target < table->count) {
		slot = &table->slot[target];
		if (operation == JOBS_OP_RUN && slot->queued_run > 0U) {
			slot->queued_run--;
		} else if (operation == JOBS_OP_STOP && slot->queued_stop > 0U) {
			slot->queued_stop--;
		}
	}
	if (table->closed) {
		return JOBS_PLAN_REFUSE_CLOSED;
	}
	if (operation == JOBS_OP_RUN && app != JOBS_NONE && app == loaded && !restart) {
		if (slot != NULL) {
			slot->error = 0;
		}
		return JOBS_PLAN_DONE_RUNNING;
	}
	if (operation == JOBS_OP_STOP && (loaded == JOBS_NONE || target != loaded)) {
		return JOBS_PLAN_DONE_NOT_LOADED;
	}
	if (loaded != JOBS_NONE && in_use && !force) {
		if (slot != NULL) {
			slot->error = -EADDRINUSE;
		}
		return JOBS_PLAN_REFUSE_IN_USE;
	}
	if (slot != NULL) {
		slot->starting = operation == JOBS_OP_RUN;
		slot->stopping = operation == JOBS_OP_STOP;
	}
	return operation == JOBS_OP_RUN ? JOBS_PLAN_RUN : JOBS_PLAN_STOP;
}

/* The job ended with @p result (negative: an error, remembered for @p app until it is started again). */
static inline void jobs_finish(struct jobs_table *table, int app, int result)
{
	struct jobs_slot *slot;

	if (app == JOBS_NONE || (size_t)app >= table->count) {
		return;
	}
	slot = &table->slot[app];
	slot->starting = false;
	slot->stopping = false;
	slot->error = result < 0 ? result : 0;
}

/* A start that the boot made (after a reboot into the app) failed or not: the page shows it. */
static inline void jobs_note_boot(struct jobs_table *table, int app, int result)
{
	if (app == JOBS_NONE || (size_t)app >= table->count) {
		return;
	}
	table->slot[app].error = result < 0 ? result : 0;
}

/* The state of @p app; @p loaded is the app that runs now. */
static inline int jobs_state(const struct jobs_table *table, int app, int loaded)
{
	const struct jobs_slot *slot;

	if (app == JOBS_NONE || (size_t)app >= table->count) {
		return JOBS_STOPPED;
	}
	slot = &table->slot[app];
	if (slot->stopping || (slot->queued_stop > 0U && app == loaded)) {
		return JOBS_STOPPING;
	}
	/* The app is loaded before its main() has started: it runs once the start job is done. */
	if (app == loaded && !slot->starting) {
		return JOBS_RUNNING;
	}
	if (slot->starting || slot->queued_run > 0U) {
		return JOBS_STARTING;
	}
	return JOBS_STOPPED;
}

static inline int jobs_error(const struct jobs_table *table, int app)
{
	return app == JOBS_NONE || (size_t)app >= table->count ? 0 : table->slot[app].error;
}

/* No job is taken from now on (a reboot is scheduled). */
static inline void jobs_close(struct jobs_table *table)
{
	table->closed = true;
}

#endif /* MULTIAPP_JOBTABLE_H_ */
