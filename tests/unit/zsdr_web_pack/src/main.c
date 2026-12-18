/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * apps/zsdr-web: the message packer against libvrt's encoding of the same packets (counter, time, loss bit), the
 * whole-packet and counter rules, and the control parser with its replies.
 */
#include <errno.h>
#include <string.h>

#include <zephyr/sys/byteorder.h>
#include <zephyr/ztest.h>

#include <vrt/vrt_init.h>
#include <vrt/vrt_types.h>
#include <vrt/vrt_util.h>
#include <vrt/vrt_words.h>
#include <vrt/vrt_write.h>

#include "ctl.h"
#include "vrt_cmd.h"
#include "vrt_pkt.h"
#include "pack.h"
#include "slot.h"
#include "tcpframe.h"

ZTEST_SUITE(zsdr_web_pack, NULL, NULL, NULL, NULL, NULL);

#define STREAM_ID 0x5d5d0002U
#define RATE      2500000U

static uint8_t node[WS_PKT_PAYLOAD] __aligned(4);
static uint8_t msg[WS_MSG_BYTES + 16] __aligned(4);

static void fill(uint8_t seed)
{
	/* values around zero: no sample at 0x7f or 0x80, so no over-range flag */
	for (size_t k = 0; k < sizeof(node); k++) {
		node[k] = (uint8_t)((int)((k * 7U + seed) % 100U) - 50);
	}
}

/* libvrt's packet for the same samples as the packer makes them */
static int32_t libvrt_packet(uint8_t *out, size_t out_max, const uint8_t *iq, size_t bytes, uint8_t count,
			     uint32_t sec, uint64_t ps, bool over, bool loss)
{
	static uint32_t body[1100], buf[1200];
	struct vrt_packet p;
	int32_t w;

	for (size_t k = 0; k < bytes / 4U; k++) {
		body[k] = ((uint32_t)iq[4 * k] << 24) | ((uint32_t)iq[4 * k + 1] << 16) |
			  ((uint32_t)iq[4 * k + 2] << 8) | iq[4 * k + 3];
	}
	vrt_init_packet(&p);
	p.header.packet_type = VRT_PT_IF_DATA_WITH_STREAM_ID;
	p.header.packet_count = count & 0xfU;
	p.header.tsi = VRT_TSI_OTHER;
	p.header.tsf = VRT_TSF_REAL_TIME;
	p.fields.stream_id = STREAM_ID;
	p.fields.integer_seconds_timestamp = sec;
	p.fields.fractional_seconds_timestamp = ps;
	p.header.has.trailer = true;
	p.body = body;
	p.words_body = (int32_t)(bytes / 4U);
	p.trailer.has.valid_data = true;
	p.trailer.valid_data = true;
	p.trailer.has.agc_or_mgc = true;
	p.trailer.agc_or_mgc = false;
	p.trailer.has.over_range = true;
	p.trailer.over_range = over;
	p.trailer.has.sample_loss = true;
	p.trailer.sample_loss = loss;
	p.header.packet_size = (uint16_t)vrt_words_packet(&p);
	w = vrt_write_packet(&p, buf, ARRAY_SIZE(buf), true);
	zassert_true(w > 0, "libvrt: %d", w);
	vrt_to_big_endian(buf, w);
	zassert_true((size_t)w * 4U <= out_max);
	memcpy(out, buf, (size_t)w * 4U);
	return w * 4;
}

ZTEST(zsdr_web_pack, test_message_equals_libvrt)
{
	struct ws_pack p;
	struct vrt_clock c;
	uint8_t want[WS_PKT_BYTES];
	size_t len = 0;
	uint64_t index = 5000000000ULL;

	ws_pack_init(&p, STREAM_ID);
	ws_pack_run(&p, RATE, index, false);
	vrt_clock_seek(&c, RATE, index);

	for (unsigned int k = 0; k < WS_MSG_PKTS; k++) {
		int32_t n;

		fill((uint8_t)k);
		zassert_equal(ws_pack_add(&p, msg, &len, node, sizeof(node), index), 0);
		n = libvrt_packet(want, sizeof(want), node, sizeof(node), (uint8_t)k, c.sec, vrt_clock_ps(&c),
				  false, false);
		zassert_equal(n, (int32_t)WS_PKT_BYTES);
		zassert_mem_equal(msg + k * WS_PKT_BYTES, want, WS_PKT_BYTES, "packet %u", k);
		vrt_clock_advance(&c, sizeof(node) / 2U);
		index += sizeof(node) / 2U;
	}
	zassert_equal(len, WS_MSG_BYTES);
	/* full: nothing is written, the length stays */
	zassert_equal(ws_pack_add(&p, msg, &len, node, sizeof(node), index), -ENOSPC);
	zassert_equal(len, WS_MSG_BYTES);
}

