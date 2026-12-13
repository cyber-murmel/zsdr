/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of lib/flrc/flrc_tx.c (flrc_tx.h): the bits on air against flrc_ref.py (bit exact),
 * the IQ against the exact-time model of flrc_tx_vectors.py (within IQ_TOL), chunk split
 * invariance of the render, and a round trip through the C receiver (flrc_phy.h).
 */

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/ztest.h>

#include <zsdr/flrc_phy.h>
#include <zsdr/flrc_tx.h>

#include "tx_vectors.h"

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

/* The C modulator against the float model of flrc_tx_vectors.py: the largest difference of a
 * component, in LSB (0.4% of the 16000 amplitude, measured 48; the 4096 entry cosine table's phase step is
 * 1.5 mrad, which is up to 24 LSB, and the Q15 rounding and the phase table add a few).
 */
#define IQ_TOL_LSB 64

#define MAXN 70000U

static struct flrc_tx tx;
static struct zsdr_iq16 frame[MAXN];
static struct zsdr_iq16 frame2[MAXN];
static int16_t iq[2U * MAXN];
static uint8_t memory[32768] __aligned(8);
static struct flrc_phy rx;
static struct flrc_phy_frame got[4];

ZTEST_SUITE(flrc_tx, NULL, NULL, NULL, NULL, NULL);

static struct flrc_tx_cfg cfg_of(const struct tx_frame *v)
{
	struct flrc_tx_cfg c;

	memset(&c, 0, sizeof(c));
	flrc_phy_cfg_default(&c.phy, (enum flrc_phy_mode)v->mode, v->rate);
	memset(&c.phy.sync[0], 0, sizeof(c.phy.sync[0]));
	c.phy.sync[0].len = v->sync_len;
	memcpy(c.phy.sync[0].word, v->sync, 5);
	c.phy.header = v->header;
	c.phy.crc = v->crc;
	c.phy.whiten = v->whiten;
	c.phy.length = v->len;
	c.phy.pre_bits = v->pre;
	c.phy.h_q12 = v->mode == FLRC_PHY_MODE_GFSK ? v->h_q12 : 0U;
	c.out_hz = 4000000U;
	return c;
}

ZTEST(flrc_tx, test_bits_exact)
{
	for (size_t i = 0; i < ARRAY_LEN(tx_frames); i++) {
		const struct tx_frame *v = &tx_frames[i];
		struct flrc_tx_cfg c = cfg_of(v);
		int n = flrc_tx_init(&tx, &c, &tx_pay[v->pay_off], v->len);

		zassert_true(n > 0, "frame %zu: init %d", i, n);
		zassert_equal(tx.nbits, v->nbits, "frame %zu: %u bits, reference %u", i, tx.nbits, v->nbits);
		zassert_mem_equal(tx.packed, &tx_bits[v->bits_off], (v->nbits + 7U) / 8U, "frame %zu: bits", i);
	}
}

ZTEST(flrc_tx, test_refuses)
{
	const struct tx_frame *v = &tx_frames[1];
	struct flrc_tx_cfg c = cfg_of(v);

	zassert_equal(flrc_tx_init(&tx, &c, tx_pay, 0), -EINVAL);
	c.out_hz = c.phy.rate_hz; /* below twice the bit rate */
	zassert_equal(flrc_tx_init(&tx, &c, &tx_pay[v->pay_off], v->len), -EINVAL);
	c = cfg_of(v);
	c.phy.cr = FLRC_PHY_CR_3_4;
	zassert_equal(flrc_tx_init(&tx, &c, &tx_pay[v->pay_off], v->len), -ENOTSUP);
	c = cfg_of(v);
	c.bt_q8 = 64; /* BT 0.25 */
	zassert_equal(flrc_tx_init(&tx, &c, &tx_pay[v->pay_off], v->len), -EINVAL);
	c = cfg_of(&tx_frames[0]); /* no header: the length must be the configured one */
	zassert_equal(flrc_tx_init(&tx, &c, tx_pay, 7), -EINVAL);
}

static size_t render_all(const struct flrc_tx_cfg *c, const struct tx_frame *v, struct zsdr_iq16 *out)
{
	int n = flrc_tx_init(&tx, c, &tx_pay[v->pay_off], v->len);
	size_t got_n;

	zassert_true(n > 0 && (size_t)n <= MAXN, "init %d", n);
	got_n = flrc_tx_render(&tx, out, MAXN);
	zassert_equal(got_n, (size_t)n, "rendered %zu of %d", got_n, n);
	zassert_equal(flrc_tx_render(&tx, out, 4), 0U, "samples after the end");
	return got_n;
}

