/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * From the ring to the WebSocket: the radio thread's sink packs the nodes into VRT packets in messages of four
 * (pack.h) in a pool of buffers, a sender thread writes them to the client's socket with a context packet when the
 * settings changed and once a second.
 */

#ifndef ZSDR_WEB_STREAM_H_
#define ZSDR_WEB_STREAM_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/sys/atomic.h>

#include "radio.h"

/* the radio thread's side */

/** A run of the ring starts with the settings `state`; its first node is the sample `boot_index` of the boot's time
 * and `ring_index` of the ring; the nodes' indices of stream_node() are the ring's. */
void stream_run_start(const struct radio_state *state, uint64_t boot_index, uint64_t ring_index);

/**
 * One node of the ring: `payload` (ZSDR_DIAG16_PAYLOAD bytes), `index` its first sample, `valid` asks after the copy.
 */
void stream_node(const uint8_t *payload, uint64_t index, bool (*valid)(void *arg), void *arg);

/** The run ended: the partial message goes out. */
void stream_run_end(void);

/* the context packet and the lock that orders it behind the control path's replies, for the ring sender (ring.c) */
#define STREAM_CTX_WORDS 80U
#define STREAM_CTX_PERIOD_MS 1000

struct k_mutex;
extern struct k_mutex stream_tx_lock;
/** Set by the control path after a change: a context is due. */
extern atomic_t stream_ctx_req;

/** The context packet for `state` into `words`: their number, or an error. */
int stream_context(const struct radio_state *state, bool changed, uint8_t *count, uint32_t *words, size_t nwords);

/* the connection's side */

/**
 * The client at `sock` takes the stream; one at a time (-EBUSY). A thread serves the connection (control messages,
 * the stream) and unregisters the socket at its end.
 */
int stream_accept(int sock);

/** Whether a client holds the stream; if so, its address in `who`. */
bool stream_in_use(char *who, size_t size);

/**
 * No new client from here on; the live one is closed and its threads (connection, sender, ring) end and are joined.
 * 0, or the join's error (the connection thread still runs).
 */
int stream_stop(void);

#endif