ZTEST(zsdr_web_pack, test_counter_continues_over_messages)
{
	struct ws_pack p;
	uint64_t index = 0;

	ws_pack_init(&p, STREAM_ID);
	ws_pack_run(&p, RATE, index, false);
	fill(1);
	for (unsigned int m = 0; m < 5U; m++) {
		size_t len = 0;

		for (unsigned int k = 0; k < WS_MSG_PKTS; k++) {
			const unsigned int n = m * WS_MSG_PKTS + k;
			const uint8_t *hdr;

			zassert_equal(ws_pack_add(&p, msg, &len, node, sizeof(node), index), 0);
			index += sizeof(node) / 2U;
			hdr = msg + k * WS_PKT_BYTES;
			/* word 0: type, flags and the 4 bit count in bits 19..16 */
			zassert_equal((hdr[1] >> 0) & 0xfU, n & 0xfU, "packet %u", n);
		}
	}
}

ZTEST(zsdr_web_pack, test_loss_bit)
{
	struct ws_pack p;
	struct vrt_clock c;
	uint8_t want[WS_PKT_BYTES];
	size_t len = 0;
	uint64_t index = 1000;

	ws_pack_init(&p, STREAM_ID);
	fill(3);

	/* a continuation run: the first packet has the loss bit, the second not */
	ws_pack_run(&p, RATE, index, true);
	zassert_equal(ws_pack_add(&p, msg, &len, node, sizeof(node), index), 0);
	vrt_clock_seek(&c, RATE, index);
	libvrt_packet(want, sizeof(want), node, sizeof(node), 0, c.sec, vrt_clock_ps(&c), false, true);
	zassert_mem_equal(msg, want, WS_PKT_BYTES);
	index += sizeof(node) / 2U;
	zassert_equal(ws_pack_add(&p, msg, &len, node, sizeof(node), index), 0);
	vrt_clock_seek(&c, RATE, index);
	libvrt_packet(want, sizeof(want), node, sizeof(node), 1, c.sec, vrt_clock_ps(&c), false, false);
	zassert_mem_equal(msg + WS_PKT_BYTES, want, WS_PKT_BYTES);
	index += sizeof(node) / 2U;

	/* samples dropped by the sink: the next packet only */
	ws_pack_loss(&p);
	zassert_equal(ws_pack_add(&p, msg, &len, node, sizeof(node), index), 0);
	vrt_clock_seek(&c, RATE, index);
	libvrt_packet(want, sizeof(want), node, sizeof(node), 2, c.sec, vrt_clock_ps(&c), false, true);
	zassert_mem_equal(msg + 2U * WS_PKT_BYTES, want, WS_PKT_BYTES);
	index += sizeof(node) / 2U;

	/* a gap of the index: loss, and the time of the new index */
	index += 12345U;
	zassert_equal(ws_pack_add(&p, msg, &len, node, sizeof(node), index), 0);
	vrt_clock_seek(&c, RATE, index);
	libvrt_packet(want, sizeof(want), node, sizeof(node), 3, c.sec, vrt_clock_ps(&c), false, true);
	zassert_mem_equal(msg + 3U * WS_PKT_BYTES, want, WS_PKT_BYTES);
}

/* the ring sender's segment: a WebSocket header (FIN, binary, 16 bit length 1384) and one packet of 1360 payload bytes */
ZTEST(zsdr_web_pack, test_tcp_segment_packet_of_1360_bytes)
{
	enum { PAY = 1360, PKT = VRT_DATA_HDR_BYTES + PAY + VRT_TRAILER_BYTES, SEG = 4 + PKT };
	static const uint8_t wsh[4] = {0x82, 0x7e, PKT >> 8, PKT & 0xff};
	struct ws_pack p;
	struct vrt_clock c;
	uint8_t want[WS_PKT_BYTES];
	uint8_t seg[SEG];
	uint64_t index = 777;
	uint64_t sum;
	size_t len = sizeof(wsh);

	zassert_equal(PKT, 1384);
	zassert_equal(SEG, 1388);
	ws_pack_init(&p, STREAM_ID);
	ws_pack_run(&p, RATE, index, false);
	vrt_clock_seek(&c, RATE, index);
	fill(9);
	memcpy(seg, wsh, sizeof(wsh));
	zassert_equal(ws_pack_add(&p, seg, &len, node, PAY, index), 0);
	zassert_equal(len, SEG);
	zassert_equal(libvrt_packet(want, sizeof(want), node, PAY, 0, c.sec, vrt_clock_ps(&c), false, false), PKT);
	zassert_mem_equal(seg + 4, want, PKT);
	/* the payload's sum, and the loss bit set later with the sum fixed by RFC 1624 */
	sum = cs_sum(seg, SEG);
	zassert_true(tf_mark_loss(seg, SEG, &sum));
	zassert_equal(libvrt_packet(want, sizeof(want), node, PAY, 0, c.sec, vrt_clock_ps(&c), false, true), PKT);
	zassert_mem_equal(seg + 4, want, PKT);
	zassert_equal(cs_fold(sum) % 0xffffU, cs_fold(cs_sum(seg, SEG)) % 0xffffU);
	/* the same trailer bits as libvrt's loss indicator */
	zassert_equal(vrt_trailer_word(false, false, true) & TF_TRAILER_LOSS, TF_TRAILER_LOSS);
}

