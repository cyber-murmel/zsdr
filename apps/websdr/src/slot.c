/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <errno.h>

#include "slot.h"

void slot_init(struct slot *s)
{
	atomic_set(&s->busy, 0);
	atomic_set(&s->closing, 0);
	k_sem_init(&s->freed, 0, 1);
}

int slot_acquire(struct slot *s, k_timeout_t wait)
{
	if (atomic_cas(&s->busy, 0, 1)) {
		atomic_set(&s->closing, 0);
		k_sem_reset(&s->freed);
		return 0;
	}
	if (atomic_get(&s->closing) == 0) {
		return -EBUSY;
	}
	/* the old client is being torn down: its release gives the semaphore */
	if (k_sem_take(&s->freed, wait) != 0) {
		return -EBUSY;
	}
	if (!atomic_cas(&s->busy, 0, 1)) {
		return -EBUSY; /* another new client was faster */
	}
	atomic_set(&s->closing, 0);
	return 0;
}

void slot_closing(struct slot *s)
{
	atomic_set(&s->closing, 1);
}

void slot_release(struct slot *s)
{
	atomic_set(&s->busy, 0);
	k_sem_give(&s->freed);
}

bool slot_is_busy(const struct slot *s)
{
	return atomic_get(&s->busy) != 0;
}
