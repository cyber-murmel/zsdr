/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * apps/zsdr-web ring sender: checksums and header stamping (tcpframe.c), the sender state machine and slot pool
 * (ring_tcp.c), the ACK frame matcher (ackparse.c).
 */
#include <string.h>

#include <zephyr/ztest.h>

#include "ackparse.h"
#include "ring_tcp.h"
#include "tcpframe.h"

ZTEST_SUITE(zsdr_web_ring, NULL, NULL, NULL, NULL, NULL);

#define SEGLEN 1388U

static uint32_t rng_state = 12345;

static uint32_t rnd(void)
{
	rng_state = rng_state * 1664525U + 1013904223U;
	return rng_state >> 8;
}

static const uint8_t PEER_MAC[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
static const uint8_t OUR_MAC[6] = {0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee};
static const uint8_t IP4_US[4] = {192, 168, 7, 2};
static const uint8_t IP4_PEER[4] = {192, 168, 7, 99};
static const uint8_t IP6_US[16] = {0xfd, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2};
static const uint8_t IP6_PEER[16] = {0xfd, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xca, 0xfe, 0xf0, 0x0d};

/* ---- checksums ---- */

ZTEST(zsdr_web_ring, test_sum_rfc1071_and_odd_length)
{
	/* the example of RFC 1071 section 3 */
	static const uint8_t d[] = {0x00, 0x01, 0xf2, 0x03, 0xf4, 0xf5, 0xf6, 0xf7};

	zassert_equal(cs_fold(cs_sum(d, sizeof(d))), 0xddf2);
	zassert_equal(cs_finish(cs_sum(d, sizeof(d))), 0x220d);
	/* odd length: the last byte is the high byte of a word */
	zassert_equal(cs_fold(cs_sum(d, 7)), cs_fold(0x0001U + 0xf203U + 0xf4f5U + 0xf600U));
	zassert_equal(cs_sum(d, 0), 0);
	/* unaligned start gives the same */
	uint8_t shifted[9];

	memcpy(shifted + 1, d, sizeof(d));
	zassert_equal(cs_sum(shifted + 1, sizeof(d)), cs_sum(d, sizeof(d)));
}

static bool same_cs(uint16_t a, uint16_t b)
{
	return a == b || (a == 0U && b == 0xffffU) || (a == 0xffffU && b == 0U);
}

ZTEST(zsdr_web_ring, test_update16_equals_recompute)
{
	uint8_t d[64];

	for (unsigned int round = 0; round < 2000; round++) {
		uint16_t c, nc, old, now;
		const unsigned int w = rnd() % 32U;

		for (unsigned int i = 0; i < sizeof(d); i++) {
			d[i] = (uint8_t)rnd();
		}
		if ((round & 3U) == 0U) {
			/* sparse data: sums near 0 and 0xffff */
			memset(d, 0, sizeof(d));
			d[2 * w] = 0xff;
			d[2 * w + 1] = (round & 4U) ? 0xff : 0;
		}
		c = cs_finish(cs_sum(d, sizeof(d)));
		old = (uint16_t)((d[2 * w] << 8) | d[2 * w + 1]);
		now = (round & 8U) ? (uint16_t)rnd() : ((round & 16U) ? 0xffff : 0);
		d[2 * w] = (uint8_t)(now >> 8);
		d[2 * w + 1] = (uint8_t)now;
		nc = cs_update16(c, old, now);
		zassert_true(same_cs(nc, cs_finish(cs_sum(d, sizeof(d)))), "round %u: %04x vs %04x", round, nc,
			     cs_finish(cs_sum(d, sizeof(d))));
	}
}

ZTEST(zsdr_web_ring, test_update_corner_ffff_0000)
{
	/* data that sums to 0xffff, one word goes to 0: the sum becomes 0 (all zero data), the complement 0xffff;
	 * equation 3 gives 0x0000 for it, the same sum
	 */
	uint8_t d[4] = {0xff, 0xff, 0, 0};
	const uint16_t c = cs_finish(cs_sum(d, 4));

	zassert_equal(c, 0x0000);
	d[0] = d[1] = 0;
	zassert_equal(cs_finish(cs_sum(d, 4)), 0xffff);
	zassert_equal(cs_update16(c, 0xffff, 0), 0x0000);
	zassert_true(same_cs(cs_update16(c, 0xffff, 0), 0xffff));
	/* and back */
	zassert_equal(cs_update16(0xffff, 0, 0xffff), 0x0000);
	/* the 32 bit form */
	zassert_true(same_cs(cs_update32(c, 0xffff0000U, 0), 0xffff));
	/* a sum replaced: 0xffff and 0 are one sum, the segment checksum comes out the same */
	zassert_equal(cs_fold(cs_sum_replace32(0xffffU, 0xffff0000U, 0)) % 0xffffU, 0);
}

static void fill_random(uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		p[i] = (uint8_t)rnd();
	}
}

static void check_stamp(bool v6, uint16_t paylen)
{
	struct tf_tmpl t;
	uint8_t frame[TF_HDR6_LEN + SEGLEN + 1];
	const uint8_t *ip, *tcp;
	const uint8_t *src = v6 ? IP6_US : IP4_US, *dst = v6 ? IP6_PEER : IP4_PEER;
	size_t hl;

	fill_random(frame + TF_HDR6_LEN, paylen);
	tf_tmpl_init(&t, PEER_MAC, OUR_MAC, v6, src, dst, 80, 51234);
	zassert_equal(t.len, v6 ? TF_HDR6_LEN : TF_HDR4_LEN);
	hl = tf_stamp(&t, frame, 0xfffffff0U, 0x12345678U, 65535, TF_ACK | TF_PSH, paylen, cs_sum(frame + TF_HDR6_LEN, paylen),
		      0xbeef);
	zassert_equal(hl, t.len);
	/* the payload follows the headers */
	memmove(frame + hl, frame + TF_HDR6_LEN, paylen);
	zassert_mem_equal(frame, PEER_MAC, 6);
	zassert_mem_equal(frame + 6, OUR_MAC, 6);
	ip = frame + TF_ETH_LEN;
	tcp = ip + (v6 ? TF_IP6_LEN : TF_IP4_LEN);
	if (v6) {
		zassert_equal((ip[4] << 8) | ip[5], TF_TCP_LEN + paylen);
	} else {
		zassert_equal((ip[2] << 8) | ip[3], TF_IP4_LEN + TF_TCP_LEN + paylen);
		zassert_equal((ip[4] << 8) | ip[5], 0xbeef);
		zassert_equal(cs_finish(cs_sum(ip, TF_IP4_LEN)), 0, "IPv4 header checksum");
		zassert_equal(ip[6] & 0x40, 0x40, "DF");
	}
	zassert_equal(tcp[0] << 8 | tcp[1], 80);
	zassert_equal(tcp[2] << 8 | tcp[3], 51234);
	zassert_equal(tcp[4], 0xff);
	zassert_equal(tcp[7], 0xf0);
	zassert_equal(tcp[13], TF_ACK | TF_PSH);
	/* the whole segment with its checksum field checks out (sum 0xffff, finish 0) */
	zassert_equal(tf_tcp_checksum(src, dst, v6, tcp, TF_TCP_LEN + paylen), 0, "v6=%d len %u", v6, paylen);
	/* and the field is what recomputation over the zeroed field gives */
	uint8_t seg[TF_TCP_LEN + SEGLEN + 1];
	const uint16_t field = (uint16_t)((tcp[16] << 8) | tcp[17]);

	memcpy(seg, tcp, TF_TCP_LEN + paylen);
	seg[16] = seg[17] = 0;
	zassert_equal(tf_tcp_checksum(src, dst, v6, seg, TF_TCP_LEN + paylen), field);
}

ZTEST(zsdr_web_ring, test_stamp_equals_full_segment_sum)
{
	for (unsigned int round = 0; round < 50; round++) {
		check_stamp(false, SEGLEN);
		check_stamp(true, SEGLEN);
		/* odd and short payloads (control bytes), none */
		check_stamp(false, (uint16_t)(1 + rnd() % 300));
		check_stamp(true, (uint16_t)(1 + rnd() % 300));
	}
	check_stamp(false, 0);
	check_stamp(true, 0);
}

ZTEST(zsdr_web_ring, test_mark_loss_odd_length_refused)
{
	uint8_t pay[SEGLEN + 1] = {0};
	uint64_t sum = cs_sum(pay, SEGLEN + 1);

	zassert_false(tf_mark_loss(pay, SEGLEN + 1, &sum));
	zassert_equal(pay[SEGLEN - 3], 0);
	zassert_false(tf_mark_loss(pay, 2, &sum));
	zassert_equal(sum, 0U);
}

ZTEST(zsdr_web_ring, test_mark_loss_fixes_sum)
{
	uint8_t pay[SEGLEN];
	uint64_t sum;
	uint32_t trailer;

	for (unsigned int round = 0; round < 200; round++) {
		fill_random(pay, sizeof(pay));
		if (round & 1U) {
			memset(pay, 0, sizeof(pay));
		}
		/* a trailer with some indicators set, not the loss ones */
		pay[sizeof(pay) - 4] &= 0xfe;
		pay[sizeof(pay) - 2] &= 0xef;
		sum = cs_sum(pay, sizeof(pay));
		zassert_true(tf_mark_loss(pay, sizeof(pay), &sum));
		trailer = ((uint32_t)pay[SEGLEN - 4] << 24) | (pay[SEGLEN - 3] << 16) | (pay[SEGLEN - 2] << 8) | pay[SEGLEN - 1];
		zassert_equal(trailer & TF_TRAILER_LOSS, TF_TRAILER_LOSS);
		zassert_equal(cs_fold(sum) % 0xffffU, cs_fold(cs_sum(pay, sizeof(pay))) % 0xffffU);
		/* idempotent */
		zassert_false(tf_mark_loss(pay, sizeof(pay), &sum));
	}
	/* a segment stamped with the fixed sum is valid */
	struct tf_tmpl t;
	uint8_t frame[TF_HDR4_LEN + SEGLEN];

	fill_random(pay, sizeof(pay));
	pay[SEGLEN - 4] &= 0xfe;
	pay[SEGLEN - 2] &= 0xef;
	sum = cs_sum(pay, sizeof(pay));
	tf_mark_loss(pay, sizeof(pay), &sum);
	tf_tmpl_init(&t, PEER_MAC, OUR_MAC, false, IP4_US, IP4_PEER, 80, 4000);
	tf_stamp(&t, frame, 1, 2, 3, TF_ACK, sizeof(pay), sum, 7);
	memcpy(frame + TF_HDR4_LEN, pay, sizeof(pay));
	zassert_equal(tf_tcp_checksum(IP4_US, IP4_PEER, false, frame + TF_ETH_LEN + TF_IP4_LEN, TF_TCP_LEN + SEGLEN), 0);
}

/* ---- the slot pool ---- */

#define NSLOT 8U
#define NCTL  2U

static struct rs_slot slots[NSLOT];
static struct rs_pool pool;
static uint32_t pseq;

static void pool_reset(void)
{
	rs_init(&pool, slots, NSLOT, NCTL);
	rs_set_gen(&pool, 1);
	pseq = 100;
}

/* the producer makes one data slot; returns its id or -1 */
static int produce_gen(uint32_t gen)
{
	const int id = rs_take(&pool);

	if (id >= 0) {
		rs_ready(&pool, (uint16_t)id, SEGLEN, 0, gen, pseq);
	}
	pseq++;
	return id;
}

static int produce(void)
{
	return produce_gen(1);
}

ZTEST(zsdr_web_ring, test_pool_fifo_and_free)
{
	struct rs_item it;

	pool_reset();
	zassert_equal(rs_free_count(&pool), NSLOT);
	zassert_false(rs_peek(&pool, &it));
	for (unsigned int i = 0; i < NSLOT - NCTL; i++) {
		zassert_equal(produce(), (int)i);
	}
	zassert_equal(rs_free_count(&pool), NCTL);
	zassert_true(rs_peek(&pool, &it));
	zassert_equal(it.slot, 0);
	zassert_false(it.loss);
	rs_pop(&pool);
	zassert_equal(slots[0].state, RS_SENT);
	rs_acked(&pool, 0);
	zassert_equal(slots[0].state, RS_FREE);
	zassert_equal(rs_free_count(&pool), NCTL + 1U);
}

ZTEST(zsdr_web_ring, test_pool_drop_oldest_never_touches_inflight)
{
	struct rs_item it;
	const unsigned int nd = NSLOT - NCTL;

	pool_reset();
	for (unsigned int i = 0; i < nd; i++) {
		produce();
	}
	/* two in flight */
	for (unsigned int i = 0; i < 2; i++) {
		zassert_true(rs_peek(&pool, &it));
		rs_pop(&pool);
	}
	zassert_equal(slots[0].state, RS_SENT);
	zassert_equal(slots[1].state, RS_SENT);
	/* no free slot: the oldest unsent (2) is taken, 0 and 1 stay */
	zassert_equal(rs_take(&pool), 2);
	zassert_equal(pool.dropped_oldest, 1);
	rs_ready(&pool, 2, SEGLEN, 0, 1, pseq++);
	/* all but 0 and 1 unsent: drop until none is left, then -1 */
	for (unsigned int i = 0; i < nd - 2U; i++) {
		const int id = rs_take(&pool);

		zassert_true(id >= 2 && id < (int)nd, "id %d", id);
		rs_ready(&pool, (uint16_t)id, SEGLEN, 0, 1, pseq++);
	}
	zassert_equal(slots[0].state, RS_SENT);
	zassert_equal(slots[1].state, RS_SENT);
	/* everything in flight: nothing to take */
	for (unsigned int i = 0; i < nd - 2U; i++) {
		zassert_true(rs_peek(&pool, &it));
		rs_pop(&pool);
	}
	zassert_equal(rs_take(&pool), -1);
	zassert_equal(pool.dropped_oldest, 1U + nd - 2U);
}