/* the lines written back after a loss mark hold exactly the trailer, wherever the segment ends */
ZTEST(zsdr_web_pack, test_trailer_lines_cover_the_trailer)
{
	for (uintptr_t end = 128U; end < 128U + 130U; end += 2U) {
		uintptr_t first;
		size_t bytes;
		const uintptr_t base = end - 1388U;

		tf_trailer_lines(base, 1388U, 64U, &first, &bytes);
		zassert_equal(first % 64U, 0U, "start on a line at end %lu", (unsigned long)end);
		zassert_equal(bytes % 64U, 0U, "whole lines at end %lu", (unsigned long)end);
		zassert_true(first <= end - 4U && first + bytes >= end, "covers the trailer at end %lu", (unsigned long)end);
		zassert_true(bytes <= 128U && end - 4U - first < 64U, "no line more than needed at end %lu", (unsigned long)end);
	}
}

static uint32_t lcg_state = 12345U;

static uint8_t lcg_byte(void)
{
	lcg_state = lcg_state * 1664525U + 1013904223U;
	return (uint8_t)(lcg_state >> 24);
}

/* the fused copy and sum equals cs_sum() of the copy, at every length (odd ones too), for every alignment of the source
 * and of the destination, for data full of carries (0xff) and for random data */
ZTEST(zsdr_web_pack, test_copy_sum_matches_cs_sum)
{
	static uint8_t src[WS_PKT_PAYLOAD + 8U] __aligned(4);
	static uint8_t dst[WS_PKT_PAYLOAD + 8U] __aligned(4);

	for (unsigned int pattern = 0; pattern < 3U; pattern++) {
		for (size_t i = 0; i < sizeof(src); i++) {
			src[i] = pattern == 0U ? 0xff : (pattern == 1U ? lcg_byte() : (uint8_t)(i & 0x80U ? 0xffU : lcg_byte()));
		}
		for (unsigned int src_skew = 0; src_skew < 4U; src_skew++) {
			for (unsigned int dst_skew = 0; dst_skew < 4U; dst_skew++) {
				for (size_t len = 0U; len <= WS_PKT_PAYLOAD; len += (len < 16U || len > WS_PKT_PAYLOAD - 8U) ? 1U : 4U) {
					memset(dst, 0, sizeof(dst));
					const uint64_t got = ws_pack_copy_sum(dst + dst_skew, src + src_skew, len);

					zassert_mem_equal(dst + dst_skew, src + src_skew, len, "copy pattern %u skews %u/%u len %zu",
							  pattern, src_skew, dst_skew, len);
					zassert_equal(cs_fold(got), cs_fold(cs_sum(src + src_skew, len)),
						      "sum pattern %u skews %u/%u len %zu", pattern, src_skew, dst_skew, len);
				}
			}
		}
	}
}

/* every length up to the payload's from 4 to 7 bytes past a multiple of 16, aligned: the odd tails */
ZTEST(zsdr_web_pack, test_copy_sum_odd_tails)
{
	static uint8_t src[WS_PKT_PAYLOAD + 8U] __aligned(4);
	static uint8_t dst[WS_PKT_PAYLOAD + 8U] __aligned(4);

	memset(src, 0xff, sizeof(src));
	for (size_t len = 1U; len < 200U; len++) {
		zassert_equal(cs_fold(ws_pack_copy_sum(dst, src, len)), cs_fold(cs_sum(src, len)), "ones len %zu", len);
	}
	for (size_t i = 0; i < sizeof(src); i++) {
		src[i] = lcg_byte();
	}
	for (size_t len = 1U; len < 200U; len++) {
		zassert_equal(cs_fold(ws_pack_copy_sum(dst, src, len)), cs_fold(cs_sum(src, len)), "len %zu", len);
		zassert_mem_equal(dst, src, len);
	}
}

/* a 4 byte word in an otherwise clean buffer, in every position of a looked at word, against vrt_clipped() */
static void check_word(uint32_t *words, size_t count, uint32_t value, unsigned int stride)
{
	uint8_t *bytes = (uint8_t *)words;

	for (size_t pos = 0; pos < count; pos++) {
		memset(words, 0x11, count * 4U);
		memcpy(bytes + pos * 4U, &value, 4U);
		zassert_equal(ws_pack_clipped(bytes, count * 4U, stride), vrt_clipped(bytes, count * 4U, stride),
			      "word 0x%08x pos %zu stride %u", value, pos, stride);
	}
}

/* every byte value at every byte of a looked at word, every word of bytes at the range's edges, and random buffers
 * (most of them clean), against vrt_clipped() */
