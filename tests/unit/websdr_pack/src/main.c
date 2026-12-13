/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * apps/websdr: the message packer against libvrt's encoding of the same packets (counter, time, loss bit), the
 * whole-packet and counter rules, and the control parser with its replies.
 */
#include <errno.h>
#include <string.h>

#include <zephyr/ztest.h>

#include <vrt/vrt_init.h>
#include <vrt/vrt_types.h>
#include <vrt/vrt_util.h>
#include <vrt/vrt_words.h>
#include <vrt/vrt_write.h>

#include "ctl.h"
#include "pack.h"
#include "slot.h"
#include "tcpframe.h"

ZTEST_SUITE(websdr_pack, NULL, NULL, NULL, NULL, NULL);

#define STREAM_ID 0x5d5d0002U
#define RATE      2500000U

static uint8_t node[WS_PKT_PAYLOAD] __aligned(4);
static uint8_t msg[WS_MSG_BYTES + 16];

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

ZTEST(websdr_pack, test_message_equals_libvrt)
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

ZTEST(websdr_pack, test_counter_continues_over_messages)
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

ZTEST(websdr_pack, test_loss_bit)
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
ZTEST(websdr_pack, test_tcp_segment_packet_of_1360_bytes)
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

/* the fused copy and sum equals the sum of the packet (aligned and unaligned samples) */
ZTEST(websdr_pack, test_add_sum_matches_cs_sum)
{
	enum { PAY = 1360, PKT = VRT_DATA_HDR_BYTES + PAY + VRT_TRAILER_BYTES };
	static uint8_t seg[4 + PKT + 8] __aligned(8);
	static uint8_t src[PAY + 4] __aligned(8);

	for (unsigned int off = 0; off < 2; off++) {
		struct ws_pack p;
		uint64_t sum = 0;
		size_t len = 0;

		for (unsigned int i = 0; i < sizeof(src); i++) {
			src[i] = (uint8_t)(i * 37U + off + 0xf0U);
		}
		ws_pack_init(&p, STREAM_ID);
		ws_pack_run(&p, RATE, 100, false);
		zassert_equal(ws_pack_add_sum(&p, seg + 4 + off * 2, &len, src + off * 2, PAY, 100, &sum), 0);
		zassert_equal(cs_fold(sum) % 0xffffU, cs_fold(cs_sum(seg + 4 + off * 2, PKT)) % 0xffffU);
	}
}

ZTEST(websdr_pack, test_run_index_space_with_offset)
{
	/* as stream.c does: the run starts at the boot-relative index, the nodes' ring index gets the offset added */
	struct ws_pack p;
	struct vrt_clock c;
	uint8_t want[WS_PKT_BYTES];
	size_t len = 0;
	const uint64_t ring0 = 777000U;
	const uint64_t boot0 = 123456789U;
	const uint64_t offset = boot0 - ring0;

	ws_pack_init(&p, STREAM_ID);
	fill(1);
	ws_pack_run(&p, RATE, boot0, false);
	for (unsigned int k = 0; k < 3U; k++) {
		uint64_t ring = ring0 + k * (sizeof(node) / 2U);

		zassert_equal(ws_pack_add(&p, msg, &len, node, sizeof(node), ring + offset), 0);
		vrt_clock_seek(&c, RATE, boot0 + k * (sizeof(node) / 2U));
		libvrt_packet(want, sizeof(want), node, sizeof(node), (uint8_t)k, c.sec, vrt_clock_ps(&c), false,
			      false);
		zassert_mem_equal(msg + k * WS_PKT_BYTES, want, WS_PKT_BYTES, "packet %u", k);
	}
}

static uint32_t lcg_state = 12345U;

static uint8_t lcg_byte(void)
{
	lcg_state = lcg_state * 1664525U + 1013904223U;
	return (uint8_t)(lcg_state >> 24);
}

/* the fused copy and sum equals the plain sum of the copy, at every length, for word and byte aligned buffers, for data
 * full of carries (0xff) and for random data */