ZTEST(zsdr_web_ring, test_pool_loss_bit_on_next_sent_slot)
{
	struct rs_item it;
	const unsigned int nd = NSLOT - NCTL;

	pool_reset();
	/* the first slots: no loss, a run starts */
	produce();
	zassert_true(rs_peek(&pool, &it));
	zassert_false(it.loss);
	rs_pop(&pool);
	for (unsigned int i = 0; i < nd - 1U; i++) {
		produce();
	}
	/* the producer is faster than the sender: the next take gives up the oldest unsent (slot 1) */
	zassert_equal(produce(), 1);
	zassert_equal(pool.dropped_oldest, 1);
	/* ready order now 2, 3, ..., 1(new): the first of them shows a gap, once */
	zassert_true(rs_peek(&pool, &it));
	zassert_equal(it.slot, 2);
	zassert_true(it.loss, "prod_seq jumped");
	zassert_true(rs_peek(&pool, &it));
	zassert_true(it.loss, "peek does not consume it");
	rs_pop(&pool);
	zassert_equal(pool.losses, 1);
	zassert_true(rs_peek(&pool, &it));
	zassert_false(it.loss);
	rs_pop(&pool);
}

ZTEST(zsdr_web_ring, test_pool_generation_filter)
{
	struct rs_item it;

	pool_reset();
	produce_gen(1);
	produce_gen(1);
	rs_set_gen(&pool, 2); /* a setting changed: the two are of the old run */
	produce_gen(2);
	zassert_true(rs_peek(&pool, &it));
	zassert_equal(it.slot, 2, "the stale slots 0 and 1 are skipped");
	zassert_false(it.loss, "no loss across a run");
	zassert_equal(pool.stale, 2);
	zassert_equal(slots[0].state, RS_FREE);
	zassert_equal(slots[1].state, RS_FREE);
	rs_pop(&pool);
}

/* a node of three segments, `more` on all but the last; returns the first slot id */
static int produce_node(uint32_t gen)
{
	int first = -1;

	for (unsigned int k = 0; k < 3U; k++) {
		const int id = rs_take(&pool);

		zassert_true(id >= 0);
		first = first < 0 ? id : first;
		rs_ready_node(&pool, (uint16_t)id, SEGLEN, 0, gen, pseq++, k + 1U < 3U);
	}
	return first;
}

ZTEST(zsdr_web_ring, test_node_ws_header_byte_per_segment)
{
	zassert_equal(rs_ws_byte0(0, 3), 0x02, "binary, FIN=0");
	zassert_equal(rs_ws_byte0(1, 3), 0x00, "continuation, FIN=0");
	zassert_equal(rs_ws_byte0(2, 3), 0x80, "continuation, FIN=1");
	zassert_equal(rs_ws_byte0(0, 1), 0x82, "a single segment is a whole binary message");
	zassert_equal(rs_ws_byte0(0, 2), 0x02);
	zassert_equal(rs_ws_byte0(1, 2), 0x80);
}

ZTEST(zsdr_web_ring, test_node_control_waits_for_the_last_segment)
{
	struct rs_item it;
	int c0;
	int first;

	pool_reset();
	first = produce_node(1);

	zassert_true(rs_peek(&pool, &it));
	zassert_equal(it.slot, first);
	rs_pop(&pool); /* segment 0 is out: the node is open */
	c0 = rs_ctl_take(&pool);
	zassert_true(c0 >= 0);
	rs_ctl_ready(&pool, (uint16_t)c0, 100, 0);
	zassert_true(rs_peek(&pool, &it));
	zassert_equal(it.slot, first + 1, "the control frame must not split the message");
	rs_pop(&pool);
	zassert_true(rs_peek(&pool, &it));
	zassert_equal(it.slot, first + 2);
	rs_pop(&pool); /* the last segment: the node is closed */
	zassert_true(rs_peek(&pool, &it));
	zassert_equal(it.slot, c0, "control goes out after the node");
	rs_pop(&pool);
	zassert_false(rs_peek(&pool, &it));
}

ZTEST(zsdr_web_ring, test_node_gen_change_mid_node_sends_the_rest)
{
	struct rs_item it;
	int first;

	pool_reset();
	first = produce_node(1);

	zassert_true(rs_peek(&pool, &it));
	rs_pop(&pool);
	rs_set_gen(&pool, 2); /* a setting changed while the node is half out */
	for (unsigned int k = 1; k < 3U; k++) {
		zassert_true(rs_peek(&pool, &it));
		zassert_equal(it.slot, first + (int)k, "the open node is finished");
		rs_pop(&pool);
	}
	zassert_equal(pool.stale, 0U);
	zassert_false(rs_peek(&pool, &it));
}

ZTEST(zsdr_web_ring, test_node_gen_change_before_node_drops_it_whole)
{
	struct rs_item it;
	int next;

	pool_reset();

	produce_node(1);
	rs_set_gen(&pool, 2);
	next = produce_node(2);
	zassert_true(rs_peek(&pool, &it));
	zassert_equal(it.slot, next, "the stale node is gone as a whole");
	zassert_equal(pool.stale, 3U);
	zassert_false(pool.node_open);
	rs_pop(&pool);
	zassert_true(pool.node_open);
	rs_drop_unsent(&pool);
	zassert_false(pool.node_open, "a dropped node does not block control");
}

ZTEST(zsdr_web_ring, test_pool_control_first_and_reserved)
{
	struct rs_item it;
	int c0, c1;

	pool_reset();
	for (unsigned int i = 0; i < NSLOT - NCTL; i++) {
		produce();
	}
	/* data slots are all taken, the control ones are not touched */
	c0 = rs_ctl_take(&pool);
	c1 = rs_ctl_take(&pool);
	zassert_true(c0 >= (int)(NSLOT - NCTL) && c1 >= (int)(NSLOT - NCTL) && c0 != c1);
	zassert_equal(rs_ctl_take(&pool), -1);
	rs_ctl_ready(&pool, (uint16_t)c0, 100, 0);
	zassert_true(rs_peek(&pool, &it));
	zassert_equal(it.slot, c0, "control before data");
	zassert_equal(it.len, 100);
	zassert_false(it.loss);
	rs_pop(&pool);
	zassert_true(rs_peek(&pool, &it));
	zassert_equal(it.slot, 0);
	/* a control slot does not disturb the gap check */
	zassert_false(it.loss);
	rs_put_back(&pool, (uint16_t)c1);
	rs_acked(&pool, (uint16_t)c0);
	zassert_equal(rs_free_count(&pool), 2U);
}

/* ZSDR_WEB_STAGING: the data slots are the cells, ids 0..ncell-1, the control slots follow them */
ZTEST(zsdr_web_ring, test_pool_cell_ids_data_first_control_last)
{
	enum { NCELL = 30, NCTL_CELL = 4 };
	static struct rs_slot cslots[NCELL + NCTL_CELL];
	static struct rs_pool cpool;

	rs_init(&cpool, cslots, NCELL + NCTL_CELL, NCTL_CELL);
	rs_set_gen(&cpool, 1);
	for (int i = 0; i < NCELL; i++) {
		zassert_equal(rs_take(&cpool), i, "data ids are the cell indices");
	}
	zassert_equal(rs_take(&cpool), -1, "the cells are the window");
	for (int i = 0; i < NCTL_CELL; i++) {
		zassert_true(rs_ctl_take(&cpool) >= NCELL, "control ids lie beyond the cells");
	}
}

ZTEST(zsdr_web_ring, test_pool_acked_waits_for_mac)
{
	struct rs_item it;

	pool_reset();
	produce();
	zassert_true(rs_peek(&pool, &it));
	rs_pop(&pool);
	rs_tx_begin(&pool, 0);
	rs_tx_begin(&pool, 0); /* a retransmission too */
	rs_acked(&pool, 0);
	zassert_equal(slots[0].state, RS_ACKED);
	zassert_false(rs_take(&pool) == 0, "not reusable while the MAC reads it");
	rs_tx_done(&pool, 0);
	zassert_equal(slots[0].state, RS_ACKED);
	rs_tx_done(&pool, 0);
	zassert_equal(slots[0].state, RS_FREE);
}

ZTEST(zsdr_web_ring, test_pool_drop_unsent)
{
	struct rs_item it;

	pool_reset();
	produce();
	produce();
	zassert_true(rs_peek(&pool, &it));
	rs_pop(&pool);
	rs_drop_unsent(&pool);
	zassert_equal(slots[0].state, RS_SENT);
	zassert_equal(slots[1].state, RS_FREE);
	zassert_false(rs_peek(&pool, &it));
}

/* ---- the sender ---- */

#define BIGSLOT 128U

static struct rs_slot bslots[BIGSLOT];
static struct rs_pool bpool;
static struct rt rt;
static uint32_t bprod;

static bool mac_hold; /* the MAC keeps the frames: no rs_tx_done() */

static void rt_setup(uint32_t nxt, uint16_t win, bool sack)
{
	mac_hold = false;
	rs_init(&bpool, bslots, BIGSLOT, 4);
	rs_set_gen(&bpool, 1);
	bprod = 0;
	rt_init(&rt, &rs_rt_ops, &bpool, nxt, win, 5000, sack, 0);
}

static void feed(unsigned int n)
{
	for (unsigned int i = 0; i < n; i++) {
		const int id = rs_take(&bpool);

		zassert_true(id >= 0);
		rs_ready(&bpool, (uint16_t)id, SEGLEN, 0, 1, bprod++);
	}
}

/* poll until nothing is left to send; returns the number of frames, keeps the last tx */
static struct rt_tx sent[200];

static unsigned int drain(uint32_t now)
{
	unsigned int n = 0;
	struct rt_tx tx;

	for (;;) {
		rt_poll(&rt, now, &tx);
		if (tx.kind == RT_TX_NONE) {
			return n;
		}
		sent[n++] = tx;
		zassert_true(n < ARRAY_SIZE(sent));
		if (!mac_hold && (tx.kind == RT_TX_NEW || tx.kind == RT_TX_RETX)) {
			rs_tx_done(&bpool, tx.slot); /* rt_poll() took the reference; the MAC is done at once */
		}
		if (tx.kind == RT_TX_ABORT) {
			return n;
		}
	}
}

static struct rt_ack ack(uint32_t a, uint16_t win, uint32_t seq)
{
	struct rt_ack k = {.seq = seq, .ack = a, .win = win, .flags = 0x10};

	return k;
}

static uint32_t seq_of(unsigned int k)
{
	return 1000U + SEGLEN * k;
}

ZTEST(zsdr_web_ring, test_rt_window_limit)
{
	rt_setup(1000, 65535, false);
	feed(60);
	/* 47 * 1388 = 65236 fit in 65535, the 48th does not */
	zassert_equal(drain(0), 47U);
	zassert_equal(rt.nxt, 1000U + 47U * SEGLEN);
	zassert_equal(sent[0].kind, RT_TX_NEW);
	zassert_equal(sent[0].seq, 1000U);
	zassert_equal(sent[46].seq, seq_of(46));
	/* an ACK of two opens room for two */
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(2), .win = 65535, .flags = 0x10}, 5),
		      RT_ACK_ADVANCED);
	zassert_equal(drain(5), 2U);
	zassert_equal(rt.una, seq_of(2));
	/* the slots of acked segments are free again */
	zassert_equal(bslots[0].state, RS_FREE);
	zassert_equal(bslots[2].state, RS_SENT);
	/* a smaller window shuts it: nothing new while the flight fills it */
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5001, .ack = seq_of(4), .win = 3 * SEGLEN, .flags = 0x10}, 6);
	zassert_equal(drain(6), 0U);
	/* the window moves with the left edge: 3 segments above 4 are in flight (4..6 are sent, 47+2=49 sent) */
	zassert_equal(rt.wnd, 3U * SEGLEN);
}

/* the interrupt's clock can be 1 ms behind the time the segment was sent at: the RTT is 0, not 2^32 - 1 */
ZTEST(zsdr_web_ring, test_rt_ack_clock_behind_time_start)
{
	rt_setup(1000, 65535, false);
	feed(4);
	zassert_equal(drain(100), 4U);
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(4), .win = 65535, .flags = 0x10}, 99),
		      RT_ACK_ADVANCED);
	zassert_true(rt.have_rtt);
	zassert_true(rt.srtt < 10U, "srtt %u", rt.srtt);
	zassert_true(rt.rto < RT_RTO_MAX_MS, "rto %u", rt.rto);
}

/* an ACK above snd_nxt is not consumed: the interrupt must give the frame to the stack */
ZTEST(zsdr_web_ring, test_rt_high_ack_is_ignored)
{
	rt_setup(1000, 65535, false);
	feed(2);
	zassert_equal(drain(0), 2U);
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = rt.nxt + 1U, .win = 65535, .flags = 0x10}, 1),
		      RT_ACK_IGNORED);
	zassert_equal(rt.una, 1000U);
}

ZTEST(zsdr_web_ring, test_rt_zero_window_and_probe)
{
	rt_setup(1000, 0, false);
	feed(2);
	zassert_equal(drain(0), 0U, "nothing goes into a closed window");
	/* the first poll armed the persist timer at the RTO */
	zassert_equal(rt_wait_ms(&rt, 0), RT_RTO_INIT_MS);
	zassert_equal(drain(RT_RTO_INIT_MS - 1U), 0U);
	zassert_equal(drain(RT_RTO_INIT_MS), 1U);
	zassert_equal(sent[0].kind, RT_TX_PROBE);
	zassert_equal(sent[0].seq, 999U, "una - 1");
	zassert_equal(sent[0].len, 0);
	/* backoff: 400, 800, ... while the window stays shut for less than RT_ZERO_WINDOW_MS */
	uint32_t t = RT_RTO_INIT_MS, step = 2U * RT_RTO_INIT_MS;

	for (unsigned int i = 0; i < 4; i++) {
		zassert_equal(drain(t + step - 1U), 0U);
		t += step;
		zassert_equal(drain(t), 1U, "probe %u", i);
		step *= 2U;
	}
	zassert_true(t < RT_ZERO_WINDOW_MS);
	/* the peer opens the window with a probe answer: ack == una, a new window */
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = 1000, .win = 65535, .flags = 0x10}, t),
		      RT_ACK_WINDOW);
	zassert_equal(drain(t), 2U);
	zassert_equal(sent[0].kind, RT_TX_NEW);
	/* no probe afterwards */
	zassert_false(rt.persist_armed);
}

ZTEST(zsdr_web_ring, test_rt_zero_window_for_10s_aborts_a_frozen_reader)
{
	rt_setup(1000, 0, false);
	feed(2);
	zassert_equal(drain(0), 0U);
	/* the peer lives (its probe answers keep coming, not modelled: they change nothing), the window stays shut */
	for (uint32_t t = 0; t < RT_ZERO_WINDOW_MS; t += 100U) {
		drain(t);
		zassert_false(rt.aborted, "aborted at %u ms", t);
	}
	zassert_equal(drain(RT_ZERO_WINDOW_MS), 1U);
	zassert_equal(sent[0].kind, RT_TX_ABORT);
	zassert_true(rt.aborted);
	zassert_true(rt.abort_zero_window, "the log names the shut window");
	zassert_equal(rt.st.aborts, 1U);
}