ZTEST(zsdr_web_pack, test_clipped_matches_vrt_clipped)
{
	static const uint8_t edge[] = {0x00, 0x7e, 0x7f, 0x80, 0x81, 0xff};
	static uint32_t words[64];
	uint8_t *bytes = (uint8_t *)words;

	zassert_equal(ws_pack_clipped(bytes, 8U, 0U), vrt_clipped(bytes, 8U, 0U), "stride 0");
	for (unsigned int stride = 1U; stride <= 4U; stride += 3U) {
		for (unsigned int pos = 0; pos < 8U; pos++) {
			for (unsigned int value = 0; value < 256U; value++) {
				memset(words, 0x11, sizeof(words));
				bytes[pos] = (uint8_t)value;
				zassert_equal(ws_pack_clipped(bytes, sizeof(words), stride),
					      vrt_clipped(bytes, sizeof(words), stride), "stride %u pos %u value %u", stride,
					      pos, value);
			}
		}
		for (unsigned int combo = 0; combo < ARRAY_SIZE(edge) * ARRAY_SIZE(edge) * ARRAY_SIZE(edge) * ARRAY_SIZE(edge);
		     combo++) {
			uint8_t word_bytes[4];
			uint32_t word;
			unsigned int rest = combo;

			for (unsigned int b = 0; b < 4U; b++) {
				word_bytes[b] = edge[rest % ARRAY_SIZE(edge)];
				rest /= ARRAY_SIZE(edge);
			}
			memcpy(&word, word_bytes, 4U);
			check_word(words, ARRAY_SIZE(words), word, stride);
		}
		for (unsigned int round = 0; round < 2000U; round++) {
			check_word(words, ARRAY_SIZE(words), ((uint32_t)lcg_byte() << 24) | ((uint32_t)lcg_byte() << 16) |
							     ((uint32_t)lcg_byte() << 8) | lcg_byte(), stride);
		}
		for (unsigned int round = 0; round < 20000U; round++) {
			/* a buffer of values away from the range's end, mostly: one in 16 rounds has a byte near it */
			const bool near_edge = (lcg_byte() & 0xfU) == 0U;

			for (size_t i = 0; i < sizeof(words); i++) {
				bytes[i] = (uint8_t)(lcg_byte() % 0x7bU) + 0x10U;
			}
			if (near_edge) {
				bytes[lcg_byte() % sizeof(words)] = edge[2U + lcg_byte() % 2U];
			}
			zassert_equal(ws_pack_clipped(bytes, sizeof(words), stride), vrt_clipped(bytes, sizeof(words), stride),
				      "stride %u round %u", stride, round);
		}
	}
}

/* a message at an address that is not word aligned: the copy is not either, and the over-range scan reads the source;
 * the same bytes as libvrt's, with and without a byte at the range's end, with and without the sum */
ZTEST(zsdr_web_pack, test_misaligned_message)
{
	for (unsigned int skew = 1U; skew < 4U; skew++) {
		for (unsigned int clipped = 0; clipped < 2U; clipped++) {
			for (unsigned int with_sum = 0; with_sum < 2U; with_sum++) {
				struct ws_pack p;
				struct vrt_clock c;
				uint8_t want[WS_PKT_BYTES];
				uint64_t sum = 0U;
				size_t len = 0;

				ws_pack_init(&p, STREAM_ID);
				fill(3);
				if (clipped != 0U) {
					node[32] = 0x80;
				}
				ws_pack_run(&p, RATE, 777U, false);
				zassert_equal(ws_pack_add_sum(&p, msg + skew, &len, node, sizeof(node), 777U,
							      with_sum != 0U ? &sum : NULL), 0);
				vrt_clock_seek(&c, RATE, 777U);
				libvrt_packet(want, sizeof(want), node, sizeof(node), 0, c.sec, vrt_clock_ps(&c), clipped != 0U,
					      false);
				zassert_mem_equal(msg + skew, want, WS_PKT_BYTES, "skew %u clipped %u sum %u", skew, clipped,
						  with_sum);
				if (with_sum != 0U) {
					zassert_equal(cs_fold(sum), cs_fold(cs_sum(want, WS_PKT_BYTES)), "sum skew %u", skew);
				}
			}
		}
	}
}

ZTEST(zsdr_web_pack, test_mark_loss)
{
	struct ws_pack p;
	struct vrt_clock c;
	uint8_t want[WS_PKT_BYTES];
	size_t len = 0;
	const uint64_t index = 5000;

	/* a message after dropped ones: the loss bit in the first packet's trailer, the rest as it was */
	ws_pack_init(&p, STREAM_ID);
	fill(9);
	ws_pack_run(&p, RATE, index, false);
	zassert_equal(ws_pack_add(&p, msg, &len, node, sizeof(node), index), 0);
	ws_pack_mark_loss(msg);
	vrt_clock_seek(&c, RATE, index);
	libvrt_packet(want, sizeof(want), node, sizeof(node), 0, c.sec, vrt_clock_ps(&c), false, true);
	zassert_mem_equal(msg, want, WS_PKT_BYTES);

	/* with the over-range flag set by the packer: it stays */
	len = 0;
	ws_pack_run(&p, RATE, index, false);
	node[0] = 0x7f;
	zassert_equal(ws_pack_add(&p, msg, &len, node, sizeof(node), index), 0);
	ws_pack_mark_loss(msg);
	vrt_clock_seek(&c, RATE, index);
	libvrt_packet(want, sizeof(want), node, sizeof(node), 1, c.sec, vrt_clock_ps(&c), true, true);
	zassert_mem_equal(msg, want, WS_PKT_BYTES);
}

