/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The single client slot of the stream. A client that arrives while the previous one is already being torn down
 * (its socket reset or closed, the cleanup not finished) waits for the end of that teardown instead of being
 * refused; a client that arrives while the previous one is live is refused at once.
 */
#ifndef WEBSDR_SLOT_H
#define WEBSDR_SLOT_H

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>

struct slot {
	atomic_t busy;
	atomic_t closing;
	struct k_sem freed;
};

void slot_init(struct slot *s);

/* 0: the slot is taken. -EBUSY: a live client holds it, or its teardown outlasted wait_ms. */
int slot_acquire(struct slot *s, k_timeout_t wait);

/* the holder's socket is gone: its teardown has begun */
void slot_closing(struct slot *s);

/* the holder's teardown is complete: the slot is free and a waiting client is woken */
void slot_release(struct slot *s);

bool slot_is_busy(const struct slot *s);

#endif