ZTEST(flrc_tx, test_iq_vs_reference)
{
	int worst_all = 0;

	for (size_t k = 0; k < ARRAY_LEN(tx_iqs); k++) {
		const struct tx_iq *r = &tx_iqs[k];
		const struct tx_frame *v = &tx_frames[r->frame];
		struct flrc_tx_cfg c = cfg_of(v);
		size_t n;
		int worst = 0;

		c.out_hz = r->out_hz;
		c.bt_q8 = r->bt_q8;
		c.if_hz = r->if_hz;
		c.ramp_samples = r->ramp;
		c.amp = r->amp;
		n = render_all(&c, v, frame);
		zassert_equal(n, r->nsamp, "case %zu: %zu samples, reference %u", k, n, r->nsamp);
		for (size_t s = 0; s < n; s++) {
			int di = abs(frame[s].i - tx_iq_data[r->off + 2U * s]);
			int dq = abs(frame[s].q - tx_iq_data[r->off + 2U * s + 1U]);

			worst = MAX(worst, MAX(di, dq));
		}
		if (worst > worst_all) {
			worst_all = worst;
		}
		zassert_true(worst <= IQ_TOL_LSB, "case %zu (frame %u, %u Hz, bt %u): max |diff| %d LSB", k,
			     r->frame, r->out_hz, r->bt_q8, worst);
	}
	printk("IQ vs model: largest difference %d LSB (tolerance %d)\n", worst_all, IQ_TOL_LSB);
}

ZTEST(flrc_tx, test_chunk_invariance)
{
	static const size_t sizes_extra[] = {64, 100, 511, 512, 513, 1000};

	for (size_t k = 0; k < ARRAY_LEN(tx_iqs); k += 3) {
		const struct tx_iq *r = &tx_iqs[k];
		const struct tx_frame *v = &tx_frames[r->frame];
		struct flrc_tx_cfg c = cfg_of(v);
		size_t total;

		c.out_hz = r->out_hz;
		c.bt_q8 = r->bt_q8;
		c.if_hz = r->if_hz;
		c.ramp_samples = r->ramp;
		c.amp = r->amp;
		total = render_all(&c, v, frame);
		for (size_t m = 0; m < 40U + ARRAY_LEN(sizes_extra); m++) {
			size_t chunk = m < 40U ? m + 1U : sizes_extra[m - 40U];
			size_t pos = 0;

			zassert_true(flrc_tx_source_init(&tx, &c, &tx_pay[v->pay_off], v->len) > 0);
			while (pos < total) {
				size_t want = MIN(chunk, MAXN - pos);
				size_t g = flrc_tx_source_render(&tx, &frame2[pos], want);

				zassert_true(g == want || pos + g == total, "case %zu chunk %zu: got %zu", k, chunk, g);
				pos += g;
			}
			zassert_equal(flrc_tx_source_render(&tx, frame2, chunk), 0U);
			zassert_mem_equal(frame, frame2, total * sizeof(frame[0]), "case %zu chunk %zu", k, chunk);
		}
	}
}

/* ------------------------------------------------------------------ round trip through the C receiver */

#define LEAD  40U /* symbols of silence before and after the burst */
#define AMP   8000

static unsigned int rt_run, rt_fail;

static void payload_fill(uint8_t *p, unsigned int len, unsigned int salt)
{
	for (unsigned int i = 0; i < len; i++) {
		p[i] = (uint8_t)(0x35U * (i + 1U) + salt * 0x6bU + (i * i >> 2));
	}
}