ZTEST(zsdr_web_pack, test_over_range)
{
	struct ws_pack p;
	struct vrt_clock c;
	uint8_t want[WS_PKT_BYTES];
	size_t len = 0;

	ws_pack_init(&p, STREAM_ID);
	ws_pack_run(&p, RATE, 0, false);
	memset(node, 0x7f, sizeof(node));
	zassert_equal(ws_pack_add(&p, msg, &len, node, sizeof(node), 0), 0);
	vrt_clock_seek(&c, RATE, 0);
	libvrt_packet(want, sizeof(want), node, sizeof(node), 0, c.sec, vrt_clock_ps(&c), true, false);
	zassert_mem_equal(msg, want, WS_PKT_BYTES);
}

ZTEST(zsdr_web_pack, test_bad_sizes)
{
	struct ws_pack p;
	size_t len = 0;

	ws_pack_init(&p, STREAM_ID);
	ws_pack_run(&p, RATE, 0, false);
	zassert_equal(ws_pack_add(&p, msg, &len, node, 0, 0), -EINVAL);
	zassert_equal(ws_pack_add(&p, msg, &len, node, 6, 0), -EINVAL);
	zassert_equal(ws_pack_add(&p, msg, &len, node, WS_PKT_PAYLOAD + 4U, 0), -EINVAL);
	zassert_equal(len, 0U);
}

static int parse(const char *s, struct ctl_req *r, const char **err)
{
	return ctl_parse(s, strlen(s), 10, r, err);
}

ZTEST(zsdr_web_pack, test_ctl_parse)
{
	struct ctl_req r;
	const char *err = "";

	zassert_equal(parse("{\"op\":\"tune\",\"hz\":2450000000}", &r, &err), 0);
	zassert_equal(r.op, CTL_TUNE);
	zassert_equal(r.hz, 2450000000ULL);
	zassert_equal(parse(" { \"hz\" : 2200000000 , \"op\" : \"tune\" } ", &r, &err), 0);
	zassert_equal(r.hz, CTL_FREQ_MIN_HZ);
	zassert_equal(parse("{\"op\":\"tune\",\"hz\":2900000001}", &r, &err), -EINVAL);
	zassert_equal(parse("{\"op\":\"tune\",\"hz\":2199999999}", &r, &err), -EINVAL);
	zassert_equal(parse("{\"op\":\"tune\"}", &r, &err), -EINVAL);

	zassert_equal(parse("{\"op\":\"rate\",\"sps\":1250000}", &r, &err), 0);
	zassert_equal(r.op, CTL_RATE);
	zassert_equal(r.sps, 1250000U);
	zassert_equal(parse("{\"op\":\"rate\",\"sps\":1234567}", &r, &err), -EINVAL);
	zassert_equal(parse("{\"op\":\"rate\",\"sps\":5000000}", &r, &err), 0);
	zassert_equal(r.sps, 5000000U);
	zassert_equal(parse("{\"op\":\"rate\",\"sps\":3200000}", &r, &err), 0);
	zassert_equal(parse("{\"op\":\"rate\",\"sps\":4000000}", &r, &err), 0);
	zassert_equal(parse("{\"op\":\"rate\",\"sps\":20000000}", &r, &err), 0);
	zassert_equal(r.sps, 20000000U);
	zassert_equal(parse("{\"op\":\"rate\",\"sps\":30000000}", &r, &err), -EINVAL);
	zassert_equal(parse("{\"op\":\"rate\",\"sps\":3000000}", &r, &err), -EINVAL);

	zassert_equal(parse("{\"op\":\"gain\",\"db\":7}", &r, &err), 0);
	zassert_equal(r.op, CTL_GAIN);
	zassert_equal(r.gain, 7);
	zassert_equal(r.gain_auto, 0);
	zassert_equal(parse("{\"op\":\"gain\",\"db\":\"auto\"}", &r, &err), 0);
	zassert_equal(r.gain_auto, 1);
	zassert_equal(parse("{\"op\":\"gain\",\"db\":11}", &r, &err), -EINVAL);
	zassert_equal(parse("{\"op\":\"gain\",\"db\":-1}", &r, &err), -EINVAL);
	zassert_equal(parse("{\"op\":\"gain\",\"db\":\"loud\"}", &r, &err), -EINVAL);

	zassert_equal(parse("{\"op\":\"start\"}", &r, &err), 0);
	zassert_equal(r.op, CTL_START);
	zassert_equal(parse("{\"op\":\"stop\"}", &r, &err), 0);
	zassert_equal(r.op, CTL_STOP);

	zassert_equal(parse("{\"op\":\"reboot\"}", &r, &err), -EINVAL);
	zassert_equal(parse("{}", &r, &err), -EINVAL);
	zassert_equal(parse("", &r, &err), -EINVAL);
	zassert_equal(parse("[1,2]", &r, &err), -EINVAL);
	zassert_equal(parse("{\"op\":\"start\"", &r, &err), -EINVAL);
	zassert_equal(parse("{\"op\":start}", &r, &err), -EINVAL);
	zassert_true(strlen(err) > 0U);
}