ZTEST(zsdr_web_ring, test_rt_zero_window_wake_ends_on_the_limit_not_on_a_later_probe)
{
	uint32_t t = 0;

	rt_setup(1000, 0, false);
	feed(2);
	zassert_equal(drain(0), 0U);
	/* the probes at 0.2 s, 0.6 s ... 6.2 s, the next one would be at 12.6 s: the sender wakes at 10 s */
	for (unsigned int guard = 0; guard < 20U && !rt.aborted; guard++) {
		t += rt_wait_ms(&rt, t);
		drain(t);
	}
	zassert_true(rt.aborted);
	zassert_equal(t, RT_ZERO_WINDOW_MS);
}

ZTEST(zsdr_web_ring, test_rt_zero_window_reopened_in_time_keeps_the_peer)
{
	rt_setup(1000, 0, false);
	feed(2);
	zassert_equal(drain(0), 0U);
	zassert_equal(drain(RT_ZERO_WINDOW_MS - 1U) , 1U, "a probe, no abort");
	/* the reader resumed just before the limit: the window opens and the data go */
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = 1000, .win = 65535, .flags = 0x10},
				RT_ZERO_WINDOW_MS - 1U), RT_ACK_WINDOW);
	zassert_equal(drain(RT_ZERO_WINDOW_MS - 1U), 2U);
	zassert_false(rt.aborted);
	zassert_false(rt.persist_armed);
}

ZTEST(zsdr_web_ring, test_rt_window_smaller_than_slot_probes)
{
	rt_setup(1000, SEGLEN - 1U, false);
	feed(1);
	zassert_equal(drain(0), 0U);
	zassert_equal(drain(RT_RTO_INIT_MS), 1U);
	zassert_equal(sent[0].kind, RT_TX_PROBE);
}

ZTEST(zsdr_web_ring, test_rt_three_dupacks_retransmit_once)
{
	rt_setup(1000, 65535, false);
	feed(8);
	zassert_equal(drain(0), 8U);
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(1), .win = 65535, .flags = 0x10}, 1),
		      RT_ACK_ADVANCED);
	for (unsigned int i = 0; i < 2; i++) {
		zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(1), .win = 65535, .flags = 0x10}, 2),
			      RT_ACK_DUP);
		zassert_equal(drain(2), 0U, "two dupacks are not enough");
	}
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(1), .win = 65535, .flags = 0x10}, 2), RT_ACK_DUP);
	zassert_equal(drain(2), 1U);
	zassert_equal(sent[0].kind, RT_TX_RETX);
	zassert_equal(sent[0].seq, seq_of(1));
	zassert_equal(sent[0].slot, 1);
	zassert_equal(rt.st.retx_fast, 1U);
	/* more dupacks: no second copy */
	for (unsigned int i = 0; i < 10; i++) {
		rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(1), .win = 65535, .flags = 0x10}, 3);
	}
	zassert_equal(drain(3), 0U);
	/* a window change with the same ACK is no dupack */
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5001, .ack = seq_of(1), .win = 60000, .flags = 0x10}, 3),
		      RT_ACK_WINDOW);
	/* the ACK of all ends the recovery */
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5001, .ack = seq_of(8), .win = 60000, .flags = 0x10}, 4);
	zassert_false(rt.in_recovery);
	zassert_equal(rt.cnt, 0);
}

static struct rt_ack sack_ack(uint32_t a, unsigned int nb, const unsigned int (*blocks)[2])
{
	struct rt_ack k = ack(a, 65535, 5000);

	k.nsack = (uint8_t)nb;
	for (unsigned int i = 0; i < nb; i++) {
		k.sack[i][0] = seq_of(blocks[i][0]);
		k.sack[i][1] = seq_of(blocks[i][1]);
	}
	return k;
}

ZTEST(zsdr_web_ring, test_rt_sack_retransmits_the_hole_only)
{
	static const unsigned int b1[][2] = {{2, 3}};
	static const unsigned int b2[][2] = {{2, 4}};
	static const unsigned int b3[][2] = {{2, 5}, {7, 8}};
	struct rt_ack k;

	rt_setup(1000, 65535, true);
	feed(10);
	zassert_equal(drain(0), 10U);
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(1), .win = 65535, .flags = 0x10}, 1);
	k = sack_ack(seq_of(1), 1, b1);
	rt_ack_in(&rt, &k, 2);
	k = sack_ack(seq_of(1), 1, b2);
	rt_ack_in(&rt, &k, 2);
	zassert_equal(drain(2), 0U, "two SACKed segments above the hole: not lost yet");
	k = sack_ack(seq_of(1), 2, b3);
	rt_ack_in(&rt, &k, 2);
	/* 1 has 3 SACKed segments above it (2, 3, 4); 5 and 6 are holes with one SACKed segment (7) above: not lost */
	zassert_equal(drain(2), 1U);
	zassert_equal(sent[0].kind, RT_TX_RETX);
	zassert_equal(sent[0].seq, seq_of(1));
	zassert_equal(rt.st.retx_sack + rt.st.retx_fast, 1U, "the third dupack and IsLost agree on one hole");
	zassert_equal(drain(3), 0U, "once");
	/* the retransmission fills the hole: the ACK jumps over the SACKed segments (partial: 5 and 6 are open) */
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(5), .win = 65535, .flags = 0x10}, 4);
	/* with SACK a partial ACK marks nothing itself: 5 and 6 have one SACKed segment (7) above, not lost yet */
	zassert_equal(drain(4), 0U);
	zassert_equal(rt.st.retx_partial, 0U);
	/* three SACKed segments above 5 make it lost */
	feed(3);
	drain(4);
	k = sack_ack(seq_of(5), 1, (const unsigned int (*)[2])&(const unsigned int[2]){7, 11});
	k.win = 50000;
	rt_ack_in(&rt, &k, 5);
	zassert_equal(drain(5), 2U, "5 and 6, four SACKed segments above each");
	zassert_equal(sent[0].seq, seq_of(5));
	zassert_equal(sent[1].seq, seq_of(6));
	zassert_equal(sent[0].kind, RT_TX_RETX);
}

ZTEST(zsdr_web_ring, test_rt_sack_islost_without_dupacks)
{
	static const unsigned int b[][2] = {{2, 5}, {7, 8}};
	struct rt_ack k;

	rt_setup(1000, 65535, true);
	feed(10);
	drain(0);
	/* one ACK that also changes the window (no dupack): three SACKed segments above segment 1 */
	k = sack_ack(seq_of(1), 2, b);
	k.win = 60000;
	rt_ack_in(&rt, &k, 1);
	zassert_equal(rt.dupacks, 0U);
	zassert_equal(drain(1), 1U);
	zassert_equal(sent[0].seq, seq_of(1));
	zassert_equal(rt.st.retx_sack, 1U);
	zassert_equal(rt.st.retx_fast, 0U);
	zassert_true(rt.in_recovery);
	/* SACKed segments are never sent again, not even by the RTO's go back */
	zassert_equal(drain(2), 0U);
}

static enum rt_ack_res ack_to(uint32_t acked, uint32_t now)
{
	struct rt_ack peer_ack = ack(acked, 65535, 5000);

	return rt_ack_in(&rt, &peer_ack, now);
}

/* the interrupt's ACK only counts the covered segments (no pool access); rt_reap(), rt_poll() and rt_flush() release */
ZTEST(zsdr_web_ring, test_rt_ack_defers_the_release_to_reap)
{
	unsigned int free_before;

	rt_setup(1000, 65535, false);
	feed(10);
	zassert_equal(drain(0), 10U);
	free_before = rs_free_count(&bpool);
	zassert_equal(ack_to(seq_of(4), 1), RT_ACK_ADVANCED);
	zassert_equal(rt.cnt, 6U);
	zassert_equal(rt.done, 4U);
	zassert_equal(rs_free_count(&bpool), free_before, "no slot back yet");
	zassert_equal(bslots[sent[0].slot].state, RS_SENT);
	rt_reap(&rt);
	zassert_equal(rt.done, 0U);
	zassert_equal(rs_free_count(&bpool), free_before + 4U);
	for (unsigned int k = 0; k < 4U; k++) {
		zassert_equal(bslots[sent[k].slot].state, RS_FREE);
	}
	zassert_equal(bslots[sent[4].slot].state, RS_SENT, "the others stay");
	/* a second ACK, then rt_poll() releases first */
	zassert_equal(ack_to(seq_of(7), 2), RT_ACK_ADVANCED);
	zassert_equal(rt.done, 3U);
	feed(1);
	zassert_equal(drain(3), 1U);
	zassert_equal(rt.done, 0U);
	zassert_equal(rs_free_count(&bpool), free_before + 7U - 1U);
	/* a flush releases the acknowledged and the rest */
	zassert_equal(ack_to(seq_of(9), 4), RT_ACK_ADVANCED);
	rt_flush(&rt);
	zassert_equal(rt.done, 0U);
	zassert_equal(rt.cnt, 0U);
	zassert_equal(rs_free_count(&bpool), free_before + 10U, "the ten sent and the eleventh, minus the one fed");
}

/* the segment ring wraps (head moves on by the acknowledged segments of each round); rt_reap() frees them in order */
ZTEST(zsdr_web_ring, test_rt_reap_across_the_wrap)
{
	rt_setup(1000, 65535, false);
	for (unsigned int round = 0; round < 5U; round++) {
		unsigned int sent_n;

		feed(40);
		sent_n = drain(round);
		zassert_equal(sent_n, 40U);
		zassert_equal(ack_to(seq_of(40U * (round + 1U)), round),
			      RT_ACK_ADVANCED);
		zassert_equal(rt.cnt, 0U);
		zassert_equal(rt.done, 40U);
		zassert_true(rt.head < RT_MAX_INFLIGHT);
		rt_reap(&rt);
		zassert_equal(rs_free_count(&bpool), BIGSLOT);
	}
}

/* acknowledged segments wait behind head until rt_reap(): the ring is full (64 in flight), a partial ACK leaves 10 of
 * them done, and the next segment must not overwrite them nor reuse their slots before the release */
ZTEST(zsdr_web_ring, test_rt_full_ring_partial_ack_keeps_done_segments)
{
	uint16_t first_slot[10];
	uint32_t first_seq[10];

	rt_setup(1000, 65535, false);
	rt.wnd = 1U << 22;
	feed(70);
	zassert_equal(drain(0), 64U);
	zassert_equal(rt.cnt, RT_MAX_INFLIGHT);
	for (unsigned int k = 0; k < 10U; k++) {
		first_slot[k] = sent[k].slot;
		first_seq[k] = sent[k].seq;
	}
	zassert_equal(ack_to(seq_of(10), 1), RT_ACK_ADVANCED);
	rt.wnd = 1U << 22;
	zassert_equal(rt.cnt, 54U);
	zassert_equal(rt.done, 10U);
	zassert_true(rt.cnt + rt.done <= RT_MAX_INFLIGHT);
	for (unsigned int k = 0; k < 10U; k++) {
		zassert_equal(rt.seg[k].seq, first_seq[k], "the done segment is kept until the release");
		zassert_equal(rt.seg[k].slot, first_slot[k]);
		zassert_equal(bslots[first_slot[k]].state, RS_SENT, "no slot back before rt_reap()");
	}
	/* the producer's own slots (taken by feed()) are none of the unreleased ones */
	for (unsigned int k = 0; k < 10U; k++) {
		zassert_true(rs_take(&bpool) != first_slot[k]);
	}
	/* rt_poll() releases first; the 6 segments left of the 70 fed go into the ring behind the 54 */
	zassert_equal(drain(1), 6U);
	zassert_equal(rt.done, 0U);
	zassert_equal(rt.cnt, 60U);
}

/* the slot of a frame handed out by rt_poll() stays allocated until rs_tx_done(), whatever the ACK path does */
ZTEST(zsdr_web_ring, test_rt_poll_holds_the_slot_until_tx_done)
{
	struct rt_tx a, b;

	rt_setup(1000, 65535, false);
	mac_hold = true;
	feed(3);
	rt_poll(&rt, 0, &a);
	rt_poll(&rt, 0, &b);
	zassert_equal(a.kind, RT_TX_NEW);
	zassert_equal(bslots[a.slot].tx_pending, 1);
	/* an ACK covering the first slot between rt_poll() and the MAC's done */
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(1), .win = 65535, .flags = 0x10}, 1);
	rt_reap(&rt);
	zassert_equal(bslots[a.slot].state, RS_ACKED, "not freed under the MAC");
	zassert_false(rs_take(&bpool) == a.slot);
	rs_tx_done(&bpool, a.slot);
	zassert_equal(bslots[a.slot].state, RS_FREE);
	/* a flush (detach) with the second frame still at the MAC */
	rt_flush(&rt);
	zassert_equal(bslots[b.slot].state, RS_ACKED);
	rs_tx_done(&bpool, b.slot);
	zassert_equal(bslots[b.slot].state, RS_FREE);
	/* a retransmission takes its own reference */
	rt_setup(1000, 65535, false);
	mac_hold = true;
	feed(1);
	rt_poll(&rt, 0, &a);
	rt_poll(&rt, RT_RTO_INIT_MS, &b);
	zassert_equal(b.kind, RT_TX_RETX);
	zassert_equal(bslots[a.slot].tx_pending, 2);
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(1), .win = 65535, .flags = 0x10}, 300);
	rt_reap(&rt);
	rs_tx_done(&bpool, a.slot);
	zassert_equal(bslots[a.slot].state, RS_ACKED);
	rs_tx_done(&bpool, a.slot);
	zassert_equal(bslots[a.slot].state, RS_FREE);
}

/* a partial ACK whose head was retransmitted already starts nothing (NewReno), and with SACK nothing beyond recover */
ZTEST(zsdr_web_ring, test_rt_partial_ack_head_already_retx_marks_nothing)
{
	rt_setup(1000, 65535, false);
	feed(10);
	drain(0);
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(1), .win = 65535, .flags = 0x10}, 1);
	for (unsigned int i = 0; i < 3; i++) {
		rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(1), .win = 65535, .flags = 0x10}, 1);
	}
	zassert_equal(drain(1), 1U); /* segment 1 again */
	/* a partial ACK that stops inside the retransmission: head (seg 1) has RETX set and is still the head */
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(1) + 100U, .win = 65535, .flags = 0x10}, 2);
	zassert_true(rt.in_recovery);
	zassert_equal(rt.st.retx_partial, 0U);
	zassert_equal(drain(2), 0U, "nothing is retransmitted for it, no new data either");
	zassert_equal(rt.st.tx_retx, 1U);
}