/* Transmit one frame with the configuration and receive it; false (and a message) on a failure. */
static bool round_trip(const struct flrc_tx_cfg *c, unsigned int len, unsigned int salt, const char *what)
{
	uint8_t p[255];
	struct flrc_phy_cfg rc = c->phy;
	size_t n, lead = (size_t)((uint64_t)LEAD * c->out_hz / c->phy.rate_hz), total, nf;
	int ret;

	payload_fill(p, len, salt);
	ret = flrc_tx_init(&tx, c, p, len);
	zassert_true(ret > 0, "%s: tx init %d", what, ret);
	n = flrc_tx_render(&tx, frame, MAXN);
	total = lead + n + lead;
	zassert_true(total <= MAXN, "%s: %zu samples", what, total);
	memset(iq, 0, 2U * total * sizeof(iq[0]));
	for (size_t s = 0; s < n; s++) {
		iq[2U * (lead + s)] = frame[s].i;
		iq[2U * (lead + s) + 1U] = frame[s].q;
	}
	rc.fs_hz = c->out_hz;
	rc.in_shift = 0;
	ret = flrc_phy_init(&rx, &rc, memory, sizeof(memory), NULL, NULL);
	zassert_equal(ret, 0, "%s: rx init %d", what, ret);
	nf = flrc_phy_decode_buffer(&rx, iq, total, 4000U, got, ARRAY_LEN(got));
	rt_run++;
	if (nf != 1U || got[0].len != len || memcmp(got[0].payload, p, len) != 0 || !got[0].crc_ok) {
		rt_fail++;
		printk("ROUND TRIP FAIL %s: %zu frames (syncs %u, aborted %u)", what, nf, rx.stats.syncs,
		       rx.stats.aborted);
		if (nf > 0U) {
			printk(", len %u, crc_ok %d, payload %s", got[0].len, got[0].crc_ok,
			       memcmp(got[0].payload, p, MIN(len, (unsigned int)got[0].len)) == 0 ? "same" : "differs");
		}
		printk("\n");
		return false;
	}
	return true;
}

static const unsigned int plens[] = {6, 64, 117};

ZTEST(flrc_tx, test_roundtrip_flrc)
{
	static const uint32_t rates[] = {260000, 325000, 520000, 650000, 1040000, 1300000};
	static const uint16_t bts[] = {FLRC_TX_BT_OFF, FLRC_TX_BT_0_5, FLRC_TX_BT_1_0};

	rt_run = rt_fail = 0;
	for (size_t i = 0; i < ARRAY_LEN(rates); i++) {
		for (size_t b = 0; b < ARRAY_LEN(bts); b++) {
			for (size_t l = 0; l < ARRAY_LEN(plens); l++) {
				struct flrc_tx_cfg c;
				char what[64];

				memset(&c, 0, sizeof(c));
				flrc_phy_cfg_default(&c.phy, FLRC_PHY_MODE_FLRC, rates[i]);
				c.phy.header = (l != 1U);
				c.phy.length = (uint8_t)plens[l];
				c.phy.crc = (uint8_t)(1U + (i + l) % 3U);
				c.out_hz = 4000000U;
				c.bt_q8 = bts[b];
				c.amp = AMP;
				snprintk(what, sizeof(what), "FLRC %u b/s bt_q8 %u %u B", rates[i], bts[b], plens[l]);
				round_trip(&c, plens[l], (unsigned int)(i + b), what);
			}
		}
	}
	printk("FLRC round trips: %u run, %u failed\n", rt_run, rt_fail);
	zassert_equal(rt_fail, 0U, "%u of %u round trips failed", rt_fail, rt_run);
}

ZTEST(flrc_tx, test_roundtrip_gfsk)
{
	static const uint32_t rates[] = {250000, 1000000, 2000000};
	static const uint16_t hs[] = {2048, 4096};
	static const uint16_t bts[] = {FLRC_TX_BT_OFF, FLRC_TX_BT_0_5};

	rt_run = rt_fail = 0;
	for (size_t i = 0; i < ARRAY_LEN(rates); i++) {
		for (size_t h = 0; h < ARRAY_LEN(hs); h++) {
			for (unsigned int wh = 0; wh < 2U; wh++) {
				for (size_t b = 0; b < ARRAY_LEN(bts); b++) {
					for (size_t l = 0; l < ARRAY_LEN(plens); l++) {
						struct flrc_tx_cfg c;
						char what[80];

						memset(&c, 0, sizeof(c));
						flrc_phy_cfg_default(&c.phy, FLRC_PHY_MODE_GFSK, rates[i]);
						c.phy.h_q12 = hs[h];
						c.phy.whiten = wh != 0U;
						c.phy.header = (l != 1U);
						c.phy.length = (uint8_t)plens[l];
						c.phy.crc = (uint8_t)(1U + (l & 1U));
						/* h = 1.0 at 2 Mb/s needs more than 4 MS/s at the receiver */
						c.out_hz = rates[i] >= 2000000U ? 8000000U : 4000000U;
						c.bt_q8 = bts[b];
						c.amp = AMP;
						snprintk(what, sizeof(what), "GFSK %u b/s h %u wh %u bt_q8 %u %u B", rates[i],
							 hs[h], wh, bts[b], plens[l]);
						round_trip(&c, plens[l], (unsigned int)(i + h + wh + b), what);
					}
				}
			}
		}
	}
	printk("GFSK round trips: %u run, %u failed\n", rt_run, rt_fail);
	zassert_equal(rt_fail, 0U, "%u of %u round trips failed", rt_fail, rt_run);
}