/* the /info of a build with the 80 MS/s 4+4 bit start (CONFIG_ZSDR_DIAG16_WIDE4) lists the rate and the format */
#ifdef CONFIG_ZSDR_DIAG16_WIDE4
#define GOLDEN_RATE_80 ",80000000"
#define GOLDEN_FORMATS "\"8+8\",\"4+4\""
#else
#define GOLDEN_RATE_80 ""
#define GOLDEN_FORMATS "\"8+8\""
#endif

ZTEST(zsdr_web_pack, test_ctl_replies)
{
	char buf[512];

	zassert_true(ctl_ack(buf, sizeof(buf), 17, 0) > 0);
	zassert_str_equal(buf, "{\"op\":\"ack\",\"epoch\":17}");
	zassert_equal(ctl_ack(buf, 8, 1, 0), -ENOSPC);

	zassert_true(ctl_err(buf, sizeof(buf), "bad \"x\"") > 0);
	zassert_str_equal(buf, "{\"op\":\"err\",\"msg\":\"bad \\\"x\\\"\"}");
	zassert_equal(ctl_err(buf, 12, "text"), -ENOSPC);

	zassert_true(ctl_info(buf, sizeof(buf), "coreboard", "0.1", 2, 0) > 0);
	zassert_str_equal(buf,
			  "{\"board\":\"coreboard\",\"fw\":\"0.1\",\"proto\":\"1.0\","
			  "\"rates\":[640000,800000,1000000,1250000,1600000,2000000,2500000,3200000,4000000,5000000,8000000,10000000,16000000,20000000,40000000"
			  GOLDEN_RATE_80 "],"
			  "\"formats\":[" GOLDEN_FORMATS "],\"freq_min_hz\":2200000000,\"freq_max_hz\":2900000000,"
			  "\"gains\":[0,1,2,\"auto\"]}");
	zassert_equal(ctl_info(buf, 40, "coreboard", "0.1", 2, 0), -ENOSPC);
}

/* the window of the 4 bit items (the ADC's bits lsb+3..lsb) is in the ack and in /info when it is known, after the
 * epoch and after the gains */
ZTEST(zsdr_web_pack, test_ctl_replies_lsb)
{
	char buf[512];
	const char *gains = "\"gains\":[0,1,2,\"auto\"],\"lsb\":5}";
	size_t info_bytes;

	zassert_true(ctl_ack(buf, sizeof(buf), 3, 4) > 0);
	zassert_str_equal(buf, "{\"op\":\"ack\",\"epoch\":3,\"lsb\":4}");
	zassert_equal(ctl_ack(buf, 8, 3, 4), -ENOSPC);
	zassert_true(ctl_ack(buf, sizeof(buf), 3, 0) > 0);
	zassert_is_null(strstr(buf, "lsb"));

	zassert_true(ctl_info(buf, sizeof(buf), "coreboard", "0.1", 2, 5) > 0);
	info_bytes = strlen(buf);
	zassert_true(info_bytes >= strlen(gains));
	zassert_str_equal(buf + info_bytes - strlen(gains), gains);
}

/* the rate of the 4+4 bit items is accepted where the build offers it, only there */
ZTEST(zsdr_web_pack, test_ctl_parse_rate_80)
{
	struct ctl_req r;
	const char *err = "";
	const int want = IS_ENABLED(CONFIG_ZSDR_DIAG16_WIDE4) ? 0 : -EINVAL;

	zassert_equal(parse("{\"op\":\"rate\",\"sps\":80000000}", &r, &err), want);
	if (want == 0) {
		zassert_equal(r.sps, CTL_RATE_4BIT_HZ);
	}
	zassert_equal(parse("{\"op\":\"rate\",\"sps\":60000000}", &r, &err), -EINVAL);
}

/* one byte a sample: a packet of the 80 MS/s run advances the clock by its bytes, not by half of them, and its
 * time stamps are those of libvrt's clock of that rate */
ZTEST(zsdr_web_pack, test_clock_advances_a_byte_a_sample_at_80)
{
	struct ws_pack p;
	struct vrt_clock c;
	uint8_t want[WS_PKT_BYTES];
	size_t len = 0;
	uint64_t index = 1000000000ULL;

	ws_pack_init(&p, STREAM_ID);
	ws_pack_run(&p, VRT_RATE_4BIT_HZ, index, false);
	vrt_clock_seek(&c, VRT_RATE_4BIT_HZ, index);
	for (unsigned int k = 0; k < WS_MSG_PKTS; k++) {
		int32_t n;

		fill((uint8_t)k);
		zassert_equal(ws_pack_add(&p, msg, &len, node, sizeof(node), index), 0);
		n = libvrt_packet(want, sizeof(want), node, sizeof(node), (uint8_t)k, c.sec, vrt_clock_ps(&c), false,
				  false);
		zassert_equal(n, (int32_t)WS_PKT_BYTES);
		zassert_mem_equal(msg + k * WS_PKT_BYTES, want, WS_PKT_BYTES, "packet %u", k);
		vrt_clock_advance(&c, sizeof(node));
		index += sizeof(node);
	}
	zassert_equal(len, WS_MSG_BYTES);
}

