/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <string.h>

#include "tcpframe.h"
#include "ws_isr.h"

static void put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

static void put32(uint8_t *p, uint32_t v)
{
	put16(p, (uint16_t)(v >> 16));
	put16(p + 2, (uint16_t)v);
}

static uint32_t get32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

typedef uint16_t __attribute__((may_alias)) word_t;

WS_ISR_FN uint64_t cs_sum(const void *buf, size_t n)
{
	const uint8_t *p = buf;
	uint64_t s = 0;

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	/* 2 aligned: native 16 bit loads (the ones' complement sum does not depend on the byte order of the words, only
	 * the result is swapped); the 32 bit accumulator holds the 65536 words of 128 KB */
	if (((uintptr_t)p & 1U) == 0U && n <= 131072U) {
		const word_t *w = (const word_t *)(const void *)p;
		uint32_t a = 0;

		for (size_t k = n / 2U; k != 0U; k--) {
			a += *w++;
		}
		a = (a & 0xffffU) + (a >> 16);
		a = (a & 0xffffU) + (a >> 16);
		s = (uint16_t)((a << 8) | (a >> 8));
		if ((n & 1U) != 0U) {
			s += (uint32_t)p[n - 1U] << 8;
		}
		return s;
	}
#endif
	for (; n >= 2U; n -= 2U, p += 2) {
		s += ((uint32_t)p[0] << 8) | p[1];
	}
	if (n != 0U) {
		s += (uint32_t)p[0] << 8;
	}
	return s;
}

WS_ISR_FN uint16_t cs_fold(uint64_t sum)
{
	while ((sum >> 16) != 0U) {
		sum = (sum & 0xffffU) + (sum >> 16);
	}
	return (uint16_t)sum;
}

WS_ISR_FN uint16_t cs_finish(uint64_t sum)
{
	return (uint16_t)~cs_fold(sum);
}

uint16_t cs_update16(uint16_t c, uint16_t old, uint16_t now)
{
	uint32_t s = (uint16_t)~c;

	s += (uint16_t)~old;
	s += now;
	return (uint16_t)~cs_fold(s);
}

uint16_t cs_update32(uint16_t c, uint32_t old, uint32_t now)
{
	c = cs_update16(c, (uint16_t)(old >> 16), (uint16_t)(now >> 16));
	return cs_update16(c, (uint16_t)old, (uint16_t)now);
}

uint64_t cs_sum_replace32(uint64_t sum, uint32_t old, uint32_t now)
{
	return (uint16_t)~cs_update32((uint16_t)~cs_fold(sum), old, now);
}

WS_ISR_FN static uint64_t pseudo_sum(const uint8_t *src, const uint8_t *dst, bool v6)
{
	const size_t n = v6 ? 16U : 4U;

	return cs_sum(src, n) + cs_sum(dst, n) + 6U; /* the protocol; the length is added per segment */
}

WS_ISR_FN uint16_t tf_tcp_checksum(const uint8_t *src_ip, const uint8_t *dst_ip, bool v6, const uint8_t *tcp, size_t len)
{
	uint64_t s = pseudo_sum(src_ip, dst_ip, v6) + len + cs_sum(tcp, len);

	return cs_finish(s);
}

void tf_tmpl_init(struct tf_tmpl *t, const uint8_t dst_mac[6], const uint8_t src_mac[6], bool v6,
		  const uint8_t *src_ip, const uint8_t *dst_ip, uint16_t sport, uint16_t dport)
{
	uint8_t *h;
	const size_t an = v6 ? 16U : 4U;

	memset(t, 0, sizeof(*t));
	t->v6 = v6;
	t->len = v6 ? TF_HDR6_LEN : TF_HDR4_LEN;
	h = t->hdr;
	memcpy(h, dst_mac, 6);
	memcpy(h + 6, src_mac, 6);
	put16(h + 12, v6 ? 0x86ddU : 0x0800U);
	h += TF_ETH_LEN;
	if (v6) {
		h[0] = 0x60;
		h[6] = 6;  /* next header: TCP */
		h[7] = 64; /* hop limit */
		memcpy(h + 8, src_ip, an);
		memcpy(h + 24, dst_ip, an);
		h += TF_IP6_LEN;
	} else {
		h[0] = 0x45;
		put16(h + 6, 0x4000U); /* DF */
		h[8] = 64;
		h[9] = 6;
		memcpy(h + 12, src_ip, an);
		memcpy(h + 16, dst_ip, an);
		/* all but the total length, the identification and the checksum */
		t->ip_base = (uint32_t)cs_fold(cs_sum(h, TF_IP4_LEN));
		h += TF_IP4_LEN;
	}
	put16(h, sport);
	put16(h + 2, dport);
	h[12] = 0x50; /* 5 words, no options */
	t->tcp_base = (uint32_t)cs_fold(pseudo_sum(src_ip, dst_ip, v6) + cs_sum(h, 4) + 0x5000U);
}

size_t tf_stamp(const struct tf_tmpl *t, uint8_t *out, uint32_t seq, uint32_t ack, uint16_t win, uint8_t flags,
		uint16_t paylen, uint64_t paysum, uint16_t ip_id)
{
	uint8_t *h = out + TF_ETH_LEN;
	uint8_t *tcp;
	const uint16_t tcplen = (uint16_t)(TF_TCP_LEN + paylen);
	uint64_t s;

	memcpy(out, t->hdr, t->len);
	if (t->v6) {
		put16(h + 4, tcplen);
		tcp = h + TF_IP6_LEN;
	} else {
		const uint16_t total = (uint16_t)(TF_IP4_LEN + tcplen);

		put16(h + 2, total);
		put16(h + 4, ip_id);
		put16(h + 10, cs_finish((uint64_t)t->ip_base + total + ip_id));
		tcp = h + TF_IP4_LEN;
	}
	put32(tcp + 4, seq);
	put32(tcp + 8, ack);
	tcp[13] = flags;
	put16(tcp + 14, win);
	s = (uint64_t)t->tcp_base + tcplen + (seq >> 16) + (seq & 0xffffU) + (ack >> 16) + (ack & 0xffffU) + flags +
	    win + paysum;
	put16(tcp + 16, cs_finish(s));
	return t->len;
}

bool tf_mark_loss(uint8_t *payload, uint16_t len, uint64_t *sum)
{
	uint8_t *tr;
	uint32_t old;

	if (len < 4U || (len & 1U) != 0U) {
		/* the trailer must sit on a word of the sum */
		return false;
	}
	tr = payload + len - 4U;
	old = get32(tr);
	if ((old & TF_TRAILER_LOSS) == TF_TRAILER_LOSS) {
		return false;
	}
	put32(tr, old | TF_TRAILER_LOSS);
	/* the trailer sits on an even offset of the segment (headers 20 + 4), so it is two whole words of the sum */
	*sum = cs_sum_replace32(*sum, old, old | TF_TRAILER_LOSS);
	return true;
}
