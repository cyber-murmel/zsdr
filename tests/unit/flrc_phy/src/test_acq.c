/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The acquisition at the start of a burst (lib/gfsk/gfsk_d2.c): FLRC 650 kb/s at 2 MS/s with a short
 * preamble (16 bits, and the SX1280's minimum of 8) and a carrier offset near what the sync word
 * tolerance bears. The early symbols are decided while the timing loop and the offset estimate settle;
 * GFSK_D2_ACQ_RETIME decides them again once the acquisition has ended. The rate of frames that reach the
 * sync word is counted over a set of seeds, without and with the flag.
 */

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/ztest.h>

#include <test_rng.h>

#include <zsdr/flrc_phy.h>
#include <zsdr/gfsk_d2.h>
#include <zsdr/gfsk_modx.h>

#define RATE   650000U
#define FS     2000000U
#define LEAD   60U /* symbols of noise before the burst */
#define TAIL   30U
#define MAXN   40000U
#define MAXB   1200U
#define AMP    3000.0
#define NSEEDS 60U
#define LEN    20U

static struct zsdr_iq16 aq_frame[MAXN];
static int16_t aq_iq[2U * MAXN];
static uint8_t aq_bits[MAXB], aq_bytes[MAXB / 8U + 1U];
static uint8_t aq_mem[16384] __aligned(8);
static struct flrc_phy aq_rx;
static unsigned int aq_ok;
static unsigned int aq_lead_extra; /* samples added to the lead: the timing phase of the burst */
static unsigned int
	aq_cut; /* samples of the burst's start that are missing (the PA ramp, a late trigger) */
static uint64_t aq_mask;
static uint8_t aq_serr;
static unsigned int aq_decoy; /* bit errors in the sync word of a frame sent before the true one */
static bool aq_decoy_only; /* without the true frame behind it, and without the flush at the end */
static bool aq_narrow; /* search the sync word at the configured tolerance only, as before the wider
			  search */

ZTEST_SUITE(flrc_acq, NULL, NULL, NULL, NULL, NULL);

static void aq_cb(const struct flrc_phy_frame *f, void *user)
{
	ARG_UNUSED(user);
	aq_ok += f->crc_ok ? 1U : 0U;
	aq_mask = f->sync_mask;
	aq_serr = f->sync_err;
}

static struct flrc_phy_cfg aq_cfg(uint8_t pre)
{
	struct flrc_phy_cfg cfg;

	flrc_phy_cfg_default(&cfg, FLRC_PHY_MODE_FLRC, RATE);
	cfg.fs_hz = FS;
	cfg.crc = 2;
	cfg.length = LEN;
	cfg.pre_bits = pre;
	cfg.ring_samples = 1024;
	return cfg;
}

/* The flags the framer gives the receiver for a preamble of @p pre bits. */
static uint32_t aq_flags(uint8_t pre)
{
	struct flrc_phy_cfg cfg = aq_cfg(pre);

	zassert_equal(flrc_phy_init(&aq_rx, &cfg, aq_mem, sizeof(aq_mem), aq_cb, NULL), 0);
	return aq_rx.d2.cfg.flags;
}

/* One burst of a random payload at @p cfo_hz and @p ebn0_db; returns whether the receiver took its sync word. */
static bool aq_run(uint8_t pre, double cfo_hz, double ebn0_db, uint64_t seed, bool redecide)
{
	struct flrc_phy_cfg cfg = aq_cfg(pre);
	uint8_t payload[LEN];
	struct gfsk_modx_cfg mc = {.bit_rate_hz = RATE, .sample_rate_hz = FS, .h = 0.5f, .bt = 0.5f,
				   .if_hz = (int32_t)lrint(cfo_hz), .amp = (int16_t)AMP};
	struct gfsk_modx mod;
	double sigma = sqrt(AMP * AMP * FS / (2.0 * pow(10.0, ebn0_db / 10.0) * RATE));
	size_t nfr, n, lead = LEAD * FS / RATE + aq_lead_extra;
	int nb;

	test_rng_seed(seed);
	for (unsigned int i = 0; i < LEN; i++) {
		payload[i] = (uint8_t)(test_rng_gauss() * 64.0);
	}
	nb = flrc_phy_air_bits(&cfg, payload, LEN, aq_bits, sizeof(aq_bits));
	zassert_true(nb > 0, "air bits %d", nb);
	if (aq_decoy != 0U) { /* the same frame again, behind a copy whose sync word has errors */
		zassert_true(2 * nb <= (int)sizeof(aq_bits));
		memcpy(&aq_bits[nb], aq_bits, (size_t)nb);
		for (unsigned int j = 0; j < aq_decoy; j++) {
			aq_bits[pre + 3U + 4U * j] ^= 1U;
		}
		nb = aq_decoy_only ? nb : 2 * nb;
	}
	mc.nbits = (uint32_t)nb;
	memset(aq_bytes, 0, sizeof(aq_bytes));
	for (int k = 0; k < nb; k++) {
		aq_bytes[k / 8] |= (uint8_t)(aq_bits[k] << (7 - k % 8));
	}
	zassert_true(gfsk_modx_init(&mod, &mc, aq_bytes, ((size_t)nb + 7U) / 8U) > 0);
	nfr = gfsk_modx_render(&mod, aq_frame, MAXN);
	n = lead + nfr + TAIL * FS / RATE;
	zassert_true(n <= MAXN, "buffer %zu", n);
	for (size_t m = 0; m < n; m++) {
		double vi = sigma * test_rng_gauss(), vq = sigma * test_rng_gauss();

		if (m >= lead + aq_cut && m - lead < nfr) {
			vi += aq_frame[m - lead].i;
			vq += aq_frame[m - lead].q;
		}
		aq_iq[2U * m] = (int16_t)lrint(vi);
		aq_iq[2U * m + 1U] = (int16_t)lrint(vq);
	}
	zassert_equal(flrc_phy_init(&aq_rx, &cfg, aq_mem, sizeof(aq_mem), aq_cb, NULL), 0);
	if (!redecide) {
		aq_rx.d2.cfg.flags &= ~GFSK_D2_ACQ_RETIME;
	}
	if (aq_narrow) {
		zassert_equal(
			gfsk_sync_set(&aq_rx.sync, 0, aq_rx.pat[0], aq_rx.pat_len[0], aq_rx.tol[0]),
			0);
	}
	aq_ok = 0;
	for (size_t off = 0; off < n; off += 64U) {
		flrc_phy_feed(&aq_rx, &aq_iq[2U * off], MIN(64U, n - off));
	}
	if (!aq_decoy_only) {
		flrc_phy_flush(&aq_rx);
	}
	return aq_rx.stats.syncs != 0U;
}

/* Frames that reached their sync word out of NSEEDS bursts at offsets spread over +-@p cfo_max_hz. */
static unsigned int aq_hits(uint8_t pre, double cfo_max_hz, double ebn0_db, bool redecide)
{
	unsigned int hits = 0;

	for (unsigned int k = 0; k < NSEEDS; k++) {
		double frac = ((double)k / (NSEEDS - 1U)) * 2.0 - 1.0;

		hits += aq_run(pre, frac * cfo_max_hz, ebn0_db, 0xacc0ULL + k, redecide) ? 1U : 0U;
	}
	return hits;
}

/*
 * The loop can hang half a symbol off the preamble (no pair of d differs) and takes about 17 symbols
 * to leave: with 16 preamble bits the sync word is decided on bad timing. Before the half symbol
 * move 75 to 85 percent of the frames reached the sync word.
 */
ZTEST(flrc_acq, test_retime_pre16)
{
	static const double cfo[] = {20000, 60000, 100000, 140000};

	aq_narrow = true; /* the wider search of the sync word would hide what the timing costs */
	for (size_t i = 0; i < ARRAY_SIZE(cfo); i++) {
		unsigned int before = aq_hits(16, cfo[i], 18.0, false), after = aq_hits(16, cfo[i], 18.0, true);

		printk("ACQ pre 16 cfo +-%.0f: before %u after %u of %u\n", cfo[i], before, after, NSEEDS);
		zassert_true(after >= NSEEDS - 3U, "cfo %.0f: %u of %u", cfo[i], after, NSEEDS);
		zassert_true(after >= before + 3U, "cfo %.0f: %u before, %u after", cfo[i], before, after);
	}
	aq_narrow = false;
}

/* The shortest preamble (8 bits) is gone by the time the half symbol move could act, and the move cost
 * frames at 10 to 14 dB: the framer does not set the flag, so the result is that of the flag off. */
ZTEST(flrc_acq, test_retime_pre8_off)
{
	static const double cfo[] = {20000, 60000};

	for (size_t i = 0; i < ARRAY_SIZE(cfo); i++) {
		unsigned int before = aq_hits(8, cfo[i], 14.0, false), after = aq_hits(8, cfo[i], 14.0, true);

		zassert_equal(after, before, "cfo %.0f: %u with the flag off, %u as configured", cfo[i], before, after);
	}
	zassert_equal(aq_flags(8) & GFSK_D2_ACQ_RETIME, 0U);
	zassert_not_equal(aq_flags(16) & GFSK_D2_ACQ_RETIME, 0U);
}

/* The counters of the bursts: a good burst is no false start, and the samples from the frame end to the release add up. */
ZTEST(flrc_acq, test_burst_stats)
{
	struct gfsk_d2_stats st;

	zassert_true(aq_run(16, 0.0, 18.0, 0xacc0ULL, true));
	gfsk_d2_get_stats(&aq_rx.d2, &st);
	zassert_equal(st.bursts, 1U);
	zassert_equal(st.false_starts, 0U);
	zassert_equal(st.frame_ends, 1U, "a decoded frame ends its burst");
	zassert_true(st.tail_samples > 0U && st.tail_samples < TAIL * FS / RATE * 2U, "tail %u", st.tail_samples);
}

/* A short burst of noise starts the receiver and ends without a frame: only false starts are counted. */
ZTEST(flrc_acq, test_false_starts)
{
	static const size_t quiet = 3000, loud = 60;
	struct gfsk_d2_stats st;
	struct flrc_phy_cfg cfg = aq_cfg(16);

	test_rng_seed(0xfa15eULL);
	zassert_equal(flrc_phy_init(&aq_rx, &cfg, aq_mem, sizeof(aq_mem), aq_cb, NULL), 0);
	for (unsigned int round = 0; round < 3U; round++) {
		for (size_t m = 0; m < quiet + loud; m++) {
			double sigma = (m >= loud && m < quiet) ? 30.0 : (m < loud ? AMP : 30.0);

			aq_iq[2U * m] = (int16_t)lrint(sigma * test_rng_gauss());
			aq_iq[2U * m + 1U] = (int16_t)lrint(sigma * test_rng_gauss());
		}
		for (size_t off = 0; off < quiet + loud; off += 64U) {
			flrc_phy_feed(&aq_rx, &aq_iq[2U * off], MIN(64U, quiet + loud - off));
		}
	}
	gfsk_d2_get_stats(&aq_rx.d2, &st);
	zassert_true(st.bursts >= 1U, "no burst started");
	zassert_equal(st.frame_ends, 0U);
	zassert_true(st.false_starts >= 1U && st.false_starts <= st.bursts);
	zassert_true(st.false_samples > 0U);
}

/*
 * With the start of the burst cut off (the PA ramp, a late trigger) the acquisition estimates the
 * carrier offset from the marker and the first decisions of weak bits are wrong. The search takes a
 * few extra errors and the match is confirmed after the data aided fit, so the frames still sync.
 */
ZTEST(flrc_acq, test_sync_mask)
{
	for (unsigned int cut = 0; cut <= 36U; cut += 6U) {
		unsigned int got = 0, narrow = 0;

		aq_cut = cut;
		aq_narrow = true;
		for (unsigned int k = 0; k < NSEEDS; k++) {
			aq_lead_extra = k % 3U;
			(void)aq_run(16, -3400.0, 20.0, 0xacc0ULL + k, true);
			narrow += aq_rx.stats.frames;
		}
		aq_narrow = false;
		for (unsigned int k = 0; k < NSEEDS; k++) {
			aq_lead_extra = k % 3U;
			aq_mask = 0;
			aq_serr = 0;
			(void)aq_run(16, -3400.0, 20.0, 0xacc0ULL + k, true);
			got += aq_rx.stats.frames;
			zassert_equal(__builtin_popcountll(aq_mask), aq_serr,
				      "cut %u seed %u: mask %llx, errors %u", cut, k,
				      (unsigned long long)aq_mask, (unsigned int)aq_serr);
		}
		zassert_true(got >= NSEEDS - 2U, "cut %u: %u of %u synced", cut, got, NSEEDS);
		zassert_true(got >= narrow, "cut %u: %u synced, %u at the configured tolerance",
			     cut, got, narrow);
		if (cut == 30U) {
			zassert_true(got >= narrow + 3U,
				     "cut 30: %u synced, only %u at the configured tolerance", got,
				     narrow);
		}
	}
	aq_cut = 0;
	aq_lead_extra = 0;
}

/* A stream that breaks off (a gap of the burst gate) after the frame ended and before the burst's
 * release. */
ZTEST(flrc_acq, test_frame_end_counted_at_reset)
{
	struct gfsk_d2_stats before, after;

	(void)aq_run(16, 0.0, 20.0, 0xacc0ULL, true);
	aq_rx.d2.state = GFSK_D2_TRACK;
	aq_rx.d2.frame_ended = 1U;
	gfsk_d2_get_stats(&aq_rx.d2, &before);
	gfsk_d2_reset(&aq_rx.d2);
	gfsk_d2_get_stats(&aq_rx.d2, &after);
	zassert_equal(after.frame_ends, before.frame_ends + 1U);
	gfsk_d2_reset(&aq_rx.d2);
	gfsk_d2_get_stats(&aq_rx.d2, &before);
	zassert_equal(after.frame_ends, before.frame_ends, "counted twice");
}

/*
 * A frame whose sync word has more errors than the tolerance but fewer than the search takes is
 * rejected after the offset fit. The receiver must be as before it then (offset and lock undone):
 * the true frame right behind decodes, and the reject is counted.
 */
ZTEST(flrc_acq, test_decoy_rejected_then_true_frame)
{
	unsigned int rejected = 0, good = 0;

	for (unsigned int errors = 4; errors <= 7U; errors++) {
		aq_decoy = errors;
		for (unsigned int k = 0; k < 20U; k++) {
			(void)aq_run(32, 1500.0 * (double)k - 15000.0, 20.0, 0xdec0ULL + k, true);
			rejected += aq_rx.stats.sync_rejected;
			good += aq_ok;
		}
	}
	aq_decoy = 0;
	printk("ACQ decoy: %u rejected, %u of 80 true frames decoded\n", rejected, good);
	zassert_true(rejected >= 10U, "only %u decoys rejected", rejected);
	zassert_true(good >= 76U, "%u of 80 true frames decoded", good);
}

/* A rejected match leaves the offset and its lock as they were: the fit that confirmed nothing is
 * undone. */
ZTEST(flrc_acq, test_rejected_match_undoes_cfo_fit)
{
	unsigned int rejected = 0, kept = 0;

	aq_decoy = 6;
	aq_decoy_only = true;
	for (unsigned int k = 0; k < 20U; k++) {
		(void)aq_run(32, 1500.0 * (double)k - 15000.0, 20.0, 0xdec0ULL + k, true);
		if (aq_rx.stats.sync_rejected != 0U) {
			rejected++;
			kept += gfsk_d2_cfo_locked(&aq_rx.d2) ? 0U : 1U;
		}
	}
	aq_decoy = 0;
	aq_decoy_only = false;
	zassert_true(rejected >= 10U, "only %u decoys rejected", rejected);
	zassert_equal(kept, rejected, "%u of %u rejects left the offset locked", rejected - kept,
		      rejected);
}