/* The PIE unit stands in: the native image has none, and its pass flags a 0x7f or 0x80 byte of any payload. Off, the
 * packer takes its C path. */
static bool pie_stands_in;

bool ws_pack_copy_sum_pie(uint8_t *dst, const uint8_t *src, size_t length_bytes, uint64_t *sum, bool *clipped)
{
	if (!pie_stands_in) {
		return false;
	}
	*sum = ws_pack_copy_sum(dst, src, length_bytes);
	*clipped = true;
	return true;
}

/* a byte of 0x7f or 0x80 is two small samples in 4+4 bit items: the clip flag stays clear, where at 8+8 bit it is set.
 * Once with the C path, once with the PIE unit's flag set for every payload, which the packer must mask for 4+4 */
ZTEST(zsdr_web_pack, test_clip_flag_clear_for_4bit_items)
{
	const uint8_t *trailer = msg + VRT_DATA_HDR_BYTES + WS_PKT_PAYLOAD;
	uint8_t clear[VRT_TRAILER_BYTES];
	uint8_t clipped[VRT_TRAILER_BYTES];

	vrt_put_trailer(clear, vrt_trailer_word(false, false, false));
	vrt_put_trailer(clipped, vrt_trailer_word(false, true, false));
	memset(node, 0x80, sizeof(node));

	for (unsigned int pie = 0; pie < 2U; pie++) {
		struct ws_pack p;
		uint64_t sum;
		size_t len = 0;

		pie_stands_in = pie != 0U;
		ws_pack_init(&p, STREAM_ID);
		ws_pack_run(&p, VRT_RATE_4BIT_HZ, 0, false);
		zassert_equal(ws_pack_add_sum(&p, msg, &len, node, sizeof(node), 0, &sum), 0);
		zassert_mem_equal(trailer, clear, sizeof(clear), "4+4, pie %u", pie);

		len = 0;
		ws_pack_init(&p, STREAM_ID);
		ws_pack_run(&p, RATE, 0, false);
		zassert_equal(ws_pack_add_sum(&p, msg, &len, node, sizeof(node), 0, &sum), 0);
		zassert_mem_equal(trailer, clipped, sizeof(clipped), "8+8, pie %u", pie);
	}
	pie_stands_in = false;
}

/* the refusals of the 80 MS/s start in a row (vrt_pkt.h, as vrt_49_2 and zsdr-web count them): a new generation, and a
 * run that flows, start the count again; the give-up is the configuration's refusals at once, or the tries in a row */
ZTEST(zsdr_web_pack, test_refusals_count_in_a_row_and_flowing_resets)
{
	struct vrt_refusals refusals;

	vrt_refusals_init(&refusals);
	zassert_equal(vrt_refusals_add(&refusals, 7), 1U);
	zassert_equal(vrt_refusals_add(&refusals, 7), 2U);
	zassert_equal(vrt_refusals_add(&refusals, 8), 1U, "another generation");
	zassert_equal(vrt_refusals_add(&refusals, 8), 2U);
	vrt_refusals_flowed(&refusals);
	zassert_equal(vrt_refusals_add(&refusals, 8), 1U, "a run that flowed");

	zassert_true(vrt_rx80_giveup(-EINVAL, 1U, 12U));
	zassert_true(vrt_rx80_giveup(-ENOTSUP, 1U, 12U));
	zassert_false(vrt_rx80_giveup(-EIO, 11U, 12U));
	zassert_true(vrt_rx80_giveup(-EIO, 12U, 12U));
}

/* the context packet of the 80 MS/s run carries the payload format word 0xa00000c3 (4 bit items) */
ZTEST(zsdr_web_pack, test_context_has_the_4bit_payload_format)
{
	uint32_t words[32];
	int count = vrt_cmd_context(words, ARRAY_SIZE(words), STREAM_ID, VRT_RATE_4BIT_HZ, 2440000000ULL, 0, 1, 0, 0,
				    true, 0);
	bool found = false;

	zassert_true(count > 0);
	for (int w = 0; w < count; w++) {
		found = found || sys_be32_to_cpu(words[w]) == 0xa00000c3U;
	}
	zassert_true(found);
}

static struct slot slot;

ZTEST(zsdr_web_pack, test_slot_idle_starts_a_client)
{
	int displaced_sock;

	slot_init(&slot);
	zassert_false(slot_is_busy(&slot));
	zassert_equal(slot_offer(&slot, 10, &displaced_sock), SLOT_START);
	zassert_equal(displaced_sock, SLOT_NO_SOCKET);
	zassert_true(slot_is_busy(&slot));
	zassert_false(slot_next(&slot, &displaced_sock), "no pending client: the slot goes idle");
	zassert_false(slot_is_busy(&slot));
}