ZTEST(zsdr_web_ring, test_rt_sack_partial_ack_marks_nothing_beyond_recover)
{
	static const unsigned int b[][2] = {{2, 5}, {7, 8}};
	struct rt_ack k;

	rt_setup(1000, 65535, true);
	feed(10);
	drain(0);
	k = sack_ack(seq_of(1), 2, b);
	k.win = 60000;
	rt_ack_in(&rt, &k, 1);
	zassert_equal(drain(1), 1U); /* seg 1 */
	/* more data goes out meanwhile: segments 10, 11 are above recover (10) */
	feed(2);
	zassert_equal(drain(1), 2U);
	zassert_equal(sent[0].kind, RT_TX_NEW);
	/* the ACK jumps over the SACKed 2..4 to the hole at 5: partial (recover = 10) */
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(5), .win = 60000, .flags = 0x10}, 2);
	zassert_true(rt.in_recovery);
	zassert_equal(rt.st.retx_partial, 0U, "with SACK the scoreboard decides");
	zassert_equal(drain(2), 0U, "seg 5 and 6 have 1 SACKed segment above: not lost; 10, 11 are never marked");
}

ZTEST(zsdr_web_ring, test_rt_wait_is_zero_while_a_lost_segment_waits)
{
	rt_setup(1000, 65535, false);
	feed(6);
	drain(0);
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(1), .win = 65535, .flags = 0x10}, 1);
	for (unsigned int i = 0; i < 3; i++) {
		rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(1), .win = 65535, .flags = 0x10}, 1);
	}
	zassert_true(rt_wait_ms(&rt, 1) == 0U, "a LOST segment is pending");
	zassert_equal(drain(1), 1U);
	zassert_true(rt_wait_ms(&rt, 1) > 0U);
}

/* `count` ACKs that repeat `ack_seq` without new data */
static void repeat_ack(uint32_t ack_seq, unsigned int count)
{
	const struct rt_ack same = {.seq = 5000, .ack = ack_seq, .win = 65535, .flags = 0x10};

	for (unsigned int i = 0; i < count; i++) {
		rt_ack_in(&rt, &same, 1);
	}
}

ZTEST(zsdr_web_ring, test_may_have_lost_is_set_by_a_loss_and_cleared_by_an_empty_search)
{
	struct rt_tx tx;

	rt_setup(1000, 65535, false);
	zassert_false(rt.may_have_lost, "nothing sent yet");
	feed(6);
	drain(0);
	repeat_ack(seq_of(1), 3);
	zassert_false(rt.may_have_lost, "one new ACK and two duplicates are no loss");
	repeat_ack(seq_of(1), 1);
	zassert_true(rt.may_have_lost, "the third duplicate marks the first segment");

	rt_poll(&rt, 1, &tx);
	zassert_equal(tx.kind, RT_TX_RETX);
	zassert_equal(tx.seq, seq_of(1));
	rs_tx_done(&bpool, tx.slot);
	zassert_true(rt.may_have_lost, "another segment may be lost: only a search that finds none tells");
	zassert_true(rt_wait_ms(&rt, 1) > 0U, "the set hint alone does not ask for a poll");

	rt_poll(&rt, 1, &tx);
	zassert_equal(tx.kind, RT_TX_NONE);
	zassert_false(rt.may_have_lost, "the search found none");
}

ZTEST(zsdr_web_ring, test_may_have_lost_outlives_the_ack_of_the_lost_segment)
{
	rt_setup(1000, 65535, false);
	feed(6);
	drain(0);
	repeat_ack(seq_of(1), 4);
	zassert_true(rt.may_have_lost);

	repeat_ack(seq_of(6), 1); /* all arrived after all, before the retransmission */
	zassert_true(rt_wait_ms(&rt, 1) > 0U, "nothing lost is left");
	zassert_equal(drain(1), 0U, "nothing to send again");
	zassert_false(rt.may_have_lost);
}

ZTEST(zsdr_web_ring, test_may_have_lost_is_set_again_by_a_later_loss)
{
	rt_setup(1000, 65535, false);
	feed(6);
	drain(0);
	repeat_ack(seq_of(1), 4);
	zassert_equal(drain(1), 1U);
	zassert_false(rt.may_have_lost);

	repeat_ack(seq_of(6), 1); /* the recovery ends */
	feed(6);
	zassert_equal(drain(1), 6U);
	repeat_ack(seq_of(6), 3);
	zassert_true(rt.may_have_lost);
	zassert_equal(rt_wait_ms(&rt, 1), 0U);
	zassert_equal(drain(1), 1U, "the second loss is sent again too");
	zassert_equal(sent[0].seq, seq_of(6));
}

ZTEST(zsdr_web_ring, test_rt_rto_forgets_sack_and_recovers_to_nxt)
{
	static const unsigned int b[][2] = {{2, 4}};
	struct rt_ack k;

	rt_setup(1000, 65535, true);
	feed(6);
	drain(0);
	k = sack_ack(seq_of(0), 1, b);
	k.win = 60000;
	rt_ack_in(&rt, &k, 1);
	zassert_true(rt.seg[(rt.head + 2) % RT_MAX_INFLIGHT].flags & RTS_SACKED);
	/* enter recovery with recover = 6 segments, then more data goes out */
	for (unsigned int i = 0; i < 3; i++) {
		rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(0), .win = 60000, .flags = 0x10}, 1);
	}
	drain(1);
	feed(2);
	drain(1);
	zassert_equal(rt.recover, seq_of(6));
	zassert_equal(drain(RT_RTO_INIT_MS + 1U), 1U);
	zassert_equal(sent[0].kind, RT_TX_RETX);
	zassert_equal(rt.recover, rt.nxt, "RFC 6582: the highest sent so far");
	zassert_equal(rt.nxt, seq_of(8));
	for (unsigned int i = 1; i < rt.cnt; i++) {
		zassert_equal(rt.seg[(rt.head + i) % RT_MAX_INFLIGHT].flags, 0, "SACKed flags are forgotten, seg %u", i);
	}
}

ZTEST(zsdr_web_ring, test_rt_invalid_sack_blocks_ignored)
{
	rt_setup(1000, 65535, true);
	feed(6);
	drain(0);
	struct rt_ack k = ack(seq_of(1), 65535, 5000);

	k.nsack = 3;
	k.sack[0][0] = seq_of(0); /* below the ACK: a D-SACK */
	k.sack[0][1] = seq_of(1);
	k.sack[1][0] = seq_of(3); /* empty */
	k.sack[1][1] = seq_of(3);
	k.sack[2][0] = seq_of(4); /* beyond what was sent */
	k.sack[2][1] = seq_of(9);
	rt_ack_in(&rt, &k, 1);
	zassert_equal(rt.st.bad_sack, 3U);
	for (unsigned int i = 0; i < rt.cnt; i++) {
		zassert_equal(rt.seg[(rt.head + i) % RT_MAX_INFLIGHT].flags, 0);
	}
}

ZTEST(zsdr_web_ring, test_rt_newreno_partial_ack)
{
	rt_setup(1000, 65535, false);
	feed(10);
	drain(0);
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(1), .win = 65535, .flags = 0x10}, 1);
	for (unsigned int i = 0; i < 3; i++) {
		rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(1), .win = 65535, .flags = 0x10}, 1);
	}
	zassert_equal(drain(1), 1U);
	zassert_equal(sent[0].seq, seq_of(1));
	/* the hole at 1 is filled, the next one (4) is still open: ACK to 4 is partial (recover is 10) */
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(4), .win = 65535, .flags = 0x10}, 2);
	zassert_true(rt.in_recovery);
	zassert_equal(drain(2), 1U);
	zassert_equal(sent[0].seq, seq_of(4));
	zassert_equal(sent[0].kind, RT_TX_RETX);
	zassert_equal(rt.st.retx_partial, 1U);
	/* everything acknowledged: out of recovery */
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(10), .win = 65535, .flags = 0x10}, 3);
	zassert_false(rt.in_recovery);
	zassert_equal(drain(3), 0U);
}

ZTEST(zsdr_web_ring, test_rt_rto_backoff_and_karn)
{
	rt_setup(1000, 65535, false);
	feed(2);
	zassert_equal(drain(0), 2U);
	zassert_equal(rt_wait_ms(&rt, 0), 200U);
	zassert_equal(drain(199), 0U);
	zassert_equal(drain(200), 1U);
	zassert_equal(sent[0].kind, RT_TX_RETX);
	zassert_equal(sent[0].seq, 1000U, "the oldest");
	zassert_equal(rt.rto, 400U);
	zassert_equal(drain(599), 0U);
	zassert_equal(drain(600), 1U);
	zassert_equal(rt.rto, 800U);
	zassert_equal(drain(1400), 1U);
	zassert_equal(rt.rto, 1600U);
	zassert_equal(drain(3000), 1U);
	zassert_equal(rt.rto, 2000U, "clamped");
	zassert_equal(rt.st.rtos, 4U);
	/* the ACK of retransmitted data takes no RTT sample (Karn) */
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(2), .win = 65535, .flags = 0x10}, 3010);
	zassert_false(rt.have_rtt);
	zassert_equal(rt.rto_count, 0U);
	zassert_false(rt.in_recovery, "the ACK of everything ended the RTO's recovery");
	zassert_equal(rt.cnt, 0U);
	/* a fresh segment acknowledged after 50 ms: srtt 50, rttvar 25, rto 150 */
	feed(1);
	zassert_equal(drain(4000), 1U);
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(3), .win = 65535, .flags = 0x10}, 4050);
	zassert_true(rt.have_rtt);
	zassert_equal(rt.srtt, 50U);
	zassert_equal(rt.rto, 150U);
	/* a second sample: 50 ms again; var 3/4 * 25 = 18, srtt 50, rto 50 + 72 = 122 */
	feed(1);
	drain(5000);
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(4), .win = 65535, .flags = 0x10}, 5050);
	zassert_equal(rt.rto, 122U);
	/* a very fast LAN: the clamp is 100 ms */
	for (unsigned int i = 0; i < 20; i++) {
		feed(1);
		drain(6000 + 10U * i);
		rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(5 + i), .win = 65535, .flags = 0x10}, 6000 + 10U * i);
	}
	zassert_equal(rt.rto, RT_RTO_MIN_MS);
}

/* RTOs at 200, 600, 1400, 3000, 5000, 7000, 9000 (7 of them); at 11000 the 10 s stall rule fires first */
ZTEST(zsdr_web_ring, test_rt_abort_by_stall_rule)
{
	uint32_t t = 0;
	unsigned int rtos = 0;

	rt_setup(1000, 65535, false);
	feed(1);
	drain(0);
	for (;;) {
		const unsigned int n = drain(t);

		if (n == 1U && sent[0].kind == RT_TX_ABORT) {
			break;
		}
		if (n == 1U) {
			rtos++;
		}
		zassert_true(rtos < 20U);
		t += rt_wait_ms(&rt, t);
	}
	zassert_equal(rtos, 7U);
	zassert_equal(t, 11000U);
	zassert_equal(rt.rto_count, 7U, "the count rule did not fire");
	zassert_true(rt.aborted);
	zassert_false(rt.abort_zero_window, "the RTO rule, not the shut window");
	zassert_equal(rt.st.aborts, 1U);
	/* nothing more after the abort */
	zassert_equal(drain(t + 100000U), 0U);
	zassert_equal(rt_wait_ms(&rt, t), UINT32_MAX);
}

/* the stall clock is kept young (as by a data ACK that is no progress for the count): 8 RTOs, the 9th expiry aborts */
ZTEST(zsdr_web_ring, test_rt_abort_by_rto_count_rule)
{
	uint32_t t = 0;
	unsigned int rtos = 0;

	rt_setup(1000, 65535, false);
	feed(1);
	drain(0);
	for (;;) {
		unsigned int n;

		rt.stall_start = t;
		n = drain(t);
		if (n == 1U && sent[0].kind == RT_TX_ABORT) {
			break;
		}
		if (n == 1U) {
			rtos++;
		}
		zassert_true(rtos < 20U);
		t += rt_wait_ms(&rt, t);
	}
	zassert_equal(rtos, RT_MAX_RTOS);
	zassert_equal(rt.rto_count, RT_MAX_RTOS);
	zassert_equal(rt.st.rtos, RT_MAX_RTOS);
	zassert_true(rt.aborted);
}

ZTEST(zsdr_web_ring, test_rt_abort_10s_without_progress)
{
	rt_setup(1000, 65535, false);
	feed(1);
	drain(0);
	/* RTOs spaced by a late poller: the stall rule fires at once */
	zassert_equal(drain(RT_STALL_MS), 1U);
	zassert_equal(sent[0].kind, RT_TX_ABORT);
}

/* the link has no room (USB bus suspended): rt_poll() is not called, rt_give_up() alone ends a dead stream */
ZTEST(zsdr_web_ring, test_rt_give_up_without_room_after_the_stall_time)
{
	rt_setup(1000, 65535, false);
	feed(1);
	drain(0);
	zassert_equal(rt.cnt, 1U, "a segment in flight");
	zassert_false(rt_give_up(&rt, 1U), "RTO not due yet");
	zassert_false(rt_give_up(&rt, rt.rto_at - 1U), "RTO not due yet");
	zassert_false(rt_give_up(&rt, RT_STALL_MS - 1U), "the limits are not reached: no frame is planned either");
	zassert_false(rt.aborted);
	zassert_true(rt_give_up(&rt, RT_STALL_MS));
	zassert_true(rt.aborted);
	zassert_false(rt.abort_zero_window);
	zassert_equal(rt.st.aborts, 1U);
	zassert_equal(rt.st.rtos, 0U, "nothing was retransmitted");
	zassert_false(rt_give_up(&rt, RT_STALL_MS + 1U), "once");
}

/* the count limit, with the stall clock kept young: the 9th expiry ends the stream without a retransmission */
ZTEST(zsdr_web_ring, test_rt_give_up_on_the_rto_count_limit)
{
	rt_setup(1000, 65535, false);
	feed(1);
	drain(0);
	rt.stall_start = rt.rto_at;
	rt.rto_count = RT_MAX_RTOS - 1U;
	zassert_false(rt_give_up(&rt, rt.rto_at), "one RTO left");
	rt.rto_count = RT_MAX_RTOS;
	zassert_true(rt_give_up(&rt, rt.rto_at));
	zassert_true(rt.aborted);
	zassert_equal(rt.st.rtos, 0U, "nothing was retransmitted");
}

