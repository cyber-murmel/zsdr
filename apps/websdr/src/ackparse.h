/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The receive hook's frame matcher: is this Ethernet frame a pure, in sequence ACK of the attached connection
 * (the ISR fast path claims it) or something for the stack? Pure C, no Zephyr. Tested in tests/unit/websdr_ring.
 */
#ifndef WEBSDR_ACKPARSE_H_
#define WEBSDR_ACKPARSE_H_

#include <stdbool.h>
#include <stdint.h>

#include "ring_tcp.h"

struct ap_conn {
	bool v6;
	uint8_t local_ip[16];  /* ours: the destination of the frames we look at (first 4 bytes for IPv4) */
	uint8_t remote_ip[16]; /* the peer's: their source */
	uint16_t local_port, remote_port;
	uint32_t rcv_nxt; /* the stack's receive sequence number: only seq == rcv_nxt is claimed */
	bool pseudo_set;  /* pseudo is valid (ap_conn_seal()); else ap_parse() sums the addresses per frame */
	uint32_t pseudo;  /* the addresses' part of the TCP checksum */
};

/** After the addresses are set: the sum of the pseudo header's addresses is computed once, not per frame. */
void ap_conn_seal(struct ap_conn *conn);

enum ap_res {
	AP_PASS,    /* not ours (not TCP, another connection): the stack gets it */
	AP_FLAGS,   /* the connection's, but not a plain ACK (flags, payload, options): the stack gets it */
	AP_SEQ,     /* a plain ACK of the connection, but seq != rcv_nxt: the stack gets it */
	AP_ACK,     /* a pure in sequence ACK of the connection, *out filled: the hook claims it */
	AP_BADSUM,  /* the connection's, but the TCP checksum is wrong: the stack drops it as before */
};

/**
 * `frame`, `frame_bytes`: the Ethernet frame from the destination address on, no FCS (it may be padded to 60 bytes: the
 * IP length rules). Claims only: IPv4 with header length 5 (no fragments) or IPv6 with next header TCP, flags
 * exactly ACK, no payload, seq == rcv_nxt, options only NOP, EOL and SACK (up to 4 blocks) with the checksum
 * verified. Timestamps and anything else go to the stack.
 */
enum ap_res ap_parse(const uint8_t *frame, uint16_t frame_bytes, const struct ap_conn *conn, struct rt_ack *out);

#endif