ZTEST(zsdr_web_pack, test_slot_replaces_live_client)
{
	int displaced_sock;
	int next_sock = 0;

	slot_init(&slot);
	zassert_equal(slot_offer(&slot, 10, &displaced_sock), SLOT_START);
	zassert_false(slot_evicted(&slot));
	zassert_equal(slot_offer(&slot, 11, &displaced_sock), SLOT_PENDED);
	zassert_equal(displaced_sock, SLOT_NO_SOCKET);
	zassert_true(slot_evicted(&slot), "the live client is told to leave");
	zassert_true(slot_next(&slot, &next_sock), "the teardown ended: the newer client takes over");
	zassert_equal(next_sock, 11);
	zassert_false(slot_evicted(&slot), "the new client is not evicted");
	zassert_true(slot_is_busy(&slot));
	zassert_false(slot_next(&slot, &next_sock));
}

ZTEST(zsdr_web_pack, test_slot_replaces_pending_client)
{
	int displaced_sock;
	int next_sock = 0;

	slot_init(&slot);
	zassert_equal(slot_offer(&slot, 10, &displaced_sock), SLOT_START);
	zassert_equal(slot_offer(&slot, 11, &displaced_sock), SLOT_PENDED);
	zassert_equal(slot_offer(&slot, 12, &displaced_sock), SLOT_PENDED);
	zassert_equal(displaced_sock, 11, "the pending one never started: it is closed");
	zassert_true(slot_next(&slot, &next_sock));
	zassert_equal(next_sock, 12);
}

ZTEST(zsdr_web_pack, test_slot_hung_teardown_refuses)
{
	int displaced_sock;

	slot_init(&slot);
	zassert_equal(slot_offer(&slot, 10, &displaced_sock), SLOT_START);
	zassert_equal(slot_offer(&slot, 11, &displaced_sock), SLOT_PENDED);
	zassert_equal(slot_hang(&slot), 11, "the pending client is handed back to be closed");
	zassert_equal(slot_offer(&slot, 12, &displaced_sock), SLOT_REFUSED);
	zassert_equal(displaced_sock, SLOT_NO_SOCKET);
	zassert_true(slot_is_busy(&slot));
}

/* A C model of the PIE kernel's output (src/pack_pie.S): lanes 0 to 3 sum the first four 16 bit halves of each 16 byte
 * block, lanes 4 to 7 the other four; byte lane k of the max and of the min is that of the bytes k of the blocks, both
 * starting at 0 */
static void pie_model(const uint8_t *bytes, size_t length_bytes, uint32_t out[WS_PIE_OUT_WORDS])
{
	int8_t *max_bytes = (int8_t *)&out[8];
	int8_t *min_bytes = (int8_t *)&out[12];

	memset(out, 0, WS_PIE_OUT_WORDS * sizeof(out[0]));
	for (size_t block = 0U; block < length_bytes; block += 16U) {
		for (unsigned int half = 0U; half < 8U; half++) {
			out[half] += (uint32_t)bytes[block + 2U * half] | ((uint32_t)bytes[block + 2U * half + 1U] << 8);
		}
		for (unsigned int k = 0U; k < 16U; k++) {
			const int8_t value = (int8_t)bytes[block + k];

			max_bytes[k] = MAX(max_bytes[k], value);
			min_bytes[k] = MIN(min_bytes[k], value);
		}
	}
}

/* the fold of the kernel's output is cs_sum() of the payload and the clip flag every byte's, for 0xff data (all lanes full),
 * random data and a lone 0x7f or 0x80 at every position */
ZTEST(zsdr_web_pack, test_pie_fold_matches_cs_sum_and_clipped)
{
	static uint8_t data[1360] __aligned(16);
	static const size_t lens[] = {16, 32, 48, 1360};
	uint32_t out[WS_PIE_OUT_WORDS];
	uint64_t sum;
	bool clipped;

	for (unsigned int pattern = 0U; pattern < 3U; pattern++) {
		for (size_t i = 0U; i < sizeof(data); i++) {
			data[i] = pattern == 0U ? 0xffU : lcg_byte();
			if (pattern == 2U && (data[i] == 0x7fU || data[i] == 0x80U)) {
				data[i] ^= 0x03U;
			}
		}
		for (unsigned int k = 0U; k < ARRAY_SIZE(lens); k++) {
			pie_model(data, lens[k], out);
			ws_pack_pie_fold(out, &sum, &clipped);
			zassert_equal(cs_fold(sum) % 0xffffU, cs_fold(cs_sum(data, lens[k])) % 0xffffU, "sum pattern %u len %zu",
				      pattern, lens[k]);
			zassert_equal(clipped, ws_pack_clipped(data, lens[k], 1U), "clip pattern %u len %zu", pattern, lens[k]);
		}
	}
	for (unsigned int value = 0x7fU; value <= 0x80U; value++) {
		for (size_t position = 0U; position < sizeof(data); position++) {
			memset(data, 0, sizeof(data));
			data[position] = (uint8_t)value;
			pie_model(data, sizeof(data), out);
			ws_pack_pie_fold(out, &sum, &clipped);
			zassert_true(clipped, "lone %02x at %zu", value, position);
			zassert_equal(cs_fold(sum) % 0xffffU, cs_fold(cs_sum(data, sizeof(data))) % 0xffffU);
		}
	}
}
