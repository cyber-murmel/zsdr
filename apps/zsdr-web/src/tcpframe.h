/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The Ethernet/IP/TCP headers of the ring sender's segments: a template per connection, stamped per segment with
 * the sequence numbers, the lengths and the checksums, the TCP checksum from a cached sum of the payload (the
 * producer's fused copy and sum). Pure functions (no Zephyr), tested in tests/unit/zsdr_web_ring.
 *
 * A "sum" is the plain 16 bit ones' complement sum of big endian words (a trailing odd byte is the high byte of a
 * word), not complemented, in a uint64_t that may be unfolded. 0 and 0xffff are the same sum.
 */
#ifndef ZSDR_WEB_TCPFRAME_H_
#define ZSDR_WEB_TCPFRAME_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TF_ETH_LEN  14U
#define TF_IP4_LEN  20U
#define TF_IP6_LEN  40U
#define TF_TCP_LEN  20U
#define TF_HDR4_LEN (TF_ETH_LEN + TF_IP4_LEN + TF_TCP_LEN) /* 54 */
#define TF_HDR6_LEN (TF_ETH_LEN + TF_IP6_LEN + TF_TCP_LEN) /* 74 */

#define TF_FIN 0x01U
#define TF_SYN 0x02U
#define TF_RST 0x04U
#define TF_PSH 0x08U
#define TF_ACK 0x10U

/* the trailer word of a VRT data packet: sample loss indicator and its enable bit (vrt_trailer_word()) */
#define TF_TRAILER_LOSS 0x01001000U

/** The sum of `length_bytes` bytes (RFC 1071), to be added to other sums. */
uint64_t cs_sum(const void *buf, size_t length_bytes);

/** A sum folded to 16 bits (end around carry). */
uint16_t cs_fold(uint64_t sum);

/** The checksum field for a sum: the complement of the folded sum. */
uint16_t cs_finish(uint64_t sum);

/**
 * RFC 1624 equation 3: the checksum `checksum` (complemented form) after the 16 bit word `old` of the data
 * became `now`.
 * Equals recomputation except that 0x0000 and 0xffff may swap (data summing to 0 or 0xffff are the same sum).
 */
uint16_t cs_update16(uint16_t checksum, uint16_t old, uint16_t now);

/** The same for a 32 bit word (two 16 bit words, high first). */
uint16_t cs_update32(uint16_t checksum, uint32_t old, uint32_t now);

/** The same on a sum (uncomplemented): the sum of the data after a 32 bit word of it changed. Returns a folded sum. */
uint64_t cs_sum_replace32(uint64_t sum, uint32_t old, uint32_t now);

/** The TCP checksum of a whole segment (`tcp`, `tcp_len_bytes` bytes, checksum field as it is), for IPv4 or IPv6. */
uint16_t tf_tcp_checksum(const uint8_t *src_ip, const uint8_t *dst_ip, bool is_ipv6, const uint8_t *tcp,
			 size_t tcp_len_bytes);

/** The pseudo header's part of the TCP checksum that does not depend on the segment: addresses and protocol (the
 * length is added by tf_tcp_checksum_pseudo()). A connection computes it once. */
uint64_t tf_pseudo_sum(const uint8_t *src_ip, const uint8_t *dst_ip, bool is_ipv6);

/** tf_tcp_checksum() with the pseudo header's sum from tf_pseudo_sum(). */
uint16_t tf_tcp_checksum_pseudo(uint64_t pseudo_sum, const uint8_t *tcp, size_t tcp_len_bytes);

struct tf_tmpl {
	uint8_t hdr[TF_HDR6_LEN];
	uint8_t len; /* TF_HDR4_LEN or TF_HDR6_LEN */
	bool v6;
	uint32_t ip_base;  /* IPv4: sum of the constant words of the header */
	uint32_t tcp_base; /* sum of the pseudo header addresses, protocol, ports and data offset */
};

/** Addresses are 4 bytes (IPv4) or 16 bytes (IPv6), in network order; the ports in host order. */
void tf_tmpl_init(struct tf_tmpl *tmpl, const uint8_t dst_mac[6], const uint8_t src_mac[6], bool is_ipv6,
		  const uint8_t *src_ip, const uint8_t *dst_ip, uint16_t sport, uint16_t dport);

/**
 * Write the headers of a segment of `payload_bytes` payload bytes, whose sum is `paysum`, to `out` (tmpl->len bytes).
 * `ip_id` is the IPv4 identification (ignored for IPv6). Returns the header length.
 */
size_t tf_stamp(const struct tf_tmpl *tmpl, uint8_t *out, uint32_t seq, uint32_t ack, uint16_t win, uint8_t flags,
		uint16_t payload_bytes, uint64_t paysum, uint16_t ip_id);

/**
 * Set the sample loss indicator in the trailer (last 4 bytes) of the VRT packet that ends the TCP payload
 * `payload` of `payload_bytes` bytes, and fix `*sum` by RFC 1624. Returns false if it was set already or
 * `payload_bytes` is odd (the sum could not be fixed by words).
 */
bool tf_mark_loss(uint8_t *payload, uint16_t payload_bytes, uint64_t *sum);

/**
 * The cache lines of `line_bytes` (a power of two) that hold the trailer tf_mark_loss() writes: they start at
 * `*first` and are `*bytes` long. A sender that sets the loss bit in the cache writes exactly this range back
 * before the MAC reads the segment.
 */
void tf_trailer_lines(uintptr_t payload, uint16_t payload_bytes, uintptr_t line_bytes, uintptr_t *first, size_t *bytes);

#endif
