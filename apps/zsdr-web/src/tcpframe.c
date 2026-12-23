/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <string.h>

#include <zephyr/toolchain.h>

#include "tcpframe.h"
#include "ws_isr.h"

static ALWAYS_INLINE void put16(uint8_t *bytes, uint16_t value)
{
	bytes[0] = (uint8_t)(value >> 8);
	bytes[1] = (uint8_t)value;
}

static ALWAYS_INLINE void put32(uint8_t *bytes, uint32_t value)
{
	put16(bytes, (uint16_t)(value >> 16));
	put16(bytes + 2, (uint16_t)value);
}

static uint32_t get32(const uint8_t *bytes)
{
	return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) | ((uint32_t)bytes[2] << 8) | bytes[3];
}

typedef uint16_t __attribute__((may_alias)) word_t;

WS_ISR_FN(cs_sum) uint64_t cs_sum(const void *buf, size_t length_bytes)
{
	const uint8_t *cursor = buf;
	uint64_t sum = 0;

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	/* 2 aligned: native 16 bit loads (the ones' complement sum does not depend on the byte order of the words, only
	 * the result is swapped); the 32 bit accumulator holds the 65536 words of 128 KB */
	if (((uintptr_t)cursor & 1U) == 0U && length_bytes <= 131072U) {
		const word_t *word_ptr = (const word_t *)(const void *)cursor;
		uint32_t accumulator = 0;

		for (size_t words_left = length_bytes / 2U; words_left != 0U; words_left--) {
			accumulator += *word_ptr++;
		}
		accumulator = (accumulator & 0xffffU) + (accumulator >> 16);
		accumulator = (accumulator & 0xffffU) + (accumulator >> 16);
		sum = (uint16_t)((accumulator << 8) | (accumulator >> 8));
		if ((length_bytes & 1U) != 0U) {
			sum += (uint32_t)cursor[length_bytes - 1U] << 8;
		}
		return sum;
	}
#endif
	for (; length_bytes >= 2U; length_bytes -= 2U, cursor += 2) {
		sum += ((uint32_t)cursor[0] << 8) | cursor[1];
	}
	if (length_bytes != 0U) {
		sum += (uint32_t)cursor[0] << 8;
	}
	return sum;
}

WS_ISR_FN(cs_fold) uint16_t cs_fold(uint64_t sum)
{
	while ((sum >> 16) != 0U) {
		sum = (sum & 0xffffU) + (sum >> 16);
	}
	return (uint16_t)sum;
}

WS_ISR_FN(cs_finish) uint16_t cs_finish(uint64_t sum)
{
	return (uint16_t)~cs_fold(sum);
}

uint16_t cs_update16(uint16_t checksum, uint16_t old, uint16_t now)
{
	uint32_t sum = (uint16_t)~checksum;

	sum += (uint16_t)~old;
	sum += now;
	return (uint16_t)~cs_fold(sum);
}

uint16_t cs_update32(uint16_t checksum, uint32_t old, uint32_t now)
{
	checksum = cs_update16(checksum, (uint16_t)(old >> 16), (uint16_t)(now >> 16));
	return cs_update16(checksum, (uint16_t)old, (uint16_t)now);
}

uint64_t cs_sum_replace32(uint64_t sum, uint32_t old, uint32_t now)
{
	return (uint16_t)~cs_update32((uint16_t)~cs_fold(sum), old, now);
}

uint64_t tf_pseudo_sum(const uint8_t *src, const uint8_t *dst, bool is_ipv6)
{
	const size_t address_bytes = is_ipv6 ? 16U : 4U;

	/* + 6U: the protocol; the length is added per segment */
	return cs_sum(src, address_bytes) + cs_sum(dst, address_bytes) + 6U;
}

WS_ISR_FN(tf_tcp_checksum_pseudo)
uint16_t tf_tcp_checksum_pseudo(uint64_t pseudo_sum, const uint8_t *tcp, size_t tcp_len_bytes)
{
	return cs_finish(pseudo_sum + tcp_len_bytes + cs_sum(tcp, tcp_len_bytes));
}

uint16_t tf_tcp_checksum(const uint8_t *src_ip, const uint8_t *dst_ip, bool is_ipv6, const uint8_t *tcp,
				   size_t tcp_len_bytes)
{
	return tf_tcp_checksum_pseudo(tf_pseudo_sum(src_ip, dst_ip, is_ipv6), tcp, tcp_len_bytes);
}