/* the decision of the sender loop: only a round without progress (no room, or frames left that the link took none of)
 * evaluates the limits */
ZTEST(zsdr_web_ring, test_rt_no_progress_without_room)
{
	zassert_true(rt_no_progress(0U, 0U, false), "no room");
	zassert_true(rt_no_progress(0U, 3U, false), "no room, frames left");
}

ZTEST(zsdr_web_ring, test_rt_progress_room_zero_something_sent)
{
	zassert_false(rt_no_progress(0U, 0U, true), "the round filled the link: progress");
	zassert_false(rt_no_progress(0U, 3U, true));
}

ZTEST(zsdr_web_ring, test_rt_no_progress_frames_left_nothing_sent)
{
	zassert_true(rt_no_progress(1U, 3U, false), "frames left, none taken");
}

ZTEST(zsdr_web_ring, test_rt_progress_frames_left_something_sent)
{
	zassert_false(rt_no_progress(1U, 3U, true), "the link took some");
}

ZTEST(zsdr_web_ring, test_rt_progress_room_nothing_left)
{
	zassert_false(rt_no_progress(1U, 0U, false), "room and nothing left");
	zassert_false(rt_no_progress(8U, 0U, true));
}

ZTEST(zsdr_web_ring, test_rt_no_give_up_when_the_room_returns_before)
{
	rt_setup(1000, 65535, false);
	feed(1);
	drain(0);
	zassert_false(rt_give_up(&rt, RT_STALL_MS - 100U));
	/* the room is back: the normal poll runs the RTO rule and retransmits */
	zassert_equal(drain(RT_STALL_MS - 100U), 1U);
	zassert_equal(sent[0].kind, RT_TX_RETX);
	zassert_false(rt.aborted);
	zassert_false(rt_give_up(&rt, RT_STALL_MS - 99U));
}

ZTEST(zsdr_web_ring, test_rt_give_up_without_room_on_a_shut_window)
{
	rt_setup(1000, 0, false);
	feed(1);
	zassert_equal(drain(0), 0U, "window shut: persist timer armed");
	zassert_true(rt.persist_armed);
	zassert_false(rt_give_up(&rt, RT_ZERO_WINDOW_MS - 1U));
	zassert_true(rt_give_up(&rt, RT_ZERO_WINDOW_MS));
	zassert_true(rt.abort_zero_window);
}

/* a window update that reopened the window before the 10 s: the stream is not ended for the link having no room */
static void give_up_after_window_update(uint16_t win, bool expect_gone)
{
	rt_setup(1000, 0, false);
	feed(1);
	zassert_equal(drain(0), 0U, "window shut: persist timer armed");
	zassert_true(rt.persist_armed);
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = rt.una, .win = win, .flags = 0x10}, RT_ZERO_WINDOW_MS - 1U);
	zassert_true(rt.persist_armed, "only rt_poll() clears it");
	zassert_equal(rt_give_up(&rt, RT_ZERO_WINDOW_MS), expect_gone);
}

ZTEST(zsdr_web_ring, test_rt_give_up_not_after_the_window_reopened)
{
	give_up_after_window_update(65535, false);
}

ZTEST(zsdr_web_ring, test_rt_give_up_when_the_window_is_smaller_than_the_item)
{
	give_up_after_window_update(1, true);
}

ZTEST(zsdr_web_ring, test_rt_give_up_not_with_nothing_to_send)
{
	rt_setup(1000, 0, false);
	/* the data is gone, the flag was not cleared yet: nothing to send is not a shut window */
	rt.persist_armed = true;
	rt.persist_since = 0U;
	zassert_false(rt_give_up(&rt, RT_ZERO_WINDOW_MS));
}

ZTEST(zsdr_web_ring, test_rt_old_and_high_acks_ignored)
{
	rt_setup(1000, 65535, false);
	feed(5);
	drain(0);
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(3), .win = 40000, .flags = 0x10}, 1);
	zassert_equal(rt.una, seq_of(3));
	zassert_equal(rt.wnd, 40000U);
	/* old: below una, with a different window */
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5001, .ack = seq_of(1), .win = 100, .flags = 0x10}, 2),
		      RT_ACK_IGNORED);
	zassert_equal(rt.wnd, 40000U);
	zassert_equal(rt.st.old_acks, 1U);
	/* from the future: above nxt */
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5001, .ack = seq_of(5) + 1U, .win = 100, .flags = 0x10}, 2),
		      RT_ACK_IGNORED);
	zassert_equal(rt.wnd, 40000U);
	zassert_equal(rt.st.high_acks, 1U);
	/* far away (the other half of the sequence space) */
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5001, .ack = seq_of(3) + 0x80000000U, .win = 1, .flags = 0x10}, 2),
		      RT_ACK_IGNORED);
	/* SYN and RST are not ACKs for us */
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5001, .ack = seq_of(4), .win = 1, .flags = 0x12}, 2),
		      RT_ACK_IGNORED);
	zassert_equal(rt.una, seq_of(3));
	zassert_equal(rt.dupacks, 0U);
}

ZTEST(zsdr_web_ring, test_rt_wrap_near_2_32)
{
	const uint32_t start = 0xffffffffU - 3U * SEGLEN - 100U;
	uint32_t at;

	rt_setup(start, 65535, true);
	feed(8);
	zassert_equal(drain(0), 8U);
	zassert_equal(sent[3].seq, start + 3U * SEGLEN);
	zassert_true(sent[4].seq < start, "the sequence numbers wrapped");
	/* a SACK block across the wrap, then dupacks make the first segment lost */
	at = start + SEGLEN;
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = at, .win = 65535, .flags = 0x10}, 1);
	struct rt_ack k = ack(at, 65535, 5000);

	k.nsack = 1;
	k.sack[0][0] = start + 2U * SEGLEN;
	k.sack[0][1] = start + 6U * SEGLEN;
	rt_ack_in(&rt, &k, 2);
	zassert_equal(drain(2), 1U);
	zassert_equal(sent[0].kind, RT_TX_RETX);
	zassert_equal(sent[0].seq, at);
	/* ACK across the wrap */
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = start + 5U * SEGLEN, .win = 65535, .flags = 0x10}, 3);
	zassert_equal(rt.una, start + 5U * SEGLEN);
	zassert_equal(rt.cnt, 3);
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = start + 8U * SEGLEN, .win = 65535, .flags = 0x10}, 4);
	zassert_equal(rt.cnt, 0);
	zassert_equal(rt.una, rt.nxt);
	/* the window limit across the wrap */
	feed(60);
	zassert_equal(drain(5), 47U);
	/* WL1 and the receive sequence compare serially too */
	rt_setup(100, 1000, false);
	rt.wl1 = 0xfffffff0U;
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 0x10, .ack = 100, .win = 2000, .flags = 0x10}, 1), RT_ACK_WINDOW);
	zassert_equal(rt.wnd, 2000U);
}

ZTEST(zsdr_web_ring, test_rt_reordered_acks_isr_vs_stack)
{
	rt_setup(1000, 65535, false);
	feed(10);
	drain(0);
	/* the same three ACKs of the peer, delivered newest first (ISR path overtakes the stack's) */
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(6), .win = 30000, .flags = 0x10}, 1),
		      RT_ACK_ADVANCED);
	/* older ack: ignored, no resurrection of the window, no dupack */
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(4), .win = 50000, .flags = 0x10}, 1),
		      RT_ACK_IGNORED);
	zassert_equal(rt.una, seq_of(6));
	zassert_equal(rt.wnd, 30000U);
	/* same ACK number, an older segment (lower seq) with another window: no window update, no dupack */
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 4999, .ack = seq_of(6), .win = 10000, .flags = 0x10}, 2),
		      RT_ACK_NONE);
	zassert_equal(rt.wnd, 30000U);
	zassert_equal(rt.dupacks, 0U);
	/* same seq, a larger ACK: newer */
	rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(8), .win = 20000, .flags = 0x10}, 3);
	zassert_equal(rt.wnd, 20000U);
	/* same seq and ACK, delayed duplicate of the first: nothing */
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(6), .win = 30000, .flags = 0x10}, 3),
		      RT_ACK_IGNORED);
	zassert_equal(rt.una, seq_of(8));
	zassert_equal(rt.wnd, 20000U);
}

/* cs_sum()'s word path (2 aligned) and byte path (odd address) give the same sum at every alignment and length */
ZTEST(zsdr_web_ring, test_cs_sum_alignment_independent)
{
	static uint8_t buf[2048 + 8];

	for (unsigned int i = 0; i < sizeof(buf); i++) {
		buf[i] = (uint8_t)(rnd() >> 7);
	}
	buf[10] = buf[11] = 0xff;
	for (unsigned int off = 0; off < 4U; off++) {
		for (size_t n = 0; n < 130U; n++) {
			uint64_t ref = 0;

			for (size_t k = 0; k + 1U < n; k += 2U) {
				ref += ((uint32_t)buf[off + k] << 8) | buf[off + k + 1U];
			}
			if ((n & 1U) != 0U) {
				ref += (uint32_t)buf[off + n - 1U] << 8;
			}
			zassert_equal(cs_fold(cs_sum(buf + off, n)), cs_fold(ref), "off %u n %zu", off, n);
		}
		zassert_equal(cs_fold(cs_sum(buf + off, 2048)), cs_fold(cs_sum(buf + off + 1, 0) + cs_sum(buf + off, 2048)));
	}
	memset(buf, 0xff, sizeof(buf));
	zassert_equal(cs_fold(cs_sum(buf, 2048)), 0xffffU);
}

ZTEST(zsdr_web_ring, test_rt_isr_stack_interleaved_window_and_dupacks)
{
	/* the peer's segments in the order it sent them: three pure ACKs (the ISR claims) with a data segment
	 * between them (the stack's, seq 5000 len 100, then the pure ACKs carry seq 5100) */
	rt_setup(1000, 65535, false);
	feed(6);
	drain(0);
	/* ISR: the first duplicate */
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5000, .ack = 1000, .win = 65535, .flags = 0x10}, 1),
		      RT_ACK_DUP);
	/* the stack's data segment with a new window is handled after the ACK that followed it (ISR first) */
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5100, .ack = 1000, .win = 40000, .flags = 0x10}, 2),
		      RT_ACK_WINDOW, "newer segment, window update, not a dupack");
	zassert_equal(rt.dupacks, 1U);
	zassert_equal(rt.wnd, 40000U);
	/* now the data segment itself (older seq, other window) arrives from the stack: no window, no dupack */
	{
		struct rt_ack d = {.seq = 5000, .ack = 1000, .win = 20000, .len = 100, .flags = 0x10};

		zassert_equal(rt_ack_in(&rt, &d, 3), RT_ACK_NONE);
	}
	zassert_equal(rt.wnd, 40000U);
	zassert_equal(rt.dupacks, 1U, "len > 0 is never a dupack");
	/* a pure ACK with the unchanged window is a dupack again, whichever path delivers it */
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5100, .ack = 1000, .win = 40000, .flags = 0x10}, 4),
		      RT_ACK_DUP);
	zassert_equal(rt.dupacks, 2U);
	/* a late ISR copy of an ACK that the stack's later one already advanced past */
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5100, .ack = seq_of(2), .win = 40000, .flags = 0x10}, 5),
		      RT_ACK_ADVANCED);
	zassert_equal(rt_ack_in(&rt, &(struct rt_ack){.seq = 5100, .ack = 1000, .win = 40000, .flags = 0x10}, 5),
		      RT_ACK_IGNORED);
	zassert_equal(rt.una, seq_of(2));
	zassert_equal(rt.dupacks, 0U);
}

ZTEST(zsdr_web_ring, test_rt_data_ack_with_payload_counts_no_dupack)
{
	rt_setup(1000, 65535, false);
	feed(4);
	drain(0);
	for (unsigned int i = 0; i < 4; i++) {
		struct rt_ack k = ack(1000, 65535, 5000 + 100U * i);

		k.len = 100; /* a segment with data: the stack's fallback path */
		rt_ack_in(&rt, &k, 1);
	}
	zassert_equal(rt.dupacks, 0U);
	zassert_equal(drain(1), 0U);
}

ZTEST(zsdr_web_ring, test_rt_control_slot_goes_first_and_flush)
{
	struct rt_tx tx;

	rt_setup(1000, 65535, false);
	feed(3);
	rs_ctl_ready(&bpool, (uint16_t)rs_ctl_take(&bpool), 37, 0);
	rt_poll(&rt, 0, &tx);
	zassert_equal(tx.kind, RT_TX_NEW);
	zassert_equal(tx.len, 37U, "control FIFO first");
	zassert_equal(tx.seq, 1000U);
	rs_tx_done(&bpool, tx.slot);
	drain(0);
	zassert_equal(rt.nxt, 1000U + 37U + 3U * SEGLEN);
	rt_flush(&rt);
	zassert_equal(rt.cnt, 0);
	zassert_equal(rt.una, rt.nxt);
	for (unsigned int i = 0; i < 3U; i++) {
		zassert_equal(bslots[i].state, RS_FREE);
	}
}

ZTEST(zsdr_web_ring, test_rt_loss_flag_reaches_tx_and_stamp)
{
	struct rt_tx tx;
	uint8_t pay[SEGLEN];
	uint64_t sum;

	rt_setup(1000, 65535, false);
	feed(1);
	rt_poll(&rt, 0, &tx);
	zassert_false(tx.loss);
	/* a gap in the producer's counter */
	bprod += 5;
	feed(1);
	rt_poll(&rt, 0, &tx);
	zassert_equal(tx.kind, RT_TX_NEW);
	zassert_true(tx.loss);
	memset(pay, 0x11, sizeof(pay));
	pay[SEGLEN - 4] = pay[SEGLEN - 3] = pay[SEGLEN - 2] = pay[SEGLEN - 1] = 0;
	sum = cs_sum(pay, sizeof(pay));
	zassert_true(tf_mark_loss(pay, sizeof(pay), &sum));
	zassert_equal(cs_fold(sum) % 0xffffU, cs_fold(cs_sum(pay, sizeof(pay))) % 0xffffU);
	/* a retransmission does not carry the flag again */
	zassert_equal(drain(RT_RTO_INIT_MS), 1U);
	zassert_false(sent[0].loss);
}

