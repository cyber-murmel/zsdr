/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * From the ring to the WebSocket: the radio thread's sink packs the nodes into VRT packets in messages of eight
 * (pack.h) in a pool of buffers, a sender thread writes them to the client's socket with a context packet when the
 * settings changed and once a second.
 */

#ifndef WEBSDR_STREAM_H_
#define WEBSDR_STREAM_H_

#include <stdbool.h>
#include <stdint.h>

#include "radio.h"

/* the radio thread's side */

/** A run of the ring starts with the settings `state`; its first node is the sample `boot_index` of the boot's time
 * and `ring_index` of the ring; the nodes' indices of stream_node() are the ring's. */
void stream_run_start(const struct radio_state *state, uint64_t boot_index, uint64_t ring_index);

/** One node of the ring: `payload` (ZSDR_DIAG16_PAYLOAD bytes), `index` its first sample, `valid` asks after the copy. */
void stream_node(const uint8_t *payload, uint64_t index, bool (*valid)(void *arg), void *arg);

/** The run ended: the partial message goes out. */
void stream_run_end(void);

/* the connection's side */

/**
 * The client at `sock` takes the stream; one at a time (-EBUSY). A thread serves the connection (control messages,
 * the stream) and unregisters the socket at its end.
 */
int stream_accept(int sock);

#endif