void tf_tmpl_init(struct tf_tmpl *tmpl, const uint8_t dst_mac[6], const uint8_t src_mac[6], bool is_ipv6,
		  const uint8_t *src_ip, const uint8_t *dst_ip, uint16_t sport, uint16_t dport)
{
	uint8_t *header;
	const size_t address_bytes = is_ipv6 ? 16U : 4U;

	memset(tmpl, 0, sizeof(*tmpl));
	tmpl->v6 = is_ipv6;
	tmpl->len = is_ipv6 ? TF_HDR6_LEN : TF_HDR4_LEN;
	header = tmpl->hdr;
	memcpy(header, dst_mac, 6);
	memcpy(header + 6, src_mac, 6);
	put16(header + 12, is_ipv6 ? 0x86ddU : 0x0800U);
	header += TF_ETH_LEN;
	if (is_ipv6) {
		header[0] = 0x60;
		header[6] = 6;  /* next header: TCP */
		header[7] = 64; /* hop limit */
		memcpy(header + 8, src_ip, address_bytes);
		memcpy(header + 24, dst_ip, address_bytes);
		header += TF_IP6_LEN;
	} else {
		header[0] = 0x45;
		put16(header + 6, 0x4000U); /* DF */
		header[8] = 64;
		header[9] = 6;
		memcpy(header + 12, src_ip, address_bytes);
		memcpy(header + 16, dst_ip, address_bytes);
		/* all but the total length, the identification and the checksum */
		tmpl->ip_base = (uint32_t)cs_fold(cs_sum(header, TF_IP4_LEN));
		header += TF_IP4_LEN;
	}
	put16(header, sport);
	put16(header + 2, dport);
	header[12] = 0x50; /* 5 words, no options */
	tmpl->tcp_base = (uint32_t)cs_fold(tf_pseudo_sum(src_ip, dst_ip, is_ipv6) + cs_sum(header, 4) + 0x5000U);
}

WS_SEND_FN(tf_stamp) size_t tf_stamp(const struct tf_tmpl *tmpl, uint8_t *out, uint32_t seq, uint32_t ack, uint16_t win, uint8_t flags,
		uint16_t payload_bytes, uint64_t paysum, uint16_t ip_id)
{
	uint8_t *ip_header = out + TF_ETH_LEN;
	uint8_t *tcp;
	const uint16_t tcp_len_bytes = (uint16_t)(TF_TCP_LEN + payload_bytes);
	uint64_t sum;

	memcpy(out, tmpl->hdr, tmpl->len);
	if (tmpl->v6) {
		put16(ip_header + 4, tcp_len_bytes);
		tcp = ip_header + TF_IP6_LEN;
	} else {
		const uint16_t ip_total_bytes = (uint16_t)(TF_IP4_LEN + tcp_len_bytes);

		put16(ip_header + 2, ip_total_bytes);
		put16(ip_header + 4, ip_id);
		put16(ip_header + 10, cs_finish((uint64_t)tmpl->ip_base + ip_total_bytes + ip_id));
		tcp = ip_header + TF_IP4_LEN;
	}
	put32(tcp + 4, seq);
	put32(tcp + 8, ack);
	tcp[13] = flags;
	put16(tcp + 14, win);
	sum = (uint64_t)tmpl->tcp_base + tcp_len_bytes + (seq >> 16) + (seq & 0xffffU) + (ack >> 16) + (ack & 0xffffU) +
	      flags + win + paysum;
	put16(tcp + 16, cs_finish(sum));
	return tmpl->len;
}

bool tf_mark_loss(uint8_t *payload, uint16_t payload_bytes, uint64_t *sum)
{
	uint8_t *trailer;
	uint32_t old;

	if (payload_bytes < 4U || (payload_bytes & 1U) != 0U) {
		/* the trailer must sit on a word of the sum */
		return false;
	}
	trailer = payload + payload_bytes - 4U;
	old = get32(trailer);
	if ((old & TF_TRAILER_LOSS) == TF_TRAILER_LOSS) {
		return false;
	}
	put32(trailer, old | TF_TRAILER_LOSS);
	/* the trailer sits on an even offset of the segment (headers 20 + 4), so it is two whole words of the sum */
	*sum = cs_sum_replace32(*sum, old, old | TF_TRAILER_LOSS);
	return true;
}

void tf_trailer_lines(uintptr_t payload, uint16_t payload_bytes, uintptr_t line_bytes, uintptr_t *first, size_t *bytes)
{
	const uintptr_t trailer = payload + payload_bytes - 4U;
	const uintptr_t end = trailer + 4U;

	*first = trailer & ~(line_bytes - 1U);
	*bytes = ((end + line_bytes - 1U) & ~(line_bytes - 1U)) - *first;
}