/* ---- the ACK frame matcher ---- */

/* the stack's receive sequence number that the caller of ap_parse() reads */
#define RCV_NXT 0x1000U

static struct ap_conn conn4(void)
{
	struct ap_conn c = {.v6 = false, .local_port = 80, .remote_port = 51234};

	memcpy(c.local_ip, IP4_US, 4);
	memcpy(c.remote_ip, IP4_PEER, 4);
	ap_conn_seal(&c);
	return c;
}

static struct ap_conn conn6(void)
{
	struct ap_conn c = {.v6 = true, .local_port = 80, .remote_port = 51234};

	memcpy(c.local_ip, IP6_US, 16);
	memcpy(c.remote_ip, IP6_PEER, 16);
	ap_conn_seal(&c);
	return c;
}

struct fopt {
	const uint8_t *opts;
	unsigned int nopts;
	unsigned int paylen;
	uint8_t flags;
	uint32_t seq;
	uint16_t sport, dport;
	unsigned int ihl_extra; /* IPv4 option bytes */
	unsigned int pad;       /* Ethernet padding after the IP packet */
	int csum_error;
};

/* the frame of the peer to us: returns its length */
static unsigned int mkframe(uint8_t *f, const struct ap_conn *c, const struct fopt *o)
{
	const unsigned int tcphl = TF_TCP_LEN + o->nopts;
	const unsigned int tcplen = tcphl + o->paylen;
	uint8_t *ip = f + TF_ETH_LEN, *tcp;
	unsigned int n;

	memset(f, 0, 200 + o->paylen);
	memcpy(f, OUR_MAC, 6);
	memcpy(f + 6, PEER_MAC, 6);
	if (c->v6) {
		f[12] = 0x86;
		f[13] = 0xdd;
		ip[0] = 0x60;
		ip[4] = (uint8_t)(tcplen >> 8);
		ip[5] = (uint8_t)tcplen;
		ip[6] = 6;
		ip[7] = 64;
		memcpy(ip + 8, c->remote_ip, 16);
		memcpy(ip + 24, c->local_ip, 16);
		tcp = ip + TF_IP6_LEN;
	} else {
		const unsigned int total = TF_IP4_LEN + o->ihl_extra + tcplen;

		f[12] = 0x08;
		ip[0] = (uint8_t)(0x45 + o->ihl_extra / 4U);
		ip[2] = (uint8_t)(total >> 8);
		ip[3] = (uint8_t)total;
		ip[6] = 0x40;
		ip[8] = 64;
		ip[9] = 6;
		memcpy(ip + 12, c->remote_ip, 4);
		memcpy(ip + 16, c->local_ip, 4);
		tcp = ip + TF_IP4_LEN + o->ihl_extra;
	}
	tcp[0] = (uint8_t)((o->sport ? o->sport : c->remote_port) >> 8);
	tcp[1] = (uint8_t)(o->sport ? o->sport : c->remote_port);
	tcp[2] = (uint8_t)((o->dport ? o->dport : c->local_port) >> 8);
	tcp[3] = (uint8_t)(o->dport ? o->dport : c->local_port);
	tcp[4] = (uint8_t)((o->seq ? o->seq : RCV_NXT) >> 24);
	tcp[5] = (uint8_t)((o->seq ? o->seq : RCV_NXT) >> 16);
	tcp[6] = (uint8_t)((o->seq ? o->seq : RCV_NXT) >> 8);
	tcp[7] = (uint8_t)(o->seq ? o->seq : RCV_NXT);
	tcp[8] = 0x00;
	tcp[9] = 0x01;
	tcp[10] = 0xa0;
	tcp[11] = 0x10;
	tcp[12] = (uint8_t)(tcphl / 4U << 4);
	tcp[13] = o->flags ? o->flags : TF_ACK;
	tcp[14] = 0xfe;
	tcp[15] = 0xff;
	if (o->nopts > 0) { /* opts is NULL without options: memcpy(NULL, 0) is undefined */
		memcpy(tcp + TF_TCP_LEN, o->opts, o->nopts);
	}
	memset(tcp + tcphl, 0xa5, o->paylen);
	n = (unsigned int)(tcp - f) + tcplen;
	{
		const uint16_t cs = tf_tcp_checksum(c->remote_ip, c->local_ip, c->v6, tcp, tcplen);

		const uint16_t bad = (uint16_t)(cs + o->csum_error);

		tcp[16] = (uint8_t)(bad >> 8);
		tcp[17] = (uint8_t)bad;
	}
	return n + o->pad;
}

static uint8_t fb[300];

static void check_plain(const struct ap_conn *c)
{
	struct rt_ack a;
	struct fopt o = {0};
	const unsigned int n = mkframe(fb, c, &o);

	zassert_equal(ap_parse(fb, (uint16_t)n, c, RCV_NXT, &a), AP_ACK);
	zassert_equal(a.seq, 0x1000U);
	zassert_equal(a.ack, 0x0001a010U);
	zassert_equal(a.win, 0xfeffU);
	zassert_equal(a.len, 0);
	zassert_equal(a.flags, TF_ACK);
	zassert_equal(a.nsack, 0);
}

ZTEST(zsdr_web_ring, test_ap_plain_ack_v4_v6)
{
	struct ap_conn c4 = conn4(), c6 = conn6();

	check_plain(&c4);
	check_plain(&c6);
}

/* the pseudo header's sum is computed once per connection (ap_conn_seal()); an unsealed conn claims nothing */
ZTEST(zsdr_web_ring, test_ap_sealed_conn_same_verdicts)
{
	static const uint8_t sack_opts[12] = {1, 1, 5, 10, 0, 0, 0x10, 0, 0, 0, 0x20, 0};
	struct ap_conn conns[2] = {conn4(), conn6()};

	for (unsigned int k = 0; k < 2U; k++) {
		const struct ap_conn *sealed = &conns[k];
		struct ap_conn unsealed = conns[k], other = conns[k];
		struct rt_ack a, b;
		struct fopt o = {0};
		unsigned int n;

		zassert_true(sealed->pseudo_set);
		unsealed.pseudo_set = false;
		other.remote_ip[3] ^= 1U;
		ap_conn_seal(&other);
		zassert_not_equal(other.pseudo, sealed->pseudo);
		for (int csum_error = 0; csum_error < 3; csum_error++) {
			o.csum_error = csum_error;
			n = mkframe(fb, sealed, &o);
			zassert_equal(ap_parse(fb, (uint16_t)n, sealed, RCV_NXT, &a), csum_error == 0 ? AP_ACK : AP_BADSUM);
			zassert_equal(ap_parse(fb, (uint16_t)n, &unsealed, RCV_NXT, &a), AP_PASS, "not sealed: not claimed");
		}
		/* a padded frame: the Ethernet padding is not in the sum, the verdict and the fields stay */
		o = (struct fopt){0};
		n = mkframe(fb, sealed, &o);
		zassert_equal(ap_parse(fb, (uint16_t)n, sealed, RCV_NXT, &a), AP_ACK);
		o = (struct fopt){.pad = 6};
		n = mkframe(fb, sealed, &o);
		zassert_equal(ap_parse(fb, (uint16_t)n, sealed, RCV_NXT, &b), AP_ACK);
		zassert_equal(a.seq, b.seq);
		zassert_equal(a.ack, b.ack);
		zassert_equal(a.win, b.win);
		zassert_equal(a.nsack, b.nsack);
		/* a SACK block: the option bytes are in the sum, a wrong sum is caught */
		o = (struct fopt){.opts = sack_opts, .nopts = sizeof(sack_opts)};
		n = mkframe(fb, sealed, &o);
		zassert_equal(ap_parse(fb, (uint16_t)n, sealed, RCV_NXT, &a), AP_ACK);
		zassert_equal(a.nsack, 1);
		zassert_equal(a.sack[0][0], 0x1000U);
		zassert_equal(a.sack[0][1], 0x2000U);
		o.csum_error = 1;
		n = mkframe(fb, sealed, &o);
		zassert_equal(ap_parse(fb, (uint16_t)n, sealed, RCV_NXT, &a), AP_BADSUM);
		/* the frame of another connection (other peer address) is not claimed by this one */
		o = (struct fopt){0};
		n = mkframe(fb, &other, &o);
		zassert_equal(ap_parse(fb, (uint16_t)n, sealed, RCV_NXT, &a), AP_PASS);
		zassert_equal(ap_parse(fb, (uint16_t)n, &other, RCV_NXT, &a), AP_ACK);
	}
}

ZTEST(zsdr_web_ring, test_ap_padded_frame_and_truncation)
{
	struct ap_conn c = conn4();
	struct rt_ack a;
	struct fopt o = {.pad = 6}; /* 54 bytes padded to 60 */
	const unsigned int n = mkframe(fb, &c, &o);

	zassert_equal(n, 60U);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_ACK);
	/* cut short: the IP length claims more than there is */
	zassert_equal(ap_parse(fb, 50, &c, RCV_NXT, &a), AP_PASS);
	zassert_equal(ap_parse(fb, 20, &c, RCV_NXT, &a), AP_PASS);
	zassert_equal(ap_parse(fb, 0, &c, RCV_NXT, &a), AP_PASS);
}

ZTEST(zsdr_web_ring, test_ap_sack_blocks)
{
	struct ap_conn c = conn4();
	struct rt_ack a;
	/* NOP NOP SACK(2 blocks) */
	uint8_t opts[12] = {1, 1, 5, 18};
	uint8_t opts4[36] = {1, 1, 5, 34};
	struct fopt o = {.opts = opts};
	unsigned int n;

	/* two blocks: 2 + 2 + 16 = 20 bytes */
	uint8_t two[20] = {1, 1, 5, 18, 0, 0, 0x10, 0, 0, 0, 0x20, 0, 0, 0, 0x30, 0, 0, 0, 0x40, 0};

	o.opts = two;
	o.nopts = sizeof(two);
	n = mkframe(fb, &c, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_ACK);
	zassert_equal(a.nsack, 2);
	zassert_equal(a.sack[0][0], 0x1000U);
	zassert_equal(a.sack[0][1], 0x2000U);
	zassert_equal(a.sack[1][0], 0x3000U);
	zassert_equal(a.sack[1][1], 0x4000U);
	/* four blocks: 2 + 2 + 32 = 36 */
	for (unsigned int i = 4; i < sizeof(opts4); i++) {
		opts4[i] = (uint8_t)(i % 3U == 0U ? 1 : 0);
	}
	o.opts = opts4;
	o.nopts = sizeof(opts4);
	n = mkframe(fb, &c, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_ACK);
	zassert_equal(a.nsack, 4);
	/* five blocks do not exist; a block length that is no multiple of 8 */
	uint8_t bad[20] = {1, 1, 5, 17};

	o.opts = bad;
	o.nopts = 20;
	n = mkframe(fb, &c, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_FLAGS);
	/* an option that runs over the end */
	uint8_t over[4] = {1, 1, 5, 18};

	o.opts = over;
	o.nopts = 4;
	n = mkframe(fb, &c, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_FLAGS);
	/* EOL ends the options */
	uint8_t eol[4] = {1, 0, 0xff, 0xff};

	o.opts = eol;
	n = mkframe(fb, &c, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_ACK);
	zassert_equal(a.nsack, 0);
}

ZTEST(zsdr_web_ring, test_ap_timestamps_and_unknown_options_go_to_the_stack)
{
	struct ap_conn c = conn4();
	struct rt_ack a;
	uint8_t ts[12] = {1, 1, 8, 10, 0, 0, 0, 1, 0, 0, 0, 2};
	uint8_t mss[4] = {2, 4, 5, 0xb4};
	struct fopt o = {.opts = ts, .nopts = sizeof(ts)};
	unsigned int n = mkframe(fb, &c, &o);

	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_FLAGS);
	o.opts = mss;
	o.nopts = sizeof(mss);
	n = mkframe(fb, &c, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_FLAGS);
}

ZTEST(zsdr_web_ring, test_ap_not_a_pure_in_sequence_ack)
{
	struct ap_conn c = conn4(), c6 = conn6();
	struct rt_ack a;
	struct fopt o = {.paylen = 10};
	unsigned int n = mkframe(fb, &c, &o);

	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_FLAGS, "payload");
	o = (struct fopt){.flags = TF_ACK | TF_FIN};
	n = mkframe(fb, &c, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_FLAGS, "FIN");
	o.flags = TF_ACK | TF_PSH;
	n = mkframe(fb, &c, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_FLAGS, "PSH");
	o.flags = TF_ACK | TF_RST;
	n = mkframe(fb, &c, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_FLAGS, "RST");
	o.flags = TF_SYN | TF_ACK;
	n = mkframe(fb, &c, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_FLAGS, "SYN");
	o.flags = 0x50; /* ACK + ECE */
	n = mkframe(fb, &c, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_FLAGS, "ECE");
	o = (struct fopt){.flags = TF_ACK, .seq = 0x1001};
	n = mkframe(fb, &c, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_SEQ, "seq above rcv_nxt");
	o.seq = 0xfff;
	n = mkframe(fb, &c, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_SEQ, "seq below rcv_nxt");
	/* the same for IPv6 */
	o = (struct fopt){.paylen = 4};
	n = mkframe(fb, &c6, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c6, RCV_NXT, &a), AP_FLAGS, "v6 payload");
}

ZTEST(zsdr_web_ring, test_ap_wrong_tuple_family_and_ip_options)
{
	struct ap_conn c = conn4(), c6 = conn6();
	struct rt_ack a;
	struct fopt o = {.sport = 51235};
	unsigned int n = mkframe(fb, &c, &o);

	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_PASS, "source port");
	o = (struct fopt){.dport = 8080};
	n = mkframe(fb, &c, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_PASS, "destination port");
	o = (struct fopt){0};
	n = mkframe(fb, &c, &o);
	c.remote_ip[3]++;
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_PASS, "other peer address");
	c = conn4();
	zassert_equal(ap_parse(fb, (uint16_t)n, &c6, RCV_NXT, &a), AP_PASS, "IPv4 frame, IPv6 connection");
	n = mkframe(fb, &c6, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_PASS, "IPv6 frame, IPv4 connection");
	c6.remote_ip[15] ^= 1;
	zassert_equal(ap_parse(fb, (uint16_t)n, &c6, RCV_NXT, &a), AP_PASS, "other IPv6 peer");
	/* IPv4 options: header length 6 goes to the stack */
	c = conn4();
	o = (struct fopt){.ihl_extra = 4};
	n = mkframe(fb, &c, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_PASS, "IHL 6");
	/* a fragment */
	o = (struct fopt){0};
	n = mkframe(fb, &c, &o);
	fb[TF_ETH_LEN + 6] = 0x20; /* MF */
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_PASS, "fragment");
	/* IPv6 with an extension header (next header not TCP) */
	n = mkframe(fb, &c6, &o);
	c6 = conn6();
	fb[TF_ETH_LEN + 6] = 0;
	zassert_equal(ap_parse(fb, (uint16_t)n, &c6, RCV_NXT, &a), AP_PASS, "hop by hop");
	/* not IP at all (ARP) */
	n = mkframe(fb, &c, &o);
	fb[12] = 0x08;
	fb[13] = 0x06;
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_PASS, "ARP");
}

