/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The single client slot of the stream, newest client wins. The connection thread serves one client at a time. A client
 * that arrives while another is live evicts it: it waits as the one pending socket, the connection thread picks it up
 * when the old teardown is complete. A further arrival replaces the pending one, which never started. Nothing here
 * blocks, so the HTTP server thread can call it.
 */
#ifndef ZSDR_WEB_SLOT_H
#define ZSDR_WEB_SLOT_H

#include <stdbool.h>

#include <zephyr/kernel.h>

#define SLOT_NO_SOCKET (-1)

enum slot_state {
	SLOT_IDLE,  /* no connection thread work */
	SLOT_LIVE,  /* a client is served or torn down */
	SLOT_HUNG,  /* a teardown did not finish: no new client until a reboot */
};

enum slot_action {
	SLOT_START,  /* idle: the caller starts the connection thread with the socket */
	SLOT_PENDED, /* the socket waits for the connection thread; the old client is told to leave */
	SLOT_REFUSED, /* the teardown hangs: the caller closes the socket */
};

struct slot {
	struct k_spinlock lock;
	enum slot_state state;
	int pending_sock;
	bool evict;
};

void slot_init(struct slot *slot);

/*
 * A new client. *displaced_sock gets the pending socket this one replaced (the caller closes it) or SLOT_NO_SOCKET.
 */
enum slot_action slot_offer(struct slot *slot, int sock, int *displaced_sock);

/* the live client has been asked to leave (set by slot_offer, cleared when the next client starts) */
bool slot_evicted(struct slot *slot);

/* the teardown is complete: true and *sock set when a pending client takes over, else the slot is idle */
bool slot_next(struct slot *slot, int *sock);

/* the teardown does not end: returns the pending socket to close, or SLOT_NO_SOCKET */
int slot_hang(struct slot *slot);

/* a client is held or being torn down (the sink drops nodes when not) */
bool slot_is_busy(struct slot *slot);

#endif
