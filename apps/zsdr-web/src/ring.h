/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The ring sender: the stream's TCP segments go straight to the MAC (design: tmp/zsdr-web/ring_design.md). One VRT
 * packet of 1360 sample bytes is one WebSocket frame is one TCP segment of 1388 bytes (a ring node of three of them is
 * one WebSocket message of three RFC 6455 fragments, sent uninterrupted), in a slot of a ring in
 * PSRAM, the checksum partial sum made while the producer copies the samples. A thread builds the headers of the
 * segments (tcpframe.h), sends them with dwmac_send_frames() and runs the retransmission (ring_tcp.h); the TCP
 * stack keeps the receive side and the close (tcp_ext_tx.h) and forwards the acknowledgments.
 */

#ifndef ZSDR_WEB_RING_H_
#define ZSDR_WEB_RING_H_

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include "radio.h"

/* The bounds of ring_detach(), whose sum is the longest it takes: ring.c uses them, stream.c's stop wait adds them. */
#define RING_DRAIN_MS 1000U
#define RING_DRAIN_JOIN_MS (RING_DRAIN_MS + 2000U) /* the thread sends the close reply and ends by itself */
#define RING_FORCE_JOIN_MS 2000 /* then told to stop: it ends within a poll round */
#define RING_CLOSED_WAIT_MS 500 /* the stack's closed callback follows a detaching one at once */
#define RING_CLOSED_SETTLE_MS 2 /* the return path of that callback */
#define RING_DETACH_MAX_MS \
	(RING_DRAIN_JOIN_MS + RING_FORCE_JOIN_MS + RING_CLOSED_WAIT_MS + RING_CLOSED_SETTLE_MS)

#ifdef CONFIG_ZSDR_WEB_RING
/** The connection `ws_sock` (after the WebSocket handshake) takes the ring; 0, or an error: the old path serves it. */
int ring_attach(int ws_sock);

/** The connection ends: send what is queued (the close reply), hand the connection back or abort it. 0, or -EBUSY. */
int ring_detach(void);

/** The module ends: no ring thread, no receive hook, no frame in the MAC's queue. 0, or -EBUSY (not all gone). */
int ring_stop(void);

/** The stream goes through the ring (the producer side below is used instead of stream.c's own buffers). */
bool ring_active(void);

/* the producer (the radio thread), as stream_run_start(), stream_node(), stream_run_end() */
void ring_run_start(const struct radio_state *state, uint64_t boot_index, uint64_t ring_index);
void ring_node(const uint8_t *payload, uint64_t index, bool (*valid)(void *arg), void *arg);
void ring_run_end(void);

/** The control path has something to send (a context is due): wake the thread. */
void ring_kick(void);

/** How long ring_hold(true) waits for the MAC to finish its frames, in ms. */
#define RING_HOLD_MAX_MS 20U

/**
 * For the library's bursts at the 80 MS/s start and the run's verify (zsdr_diag16_cfg::hold, the hook of
 * zsdr_diag16_ring_verify()), which own TCM group 3 for some 40 us: the headers and cells the MAC reads for a frame
 * are there. true: no frame goes to the MAC from now on, and the ones it had are sent and done; 0, or -EBUSY when it did not
 * finish in RING_HOLD_MAX_MS (nothing held then). false: the held frames go. The signature is the hook's.
 */
int ring_hold(bool engage, void *user);

#else

static inline int ring_attach(int ws_sock) { (void)ws_sock; return -ENOTSUP; }
static inline int ring_detach(void) { return 0; }
static inline int ring_stop(void) { return 0; }
static inline bool ring_active(void) { return false; }
static inline void ring_run_start(const struct radio_state *state, uint64_t boot_index, uint64_t ring_index)
{
	(void)state;
	(void)boot_index;
	(void)ring_index;
}
static inline void ring_node(const uint8_t *payload, uint64_t index, bool (*valid)(void *), void *arg)
{
	(void)payload;
	(void)index;
	(void)valid;
	(void)arg;
}
static inline void ring_run_end(void) {}
static inline void ring_kick(void) {}
static inline int ring_hold(bool engage, void *user)
{
	(void)engage;
	(void)user;
	return 0;
}

#endif

#endif