ZTEST(zsdr_web_ring, test_ap_bad_checksum)
{
	struct ap_conn c = conn4(), c6 = conn6();
	struct rt_ack a;
	struct fopt o = {.csum_error = 1};
	unsigned int n = mkframe(fb, &c, &o);

	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_BADSUM);
	n = mkframe(fb, &c6, &o);
	zassert_equal(ap_parse(fb, (uint16_t)n, &c6, RCV_NXT, &a), AP_BADSUM);
	/* a flipped bit in the payload-less segment: the ACK number */
	o.csum_error = 0;
	n = mkframe(fb, &c, &o);
	fb[TF_ETH_LEN + TF_IP4_LEN + 11] ^= 0x01;
	zassert_equal(ap_parse(fb, (uint16_t)n, &c, RCV_NXT, &a), AP_BADSUM);
}

ZTEST(zsdr_web_ring, test_drop_off_and_rate)
{
	struct rt_drop d;
	unsigned int hits = 0U;

	rt_drop_set(&d, 0U);
	for (unsigned int i = 0; i < 100000U; i++) {
		zassert_false(rt_drop_hit(&d));
	}
	rt_drop_set(&d, 10U);
	for (unsigned int i = 0; i < 200000U; i++) {
		hits += rt_drop_hit(&d) ? 1U : 0U;
	}
	/* 1 % of 200000 is 2000 */
	zassert_between_inclusive(hits, 1800U, 2200U);
	rt_drop_set(&d, 5000U);
	for (unsigned int i = 0; i < 1000U; i++) {
		zassert_true(rt_drop_hit(&d), "clamped to 1000 permille drops everything");
	}
}

/* ---- spill: sent cells move to spill slots ---- */

#define SP_CELLS 4U
#define SP_SPILL 6U
#define SP_CTL   2U

static struct rs_slot sp_slots[RS_MAX_SLOTS];
static unsigned int sp_ncells = SP_CELLS;
static struct rs_pool sp_pool;
static struct rt sp_rt;
static uint32_t sp_prod;

static void sp_setup_dims(unsigned int cells, unsigned int spill, unsigned int ctl)
{
	sp_ncells = cells;
	rs_init_spill(&sp_pool, sp_slots, (uint16_t)(cells + spill + ctl), (uint16_t)spill, (uint16_t)ctl);
	rs_set_gen(&sp_pool, 1);
	sp_prod = 0;
	rt_init(&sp_rt, &rs_rt_ops, &sp_pool, 1000, 65535, 5000, false, 0);
}

static void sp_setup(void)
{
	sp_setup_dims(SP_CELLS, SP_SPILL, SP_CTL);
}

/* the producer fills n cells; returns nothing, ids come from the pool */
static void sp_feed(unsigned int n)
{
	for (unsigned int i = 0; i < n; i++) {
		const int id = rs_take(&sp_pool);

		zassert_true(id >= 0 && id < (int)sp_ncells, "the producer only gets cells, got %d", id);
		rs_ready(&sp_pool, (uint16_t)id, SEGLEN, 0x100U + (uint64_t)id, 1, sp_prod++);
	}
}

/* sends everything ready; the MAC keeps the frames when `mac_keeps` (no rs_tx_done()) */
static unsigned int sp_send(bool mac_keeps, struct rt_tx *last)
{
	unsigned int n = 0;
	struct rt_tx tx;

	for (;;) {
		rt_poll(&sp_rt, 0, &tx);
		if (tx.kind != RT_TX_NEW && tx.kind != RT_TX_RETX) {
			return n;
		}
		*last = tx;
		n++;
		if (!mac_keeps) {
			rs_tx_done(&sp_pool, tx.slot);
		}
	}
}

static void sp_ack_all_below(unsigned int segs)
{
	rt_ack_in(&sp_rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(segs), .win = 65535, .flags = 0x10}, 1);
	rt_reap(&sp_rt);
}

ZTEST(zsdr_web_ring, test_spill_ids_are_cells_spill_control)
{
	sp_setup();
	for (unsigned int i = 0; i < SP_CELLS; i++) {
		zassert_equal(sp_slots[i].kind, RS_DATA);
	}
	for (unsigned int i = SP_CELLS; i < SP_CELLS + SP_SPILL; i++) {
		zassert_equal(sp_slots[i].kind, RS_SPILL);
	}
	for (unsigned int i = SP_CELLS + SP_SPILL; i < SP_CELLS + SP_SPILL + SP_CTL; i++) {
		zassert_equal(sp_slots[i].kind, RS_CTL);
		zassert_true(rs_ctl_take(&sp_pool) >= (int)(SP_CELLS + SP_SPILL));
	}
	for (unsigned int i = 0; i < SP_CELLS; i++) {
		zassert_equal(rs_take(&sp_pool), (int)i, "the producer gets cells only");
	}
	zassert_equal(rs_take(&sp_pool), -1);
}

ZTEST(zsdr_web_ring, test_spill_picks_only_sent_not_held_cells)
{
	struct rs_spill job;
	struct rt_tx last;

	sp_setup();
	zassert_false(rs_spill_pick(&sp_pool, &sp_rt, &job), "nothing sent");
	sp_feed(4);
	zassert_false(rs_spill_pick(&sp_pool, &sp_rt, &job), "ready is not sent");
	/* the MAC holds all four: not spillable */
	zassert_equal(sp_send(true, &last), 4U);
	zassert_false(rs_spill_pick(&sp_pool, &sp_rt, &job), "the MAC still reads them");
	rs_tx_done(&sp_pool, 1);
	zassert_true(rs_spill_pick(&sp_pool, &sp_rt, &job));
	zassert_equal(job.from, 1U, "the only one the MAC is done with");
	zassert_true(job.to >= SP_CELLS && job.to < SP_CELLS + SP_SPILL);
	zassert_equal(sp_slots[job.to].state, RS_TAKEN);
}

ZTEST(zsdr_web_ring, test_spill_helps_unless_overloaded)
{
	sp_setup();
	sp_pool.rd_n = RS_OVERLOAD_UNSENT;
	zassert_false(rs_spill_helps(&sp_pool, 0U), "nodes are dropped and enough waits to be sent");
	zassert_false(rs_spill_helps(&sp_pool, RS_OVERLOAD_MS));
	zassert_true(rs_spill_helps(&sp_pool, RS_OVERLOAD_MS + 1U), "a late ACK without recent drops is bridged");
	sp_pool.rd_n = RS_OVERLOAD_UNSENT - 1U;
	zassert_true(rs_spill_helps(&sp_pool, 0U), "the sender is about to run dry");
}

ZTEST(zsdr_web_ring, test_overload_threshold_follows_the_block)
{
	zassert_equal(RS_OVERLOAD_UNSENT_FOR(1U), 12U, "small blocks and the Ethernet keep the measured value");
	zassert_equal(RS_OVERLOAD_UNSENT_FOR(5U), 12U, "8 KB blocks");
#ifdef CONFIG_ZSDR_WEB_STAGING_CELLS
	/* the shipped pool: capped at a third of the cells, for both links */
	zassert_equal(RS_OVERLOAD_UNSENT_FOR(11U), CONFIG_ZSDR_WEB_STAGING_CELLS / 3U);
	zassert_true(RS_OVERLOAD_UNSENT <= CONFIG_ZSDR_WEB_STAGING_CELLS / 3U);
#else
	zassert_equal(RS_OVERLOAD_UNSENT_FOR(11U), 24U, "16 KB blocks: two of them and two frames");
#endif
}

#ifdef CONFIG_ZSDR_WEB_STAGING_CELLS
/* 16 KB blocks (11 frames), a drop, then one block leaves: what waits stays at the threshold, so no spill copies */
ZTEST(zsdr_web_ring, test_no_spill_after_a_block_leaves_in_an_overload)
{
	const unsigned int block = 11U;
	const unsigned int waiting = 2U * block + 2U - block; /* two blocks and two frames, one block gone */

	sp_setup();
	sp_pool.rd_n = waiting;
	zassert_equal(RS_OVERLOAD_UNSENT_FOR(block), 12U, "36 cells: a third");
	zassert_true(waiting >= RS_OVERLOAD_UNSENT_FOR(block), "13 waiting frames are still an overload");
	zassert_true(RS_OVERLOAD_UNSENT_FOR(block) + 2U * block <= CONFIG_ZSDR_WEB_STAGING_CELLS,
		     "the threshold and the blocks in flight fit the cells");
	if (RS_OVERLOAD_UNSENT == RS_OVERLOAD_UNSENT_FOR(block)) {
		zassert_false(rs_spill_helps(&sp_pool, 0U));
	}
}
#endif

ZTEST(zsdr_web_ring, test_spill_takes_the_newest_sent_cell)
{
	struct rs_spill job;
	struct rt_tx last;

	sp_setup();
	sp_feed(3);
	zassert_equal(sp_send(false, &last), 3U);
	zassert_true(rs_spill_pick(&sp_pool, &sp_rt, &job));
	zassert_equal(job.from, 2U, "the last sent is the last to be acknowledged");
}

ZTEST(zsdr_web_ring, test_spill_skips_a_sacked_cell)
{
	static const unsigned int newest[1][2] = {{2, 3}};
	struct rs_spill job;
	struct rt_tx last;
	struct rt_ack k = sack_ack(seq_of(0), 1, newest);

	sp_setup();
	sp_rt.sack_perm = true;
	sp_feed(3);
	zassert_equal(sp_send(false, &last), 3U);
	rt_ack_in(&sp_rt, &k, 1);
	zassert_true(rs_spill_pick(&sp_pool, &sp_rt, &job));
	zassert_equal(job.from, 1U, "the peer holds the newest already: its copy is not needed");
}

ZTEST(zsdr_web_ring, test_spill_commit_moves_identity_and_frees_the_cell)
{
	struct rs_spill job;
	struct rt_tx last;

	sp_setup();
	sp_feed(4);
	zassert_equal(sp_send(false, &last), 4U);
	zassert_equal(rs_take(&sp_pool), -1, "no free cell");
	zassert_true(rs_spill_pick(&sp_pool, &sp_rt, &job));
	zassert_true(rt_retarget(&sp_rt, job.from, job.to));
	rs_spill_commit(&sp_pool, &job);
	zassert_equal(sp_slots[job.from].state, RS_FREE);
	zassert_equal(sp_slots[job.to].state, RS_SENT);
	zassert_equal(sp_slots[job.to].len, SEGLEN);
	zassert_equal(sp_slots[job.to].sum, 0x100U + job.from);
	zassert_equal(sp_slots[job.to].prod_seq, sp_slots[3].prod_seq);
	zassert_equal(sp_pool.spilled, 1U);
	zassert_equal(rs_take(&sp_pool), (int)job.from, "the cell is the producer's again");
	/* the window names the spill slot for that segment and nothing else changed */
	zassert_equal(sp_rt.seg[(sp_rt.head + 3) % RT_MAX_INFLIGHT].slot, job.to);
	zassert_equal(sp_rt.seg[sp_rt.head].slot, 0U);
}

ZTEST(zsdr_web_ring, test_spill_ack_frees_the_spill_slot)
{
	struct rs_spill job;
	struct rt_tx last;

	sp_setup();
	sp_feed(4);
	sp_send(false, &last);
	zassert_true(rs_spill_pick(&sp_pool, &sp_rt, &job));
	zassert_true(rt_retarget(&sp_rt, job.from, job.to));
	rs_spill_commit(&sp_pool, &job);
	zassert_equal(sp_pool.free_n[RS_SPILL], SP_SPILL - 1U);
	sp_ack_all_below(4);
	zassert_equal(sp_slots[job.to].state, RS_FREE);
	zassert_equal(sp_pool.free_n[RS_SPILL], SP_SPILL);
	for (unsigned int i = 0; i < SP_CELLS; i++) {
		zassert_equal(sp_slots[i].state, RS_FREE, "cell %u", i);
	}
}

ZTEST(zsdr_web_ring, test_spill_retransmit_uses_the_spilled_copy)
{
	struct rs_spill job;
	struct rt_tx last;
	struct rt_tx tx;

	sp_setup();
	sp_feed(4);
	sp_send(false, &last);
	zassert_true(rs_spill_pick(&sp_pool, &sp_rt, &job));
	zassert_equal(job.from, 3U);
	zassert_true(rt_retarget(&sp_rt, job.from, job.to));
	rs_spill_commit(&sp_pool, &job);
	/* segments 0..2 acknowledged, the peer reports 3 lost by an RTO */
	sp_ack_all_below(3);
	rt_poll(&sp_rt, 0, &tx);
	zassert_equal(tx.kind, RT_TX_NONE);
	rt_poll(&sp_rt, RT_RTO_INIT_MS + 1U, &tx);
	zassert_equal(tx.kind, RT_TX_RETX);
	zassert_equal(tx.seq, seq_of(3));
	zassert_equal(tx.slot, job.to, "the retransmission reads the PSRAM copy");
	zassert_equal(sp_slots[job.to].tx_pending, 1);
	rs_tx_done(&sp_pool, tx.slot);
	/* then it is acknowledged and everything is free again */
	sp_ack_all_below(4);
	zassert_equal(rs_free_count(&sp_pool), SP_CELLS + SP_SPILL + SP_CTL);
}

