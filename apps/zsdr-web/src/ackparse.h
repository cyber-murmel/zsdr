/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The receive hook's frame matcher: is this Ethernet frame a pure, in sequence ACK of the attached connection
 * (the ISR fast path claims it) or something for the stack? Pure C, no Zephyr. Tested in tests/unit/zsdr_web_ring.
 */
#ifndef ZSDR_WEB_ACKPARSE_H_
#define ZSDR_WEB_ACKPARSE_H_

#include <stdbool.h>
#include <stdint.h>

#include "ring_tcp.h"

struct ap_conn {
	bool v6;
	uint8_t local_ip[16];  /* ours: the destination of the frames we look at (first 4 bytes for IPv4) */
	uint8_t remote_ip[16]; /* the peer's: their source */
	uint16_t local_port, remote_port;
	bool pseudo_set;  /* set by ap_conn_seal(); ap_parse() passes every frame of a conn that is not sealed */
	uint32_t pseudo;  /* the addresses' part of the TCP checksum */
};

/** Required before ap_parse(), after the addresses are set: sums the pseudo header's addresses once, not per frame. */
void ap_conn_seal(struct ap_conn *conn);

enum ap_res {
	AP_PASS,    /* not ours (not TCP, another connection): the stack gets it */
	AP_FLAGS,   /* the connection's, but not a plain ACK (flags, payload, options): the stack gets it */
	AP_SEQ,     /* a plain ACK of the connection, but seq != rcv_nxt: the stack gets it */
	AP_ACK,     /* a pure in sequence ACK of the connection, *out filled: the hook claims it */
	AP_BADSUM,  /* the connection's, but the TCP checksum is wrong: the stack drops it as before */
};

/**
 * `rcv_nxt`: the stack's receive sequence number, read by the caller for this frame (an argument: `conn` is shared by
 * the MAC's interrupt and the USB network's hook thread, which must not write to it).
 * `frame`, `frame_bytes`: the Ethernet frame from the destination address on, no FCS (it may be padded to 60 bytes: the
 * IP length rules). Claims only: IPv4 with header length 5 (no fragments) or IPv6 with next header TCP, flags
 * exactly ACK, no payload, seq == rcv_nxt, options only NOP, EOL and SACK (up to 4 blocks) with the checksum
 * verified. Timestamps and anything else go to the stack. A `conn` that is not sealed claims nothing (AP_PASS).
 */
enum ap_res ap_parse(const uint8_t *frame, uint16_t frame_bytes, const struct ap_conn *conn, uint32_t rcv_nxt,
			struct rt_ack *out);

#endif
