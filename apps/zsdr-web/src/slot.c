/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "slot.h"

void slot_init(struct slot *slot)
{
	slot->state = SLOT_IDLE;
	slot->pending_sock = SLOT_NO_SOCKET;
	slot->evict = false;
}

enum slot_action slot_offer(struct slot *slot, int sock, int *displaced_sock)
{
	k_spinlock_key_t key = k_spin_lock(&slot->lock);
	enum slot_action action;

	*displaced_sock = SLOT_NO_SOCKET;
	if (slot->state == SLOT_HUNG) {
		action = SLOT_REFUSED;
	} else if (slot->state == SLOT_IDLE) {
		slot->state = SLOT_LIVE;
		slot->evict = false;
		action = SLOT_START;
	} else {
		*displaced_sock = slot->pending_sock;
		slot->pending_sock = sock;
		slot->evict = true;
		action = SLOT_PENDED;
	}
	k_spin_unlock(&slot->lock, key);
	return action;
}

bool slot_evicted(struct slot *slot)
{
	k_spinlock_key_t key = k_spin_lock(&slot->lock);
	bool evict = slot->evict;

	k_spin_unlock(&slot->lock, key);
	return evict;
}

bool slot_next(struct slot *slot, int *sock)
{
	k_spinlock_key_t key = k_spin_lock(&slot->lock);
	bool taken = slot->pending_sock != SLOT_NO_SOCKET;

	slot->evict = false;
	if (taken) {
		*sock = slot->pending_sock;
		slot->pending_sock = SLOT_NO_SOCKET;
	} else {
		slot->state = SLOT_IDLE;
	}
	k_spin_unlock(&slot->lock, key);
	return taken;
}

int slot_hang(struct slot *slot)
{
	k_spinlock_key_t key = k_spin_lock(&slot->lock);
	int pending_sock = slot->pending_sock;

	slot->state = SLOT_HUNG;
	slot->pending_sock = SLOT_NO_SOCKET;
	k_spin_unlock(&slot->lock, key);
	return pending_sock;
}

bool slot_is_busy(struct slot *slot)
{
	return slot->state != SLOT_IDLE;
}