ZTEST(zsdr_web_ring, test_spill_retransmit_queued_during_the_copy_keeps_the_cell_until_the_mac_is_done)
{
	struct rs_spill job;
	struct rt_tx last;
	struct rt_tx tx;

	sp_setup();
	sp_feed(1);
	sp_send(false, &last);
	zassert_true(rs_spill_pick(&sp_pool, &sp_rt, &job));
	/* an RTO retransmission of the cell goes to the MAC while the copy runs */
	rt_poll(&sp_rt, RT_RTO_INIT_MS + 1U, &tx);
	zassert_equal(tx.kind, RT_TX_RETX);
	zassert_equal(tx.slot, job.from);
	zassert_true(rt_retarget(&sp_rt, job.from, job.to));
	rs_spill_commit(&sp_pool, &job);
	zassert_not_equal(sp_slots[job.from].state, RS_FREE, "the MAC reads the cell");
	zassert_false(rs_take(&sp_pool) == (int)job.from);
	rs_tx_done(&sp_pool, tx.slot);
	zassert_equal(sp_slots[job.from].state, RS_FREE, "freed when the frame completes");
}

ZTEST(zsdr_web_ring, test_spill_acked_during_the_copy_is_cancelled)
{
	struct rs_spill job;
	struct rt_tx last;

	sp_setup();
	sp_feed(2);
	sp_send(false, &last);
	zassert_true(rs_spill_pick(&sp_pool, &sp_rt, &job));
	zassert_equal(job.from, 1U);
	/* the ACK covers it and the reap releases it while the copy runs */
	sp_ack_all_below(2);
	zassert_equal(sp_slots[job.from].state, RS_ACKED, "held by the copy");
	zassert_false(rt_retarget(&sp_rt, job.from, job.to), "no longer in the window");
	rs_spill_cancel(&sp_pool, &job);
	zassert_equal(sp_slots[job.from].state, RS_FREE);
	zassert_equal(sp_slots[job.to].state, RS_FREE);
	zassert_equal(sp_pool.spill_cancelled, 1U);
	zassert_equal(sp_pool.free_n[RS_SPILL], SP_SPILL);
}

ZTEST(zsdr_web_ring, test_spill_stops_when_no_spill_slot_is_free)
{
	struct rs_spill job;
	struct rt_tx last;
	unsigned int spilled = 0;

	sp_setup();
	sp_feed(4);
	zassert_equal(sp_send(false, &last), 4U);
	while (rs_spill_pick(&sp_pool, &sp_rt, &job)) {
		zassert_true(rt_retarget(&sp_rt, job.from, job.to));
		rs_spill_commit(&sp_pool, &job);
		spilled++;
	}
	zassert_equal(spilled, 4U, "every sent cell moved");
	zassert_equal(sp_pool.free_n[RS_SPILL], SP_SPILL - 4U);
	/* refill: the spill slots left take the next round, then it is over */
	sp_feed(4);
	zassert_equal(sp_send(false, &last), 4U);
	spilled = 0;
	while (rs_spill_pick(&sp_pool, &sp_rt, &job)) {
		zassert_true(rt_retarget(&sp_rt, job.from, job.to));
		rs_spill_commit(&sp_pool, &job);
		spilled++;
	}
	zassert_equal(spilled, SP_SPILL - 4U, "the spill slots run out");
	zassert_equal(sp_pool.free_n[RS_SPILL], 0U);
}

/* every slot is free or in use exactly once: the stacks hold the FREE slots, each once, under its own kind */
static void sp_check_conserved(void)
{
	bool seen[RS_MAX_SLOTS] = {false};
	unsigned int on_stacks = 0U;
	unsigned int free_slots = 0U;

	for (unsigned int kind = 0; kind < RS_KINDS; kind++) {
		const uint16_t *stack = kind == RS_SPILL ? sp_pool.free_spill : sp_pool.free_[kind];

		for (unsigned int i = 0; i < sp_pool.free_n[kind]; i++) {
			zassert_false(seen[stack[i]], "slot %u is on the stacks twice", stack[i]);
			seen[stack[i]] = true;
			zassert_equal(sp_slots[stack[i]].state, RS_FREE, "slot %u on a stack is not free", stack[i]);
			zassert_equal(sp_slots[stack[i]].kind, kind);
			on_stacks++;
		}
	}
	for (unsigned int i = 0; i < sp_pool.n; i++) {
		free_slots += sp_slots[i].state == RS_FREE ? 1U : 0U;
	}
	zassert_equal(on_stacks, free_slots, "a free slot is on no stack");
	zassert_equal(rs_free_count(&sp_pool), free_slots);
}

ZTEST(zsdr_web_ring, test_spill_ack_counted_but_not_reaped_during_the_copy)
{
	struct rs_spill job;
	struct rt_tx last;

	sp_setup();
	sp_feed(2);
	sp_send(false, &last);
	zassert_true(rs_spill_pick(&sp_pool, &sp_rt, &job));
	zassert_equal(job.from, 1U);
	/* the interrupt counted the ACK, the ring thread did not reap yet */
	rt_ack_in(&sp_rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(2), .win = 65535, .flags = 0x10}, 1);
	zassert_false(rt_retarget(&sp_rt, job.from, job.to), "the segment left the window");
	rs_spill_cancel(&sp_pool, &job);
	zassert_equal(sp_slots[job.to].state, RS_FREE);
	zassert_not_equal(sp_slots[job.from].state, RS_FREE, "the reap has not released the cell yet");
	rt_reap(&sp_rt);
	zassert_equal(sp_slots[job.from].state, RS_FREE, "the later reap frees the cell");
	sp_check_conserved();
	zassert_equal(sp_pool.free_n[RS_SPILL], SP_SPILL);
}

ZTEST(zsdr_web_ring, test_spill_flush_between_pick_and_commit)
{
	struct rs_spill job;
	struct rt_tx last;

	sp_setup();
	sp_feed(3);
	sp_send(false, &last);
	zassert_true(rs_spill_pick(&sp_pool, &sp_rt, &job));
	/* the connection goes away (detach) while the copy runs */
	rt_flush(&sp_rt);
	zassert_false(rt_retarget(&sp_rt, job.from, job.to), "the window is empty");
	rs_spill_cancel(&sp_pool, &job);
	sp_check_conserved();
	zassert_equal(rs_free_count(&sp_pool), SP_CELLS + SP_SPILL + SP_CTL, "everything is back");
}

ZTEST(zsdr_web_ring, test_spill_retransmit_done_before_commit)
{
	struct rs_spill job;
	struct rt_tx last;
	struct rt_tx tx;

	sp_setup();
	sp_feed(1);
	sp_send(false, &last);
	zassert_true(rs_spill_pick(&sp_pool, &sp_rt, &job));
	rt_poll(&sp_rt, RT_RTO_INIT_MS + 1U, &tx);
	zassert_equal(tx.kind, RT_TX_RETX);
	zassert_equal(tx.slot, job.from);
	rs_tx_done(&sp_pool, tx.slot); /* the MAC is done before the copy is */
	zassert_equal(sp_slots[job.from].state, RS_SENT, "the copy still holds the cell");
	zassert_true(rt_retarget(&sp_rt, job.from, job.to));
	rs_spill_commit(&sp_pool, &job);
	zassert_equal(sp_slots[job.from].state, RS_FREE, "the commit releases the last hold");
	sp_check_conserved();
	sp_ack_all_below(1);
	zassert_equal(rs_free_count(&sp_pool), SP_CELLS + SP_SPILL + SP_CTL);
}

ZTEST(zsdr_web_ring, test_spill_retransmit_during_the_copy_then_ack_of_the_spilled_segment)
{
	struct rs_spill job;
	struct rt_tx last;
	struct rt_tx tx;

	sp_setup();
	sp_feed(1);
	sp_send(false, &last);
	zassert_true(rs_spill_pick(&sp_pool, &sp_rt, &job));
	rt_poll(&sp_rt, RT_RTO_INIT_MS + 1U, &tx);
	zassert_equal(tx.kind, RT_TX_RETX);
	zassert_true(rt_retarget(&sp_rt, job.from, job.to));
	rs_spill_commit(&sp_pool, &job);
	/* the ACK of the renamed segment arrives while the MAC still reads the cell */
	sp_ack_all_below(1);
	zassert_equal(sp_slots[job.to].state, RS_FREE, "the spill slot is released by the ACK");
	zassert_not_equal(sp_slots[job.from].state, RS_FREE, "the MAC reads the cell");
	sp_check_conserved();
	rs_tx_done(&sp_pool, tx.slot);
	zassert_equal(sp_slots[job.from].state, RS_FREE);
	sp_check_conserved();
	zassert_equal(rs_free_count(&sp_pool), SP_CELLS + SP_SPILL + SP_CTL);
}

#define SW_MAC 6U

/* random walk over the whole spill protocol: whatever the order, no slot is lost or freed twice */
ZTEST(zsdr_web_ring, test_spill_never_leaks_or_double_frees)
{
	struct rs_spill job;
	struct rt_tx tx;
	uint16_t mac[SW_MAC];
	unsigned int nmac = 0U;
	unsigned int sent = 0U;
	unsigned int acked = 0U;
	uint32_t now = 0U;
	bool held = false;

	sp_setup();
	for (unsigned int step = 0; step < 6000U; step++) {
		switch (rnd() % 9U) {
		case 0:
		case 1: {
			const int id = rs_take(&sp_pool);

			if (id >= 0) {
				rs_ready(&sp_pool, (uint16_t)id, SEGLEN, 0x100U + (uint64_t)id, 1, sp_prod++);
			}
			break;
		}
		case 2:
			now += rnd() % 400U; /* some of these reach an RTO */
			rt_poll(&sp_rt, now, &tx);
			if (tx.kind == RT_TX_NEW || tx.kind == RT_TX_RETX) {
				sent += tx.kind == RT_TX_NEW ? 1U : 0U;
				if (nmac < SW_MAC) {
					mac[nmac++] = tx.slot;
				} else {
					rs_tx_done(&sp_pool, tx.slot);
				}
			}
			break;
		case 3:
			held = held || rs_spill_pick(&sp_pool, &sp_rt, &job);
			break;
		case 4:
			if (held) {
				if (rt_retarget(&sp_rt, job.from, job.to)) {
					rs_spill_commit(&sp_pool, &job);
				} else {
					rs_spill_cancel(&sp_pool, &job);
				}
				held = false;
			}
			break;
		case 5:
			acked += rnd() % (sent - acked + 1U);
			rt_ack_in(&sp_rt, &(struct rt_ack){.seq = 5000, .ack = seq_of(acked), .win = 65535, .flags = 0x10}, now);
			break;
		case 6:
			rt_reap(&sp_rt);
			break;
		case 7:
			if (nmac != 0U) {
				rs_tx_done(&sp_pool, mac[--nmac]);
			}
			break;
		default:
			if (rnd() % 40U == 0U) {
				rt_flush(&sp_rt); /* the connection goes away, a held spill included */
				acked = sent;
			}
			break;
		}
		sp_check_conserved();
	}
	if (held) {
		if (rt_retarget(&sp_rt, job.from, job.to)) {
			rs_spill_commit(&sp_pool, &job);
		} else {
			rs_spill_cancel(&sp_pool, &job);
		}
	}
	while (nmac != 0U) {
		rs_tx_done(&sp_pool, mac[--nmac]);
	}
	rt_flush(&sp_rt);
	rs_drop_unsent(&sp_pool);
	sp_check_conserved();
	zassert_equal(rs_free_count(&sp_pool), SP_CELLS + SP_SPILL + SP_CTL, "nothing leaked");
}

#ifdef CONFIG_ZSDR_WEB_STAGING
/* The shipped pool (the firmware's defaults: 36 cells, 64 spill slots, 4 control slots) on the 128 entry stacks. */
#define SH_CELLS CONFIG_ZSDR_WEB_STAGING_CELLS
#define SH_SPILL CONFIG_ZSDR_WEB_SPILL_SLOTS
#define SH_CTL   4U
#define SH_MORE  (65535U / SEGLEN - SH_CELLS) /* the peer's window of 65535 bytes holds 47 segments */

BUILD_ASSERT(RS_MAX_SLOTS == 128U, "the variant builds the firmware's pool size");

ZTEST(zsdr_web_ring, test_shipped_pool_fifos_wrap_at_128)
{
	struct rt_tx last;

	sp_setup_dims(SH_CELLS, SH_SPILL, SH_CTL);
	zassert_equal(sp_pool.n, 104U);
	zassert_equal(sp_pool.free_n[RS_DATA], SH_CELLS);
	zassert_equal(sp_pool.free_n[RS_SPILL], SH_SPILL);
	zassert_equal(sp_pool.free_n[RS_CTL], SH_CTL);
	/* 6 rounds of all cells: the ready FIFO's head passes 128 */
	for (unsigned int round = 0; round < 6U; round++) {
		sp_feed(SH_CELLS);
		zassert_equal(sp_send(false, &last), SH_CELLS);
		sp_ack_all_below((round + 1U) * SH_CELLS);
		zassert_equal(sp_pool.free_n[RS_DATA], SH_CELLS);
	}
	zassert_true(sp_pool.rd_head < RS_MAX_SLOTS);
	/* the control FIFO wraps too: 40 packets through 4 slots */
	for (unsigned int i = 0; i < 40U * 4U; i++) {
		struct rs_item it;
		const int id = rs_ctl_take(&sp_pool);

		zassert_true(id >= (int)(SH_CELLS + SH_SPILL));
		rs_ctl_ready(&sp_pool, (uint16_t)id, 60U, 0U);
		zassert_true(rs_peek(&sp_pool, &it));
		zassert_equal(it.slot, (uint16_t)id);
		rs_pop(&sp_pool);
		rs_acked(&sp_pool, (uint16_t)id);
	}
	zassert_true(sp_pool.ctl_head < RS_MAX_SLOTS);
	sp_check_conserved();
}

ZTEST(zsdr_web_ring, test_shipped_pool_spills_to_the_window_limit)
{
	struct rt_tx last;
	struct rs_spill job;
	unsigned int spilled = 0U;

	sp_setup_dims(SH_CELLS, SH_SPILL, SH_CTL);
	sp_feed(SH_CELLS);
	zassert_equal(sp_send(false, &last), SH_CELLS);
	while (rs_spill_pick(&sp_pool, &sp_rt, &job)) {
		zassert_true(rt_retarget(&sp_rt, job.from, job.to));
		rs_spill_commit(&sp_pool, &job);
		spilled++;
	}
	zassert_equal(spilled, SH_CELLS);
	/* cells again: the window holds the spilled segments and as many new ones as the peer's 64 KB window allows */
	sp_feed(SH_MORE);
	zassert_equal(sp_send(false, &last), SH_MORE);
	sp_check_conserved();
	sp_ack_all_below(SH_CELLS + SH_MORE);
	zassert_equal(rs_free_count(&sp_pool), SH_CELLS + SH_SPILL + SH_CTL);
	sp_check_conserved();
}
#endif