ZTEST(websdr_pack, test_copy_sum_matches_cs_sum)
{
	static uint8_t src[WS_PKT_PAYLOAD + 8U] __aligned(4);
	static uint8_t dst[WS_PKT_PAYLOAD + 8U] __aligned(4);

	for (unsigned int fill = 0; fill < 3U; fill++) {
		for (size_t i = 0; i < sizeof(src); i++) {
			src[i] = fill == 0U ? 0xff : (fill == 1U ? lcg_byte() : (uint8_t)(i & 0x80U ? 0xffU : lcg_byte()));
		}
		for (unsigned int skew = 0; skew < 4U; skew += 3U) {
			for (size_t len = 4U; len <= WS_PKT_PAYLOAD; len += 4U) {
				memset(dst, 0, sizeof(dst));
				const uint64_t got = ws_pack_copy_sum(dst + skew, src + skew, len);

				zassert_mem_equal(dst + skew, src + skew, len, "copy fill %u skew %u len %zu", fill, skew, len);
				zassert_equal(cs_fold(got), cs_fold(cs_sum(src + skew, len)), "sum fill %u skew %u len %zu",
					      fill, skew, len);
			}
		}
	}
}

/* every byte value at every byte of a looked at word, and random words, against vrt_clipped() */
ZTEST(websdr_pack, test_clipped_matches_vrt_clipped)
{
	static uint32_t words[64];
	uint8_t *bytes = (uint8_t *)words;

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
		for (unsigned int round = 0; round < 20000U; round++) {
			for (size_t i = 0; i < sizeof(words); i++) {
				/* near the range's end often, so that hits and misses both happen */
				const uint8_t pick = lcg_byte();

				bytes[i] = (pick & 0x80U) ? (uint8_t)(0x7eU + (pick & 3U)) : pick;
			}
			zassert_equal(ws_pack_clipped(bytes, sizeof(words), stride), vrt_clipped(bytes, sizeof(words), stride),
				      "stride %u round %u", stride, round);
		}
	}
}

ZTEST(websdr_pack, test_mark_loss)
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

ZTEST(websdr_pack, test_over_range)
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

ZTEST(websdr_pack, test_bad_sizes)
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

ZTEST(websdr_pack, test_ctl_parse)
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
	zassert_equal(parse("{\"op\":\"rate\",\"sps\":40000000}", &r, &err), -EINVAL);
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

ZTEST(websdr_pack, test_ctl_replies)
{
	char buf[512];

	zassert_true(ctl_ack(buf, sizeof(buf), 17) > 0);
	zassert_str_equal(buf, "{\"op\":\"ack\",\"epoch\":17}");
	zassert_equal(ctl_ack(buf, 8, 1), -ENOSPC);

	zassert_true(ctl_err(buf, sizeof(buf), "bad \"x\"") > 0);
	zassert_str_equal(buf, "{\"op\":\"err\",\"msg\":\"bad \\\"x\\\"\"}");
	zassert_equal(ctl_err(buf, 12, "text"), -ENOSPC);

	zassert_true(ctl_info(buf, sizeof(buf), "coreboard", "0.1", 2) > 0);
	zassert_str_equal(buf,
			  "{\"board\":\"coreboard\",\"fw\":\"0.1\",\"proto\":\"1.0\","
			  "\"rates\":[640000,800000,1000000,1250000,1600000,2000000,2500000,3200000,4000000,5000000,8000000,10000000,16000000,20000000],"
			  "\"formats\":[\"8+8\"],\"freq_min_hz\":2200000000,\"freq_max_hz\":2900000000,"
			  "\"gains\":[0,1,2,\"auto\"]}");
	zassert_equal(ctl_info(buf, 40, "coreboard", "0.1", 2), -ENOSPC);
}

static struct slot slot;

ZTEST(websdr_pack, test_slot_idle_starts_a_client)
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

ZTEST(websdr_pack, test_slot_replaces_live_client)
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

ZTEST(websdr_pack, test_slot_replaces_pending_client)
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

ZTEST(websdr_pack, test_slot_hung_teardown_refuses)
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
