/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "slot.h"

void slot_init(struct slot *s)
{
	s->state = SLOT_IDLE;
	s->pending_sock = SLOT_NO_SOCKET;
	s->evict = false;
}

enum slot_action slot_offer(struct slot *s, int sock, int *displaced_sock)
{
	k_spinlock_key_t key = k_spin_lock(&s->lock);
	enum slot_action action;

	*displaced_sock = SLOT_NO_SOCKET;
	if (s->state == SLOT_HUNG) {
		action = SLOT_REFUSED;
	} else if (s->state == SLOT_IDLE) {
		s->state = SLOT_LIVE;
		s->evict = false;
		action = SLOT_START;
	} else {
		*displaced_sock = s->pending_sock;
		s->pending_sock = sock;
		s->evict = true;
		action = SLOT_PENDED;
	}
	k_spin_unlock(&s->lock, key);
	return action;
}

bool slot_evicted(struct slot *s)
{
	k_spinlock_key_t key = k_spin_lock(&s->lock);
	bool evict = s->evict;

	k_spin_unlock(&s->lock, key);
	return evict;
}

bool slot_next(struct slot *s, int *sock)
{
	k_spinlock_key_t key = k_spin_lock(&s->lock);
	bool taken = s->pending_sock != SLOT_NO_SOCKET;

	s->evict = false;
	if (taken) {
		*sock = s->pending_sock;
		s->pending_sock = SLOT_NO_SOCKET;
	} else {
		s->state = SLOT_IDLE;
	}
	k_spin_unlock(&s->lock, key);
	return taken;
}

int slot_hang(struct slot *s)
{
	k_spinlock_key_t key = k_spin_lock(&s->lock);
	int pending_sock = s->pending_sock;

	s->state = SLOT_HUNG;
	s->pending_sock = SLOT_NO_SOCKET;
	k_spin_unlock(&s->lock, key);
	return pending_sock;
}

bool slot_is_busy(struct slot *s)
{
	return s->state != SLOT_IDLE;
}
