/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of the sync word correlator (lib/gfsk/gfsk_sync.c): exact and noisy matches over the
 * pattern lengths, the tolerance, the false hit rate, three slots, adjacent hits, soft values.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/ztest.h>

#include <test_rng.h>

#include <zsdr/gfsk_sync.h>

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

static struct gfsk_sync sy;
static uint8_t stream[4096];

static void before_each(void *fixture)
{
	ARG_UNUSED(fixture);
	test_rng_seed(0x9e3779b97f4a7c15ULL);
	gfsk_sync_init(&sy);
}

ZTEST_SUITE(gfsk_sync, NULL, NULL, before_each, NULL, NULL);

static uint64_t rand64(void)
{
	return ((uint64_t)test_rng_u32() << 32) | test_rng_u32();
}

/* Hard symbols of @p stream[0..n), collecting the matches; returns their count. */
static unsigned int run_stream(size_t n, struct gfsk_sync_match *out, unsigned int cap)
{
	unsigned int found = 0;
	struct gfsk_sync_match m;

	for (size_t k = 0; k < n; k++) {
		struct gfsk_sym sym = {.t = (uint32_t)(4U * k), .bit = stream[k]};

		(void)gfsk_sync_push(&sy, &sym);
		while (gfsk_sync_take(&sy, &m)) {
			if (found < cap) {
				out[found++] = m;
			}
		}
	}
	(void)gfsk_sync_flush(&sy);
	while (gfsk_sync_take(&sy, &m)) {
		if (found < cap) {
			out[found++] = m;
		}
	}
	return found;
}

static void put_pattern(size_t at, uint64_t pat, unsigned int len)
{
	for (unsigned int i = 0; i < len; i++) {
		stream[at + i] = (uint8_t)((pat >> i) & 1U);
	}
}

/* 0 to max_err injected errors, at every length: found, with the right place and error count. */
ZTEST(gfsk_sync, test_errors_and_lengths)
{
	static const unsigned int lens[] = {8, 16, 21, 32, 40, 53, 63, 64};

	for (unsigned int l = 0; l < ARRAY_LEN(lens); l++) {
		unsigned int len = lens[l], max_err = len >= 32U ? 5U : 0U;

		for (unsigned int errs = 0; errs <= max_err + 1U; errs++) {
			for (unsigned int rep = 0; rep < 10U; rep++) {
				struct gfsk_sync_match m[16];
				uint64_t pat = rand64();
				size_t at = 40U + (test_rng_u32() % 50U);
				unsigned int n, flipped = 0;

				gfsk_sync_init(&sy);
				zassert_equal(gfsk_sync_set(&sy, 1, pat, len, max_err), 0);
				for (size_t k = 0; k < 200U; k++) {
					stream[k] = (uint8_t)(test_rng_u32() >> 31);
				}
				put_pattern(at, pat, len);
				while (flipped < errs) {
					size_t pos = at + test_rng_u32() % len;
					uint8_t want = (uint8_t)((pat >> (pos - at)) & 1U);

					if (stream[pos] == want) {
						stream[pos] ^= 1U;
						flipped++;
					}
				}
				n = run_stream(200, m, ARRAY_LEN(m));
				if (errs <= max_err) {
					unsigned int w = 0;

					zassert_true(n >= 1U, "len %u errs %u: no match", len, errs);
					/* A short pattern also hits in the random bits: find the planted one. */
					while (w + 1U < n && m[w].bit_pos != (uint64_t)at) {
						w++;
					}
					zassert_equal(m[w].slot, 1U);
					zassert_equal(m[w].bit_pos, (uint64_t)at, "len %u errs %u: at %u",
						      len, errs, (unsigned int)m[w].bit_pos);
					zassert_equal(m[w].errors, errs);
					zassert_equal(m[w].t_end, (uint32_t)(4U * (at + len - 1U)));
					zassert_true(errs != 0U || m[w].score == GFSK_SYNC_SCORE_ONE);
					zassert_true(m[w].score > 0);
				} else if (len >= 32U) {
					zassert_equal(n, 0U, "len %u errs %u: found", len, errs);
				}
			}
		}
	}
}

/* The score falls with each error and rises with the confidence of the right symbols. */
ZTEST(gfsk_sync, test_score)
{
	uint64_t pat = 0x5a3c96e1ULL;
	struct gfsk_sync_match m, m1;
	bool got = false, got1 = false;

	gfsk_sync_init(&sy);
	zassert_equal(gfsk_sync_set(&sy, 0, pat, 32, 4), 0);
	for (unsigned int k = 0; k < 40U; k++) {
		uint8_t bit = k < 32U ? (uint8_t)((pat >> k) & 1U) : 0U;

		(void)gfsk_sync_push_soft(&sy, bit, bit != 0U ? 100 : -100, 0);
		got = gfsk_sync_take(&sy, &m) || got;
	}
	(void)gfsk_sync_flush(&sy);
	got = gfsk_sync_take(&sy, &m) || got;
	zassert_true(got);
	zassert_equal(m.score, GFSK_SYNC_SCORE_ONE);

	/* One symbol wrong but weak: a better score than one wrong and sure. */
	gfsk_sync_reset(&sy);
	for (unsigned int k = 0; k < 40U; k++) {
		uint8_t bit = k < 32U ? (uint8_t)((pat >> k) & 1U) : 0U;
		int16_t soft = bit != 0U ? 100 : -100;

		if (k == 7U) {
			bit ^= 1U;
			soft = bit != 0U ? 10 : -10;
		}
		(void)gfsk_sync_push_soft(&sy, bit, soft, 0);
		got1 = gfsk_sync_take(&sy, &m1) || got1;
	}
	(void)gfsk_sync_flush(&sy);
	got1 = gfsk_sync_take(&sy, &m1) || got1;
	zassert_true(got1);
	zassert_equal(m1.errors, 1U);
	zassert_true(m1.score < m.score && m1.score > 12000, "score %d", (int)m1.score);
}

/* Random bits: the rate of hits is that of the binomial tail. */
ZTEST(gfsk_sync, test_false_hits)
{
	struct gfsk_sync_match m;
	unsigned int hits32 = 0, hits53 = 0;
	uint64_t pat32 = 0x8a5c3d19ULL, pat53 = 0x1555aa55c3c3c3ULL & ((1ULL << 53) - 1U);

	/* 32 bits, 3 errors: (1 + 32 + 496 + 4960) / 2^32 per position, 1.3 in a million. */
	zassert_equal(gfsk_sync_set(&sy, 0, pat32, 32, 3), 0);
	zassert_equal(gfsk_sync_set(&sy, 2, pat53, 53, 5), 0);
	for (unsigned int k = 0; k < 1000000U; k++) {
		(void)gfsk_sync_push_soft(&sy, (uint8_t)(test_rng_u32() >> 31), 100, 0);
		while (gfsk_sync_take(&sy, &m)) {
			if (m.slot == 0U) {
				hits32++;
			} else {
				hits53++;
			}
		}
	}
	zassert_true(hits32 <= 12U, "32 bit slot: %u hits in a million bits", hits32);
	zassert_equal(hits53, 0U, "53 bit slot: %u hits", hits53);
}

/* Three slots with their own tolerances; each is found where it is, the others do not fire. */
ZTEST(gfsk_sync, test_three_slots)
{
	static const unsigned int lens[3] = {32, 53, 24};
	static const unsigned int tol[3] = {2, 4, 1};
	uint64_t pats[3];
	struct gfsk_sync_match m[8];

	for (unsigned int j = 0; j < 3U; j++) {
		pats[j] = rand64() & ((1ULL << lens[j]) - 1U);
		zassert_equal(gfsk_sync_set(&sy, j, pats[j], lens[j], tol[j]), 0);
	}
	for (unsigned int j = 0; j < 3U; j++) {
		unsigned int n;
		size_t at = 60U + 17U * j;

		gfsk_sync_reset(&sy);
		for (size_t k = 0; k < 300U; k++) {
			stream[k] = (uint8_t)(test_rng_u32() >> 31);
		}
		put_pattern(at, pats[j], lens[j]);
		/* tol[j] errors, the largest the slot takes. */
		for (unsigned int e = 0; e < tol[j]; e++) {
			stream[at + 3U * e] ^= 1U;
		}
		n = run_stream(300, m, ARRAY_LEN(m));
		zassert_equal(n, 1U, "slot %u: %u matches", j, n);
		zassert_equal(m[0].slot, j);
		zassert_equal(m[0].bit_pos, (uint64_t)at);
		zassert_equal(m[0].errors, tol[j]);
	}
	/* Both slot 0 and 1 in one stream, in order. */
	gfsk_sync_reset(&sy);
	for (size_t k = 0; k < 300U; k++) {
		stream[k] = (uint8_t)(test_rng_u32() >> 31);
	}
	put_pattern(30, pats[1], lens[1]);
	put_pattern(150, pats[0], lens[0]);
	zassert_equal(run_stream(300, m, ARRAY_LEN(m)), 2U);
	zassert_equal(m[0].slot, 1U);
	zassert_equal(m[1].slot, 0U);
	/* A cleared slot is silent. */
	gfsk_sync_clear(&sy, 1);
	gfsk_sync_reset(&sy);
	zassert_equal(run_stream(300, m, ARRAY_LEN(m)), 1U);
	zassert_equal(m[0].slot, 0U);
}

/* A run of adjacent hits yields one match: the best (fewest errors, then the highest score). */
ZTEST(gfsk_sync, test_adjacent_hits)
{
	struct gfsk_sync_match m, last = {0};
	unsigned int n = 0;

	/* 16 ones; the stream is 20 zeros, 17 ones (idx 20 to 36) with a sure zero at 28, zeros: the starts
	 * 19 to 22 hit (2, 1, 1, 2 errors), and of the two with one error the one without the weak edge
	 * symbol at 20 has the larger share of agreeing weight. */
	zassert_equal(gfsk_sync_set(&sy, 0, 0xffffULL, 16, 2), 0);
	for (unsigned int k = 0; k < 60U; k++) {
		uint8_t bit = k >= 20U && k <= 36U && k != 28U;
		/* Symbol 20 is weak: the window from 21 correlates better than the one from 20. */
		int16_t soft = bit != 0U ? (k == 20U ? 10 : 100) : -100;

		(void)gfsk_sync_push_soft(&sy, bit, soft, k);
		while (gfsk_sync_take(&sy, &m)) {
			n++;
			last = m;
		}
	}
	zassert_equal(n, 1U, "%u matches", n);
	zassert_equal(last.errors, 1U);
	zassert_equal(last.bit_pos, 21ULL);
	zassert_equal(last.t_end, 36U);
}

ZTEST(gfsk_sync, test_msb_pattern_and_limits)
{
	/* The SX1280 sends the sync word most significant bit first. */
	static const uint8_t word[] = {0xc1, 0x94, 0xc1};
	uint64_t pat = gfsk_sync_pattern_msb(word, 3);
	struct gfsk_sync_match m[2];

	zassert_equal(pat & 0xffU, 0x83U, "first byte sent as 1 1 0 0 0 0 0 1: bit 0 first");
	zassert_equal(gfsk_sync_set(&sy, 0, pat, 24, 0), 0);
	put_pattern(10, pat, 24);
	for (unsigned int k = 0; k < 10U; k++) {
		stream[k] = (uint8_t)(k & 1U);
	}
	for (unsigned int k = 34; k < 60U; k++) {
		stream[k] = (uint8_t)((k >> 1) & 1U);
	}
	zassert_equal(run_stream(60, m, 2), 1U);
	zassert_equal(m[0].bit_pos, 10ULL);
	zassert_not_equal(gfsk_sync_set(&sy, 3, pat, 24, 0), 0);
	zassert_not_equal(gfsk_sync_set(&sy, 0, pat, 7, 0), 0);
	zassert_not_equal(gfsk_sync_set(&sy, 0, pat, 65, 0), 0);
	zassert_not_equal(gfsk_sync_set(&sy, 0, pat, 24, 13), 0);
}

/* Runs are kept per slot: a hit of another slot right after one's neither ends nor extends it. */
ZTEST(gfsk_sync, test_runs_are_per_slot)
{
	struct gfsk_sync_match m[4];
	unsigned int n;

	/* Slot 0: eight 1s. Slot 1: seven 1s and a 0 (bit 0 first). */
	zassert_equal(gfsk_sync_set(&sy, 0, 0xFFULL, 8, 0), 0);
	zassert_equal(gfsk_sync_set(&sy, 1, 0x7FULL, 8, 0), 0);
	memset(stream, 0, sizeof(stream));
	memset(stream + 10, 1, 8);
	n = run_stream(40, m, 4);
	zassert_equal(n, 2U, "%u matches", n);
	zassert_equal(m[0].slot, 0);
	zassert_equal(m[1].slot, 1);
	zassert_equal(m[0].bit_pos, 10U);
	zassert_equal(m[1].bit_pos, 11U);
}

/* A run longer than GFSK_SYNC_RUN is reported once, at its cap, not again for its rest. */
ZTEST(gfsk_sync, test_long_run_reports_once)
{
	struct gfsk_sync_match m[4];
	unsigned int n;

	zassert_equal(gfsk_sync_set(&sy, 0, 0xFFULL, 8, 0), 0);
	memset(stream, 1, 400);
	memset(stream + 400, 0, 100);
	n = run_stream(500, m, 4);
	zassert_equal(n, 1U, "%u matches", n);
	zassert_equal(m[0].errors, 0);
	/* Again after a gap, it reports afresh. */
	memset(stream + 450, 1, 20);
	gfsk_sync_reset(&sy);
	n = run_stream(500, m, 4);
	zassert_equal(n, 2U, "%u matches", n);
}

/* Two slots finishing at the same symbol both come out, the second by take(). */
ZTEST(gfsk_sync, test_simultaneous_finish)
{
	struct gfsk_sync_match m[4];
	unsigned int n;

	zassert_equal(gfsk_sync_set(&sy, 0, 0xA5A5ULL, 16, 2), 0);
	zassert_equal(gfsk_sync_set(&sy, 2, 0xA5A5ULL, 16, 0), 0);
	memset(stream, 0, sizeof(stream));
	put_pattern(30, 0xA5A5ULL, 16);
	n = run_stream(80, m, 4);
	zassert_equal(n, 2U, "%u matches", n);
	zassert_not_equal(m[0].slot, m[1].slot);
}

/* FLRC style: slot 0 has preamble and sync word (53 bits, 5 errors), slot 1 the sync word alone (32 bits, 2). */
ZTEST(gfsk_sync, test_preamble_and_word_slots)
{
	const uint64_t word = 0x8E89BED6ULL;
	const uint64_t full = word << 21 | 0x155555ULL; /* 21 alternating bits (bit 0 first), then the word */
	struct gfsk_sync_match m[4];
	unsigned int n;

	zassert_equal(gfsk_sync_set(&sy, 0, full, 53, 5), 0);
	zassert_equal(gfsk_sync_set(&sy, 1, word, 32, 2), 0);
	memset(stream, 0, sizeof(stream));
	put_pattern(40, full, 53);
	n = run_stream(140, m, 4);
	zassert_equal(n, 2U, "%u matches", n);
	zassert_not_equal(m[0].slot, m[1].slot);
	for (unsigned int j = 0; j < n; j++) {
		zassert_equal(m[j].errors, 0U);
		zassert_equal(m[j].bit_pos, m[j].slot == 0U ? 40ULL : 61ULL);
	}
	zassert_equal(sy.dropped, 0U);
}

/* Matches stay queued across pushes until taken; an overflow is counted. */
ZTEST(gfsk_sync, test_queue_keeps_and_counts_drops)
{
	struct gfsk_sync_match m;
	unsigned int queued = 0, total = 0;

	zassert_equal(gfsk_sync_set(&sy, 0, 0xA5A5ULL, 16, 0), 0);
	memset(stream, 0, sizeof(stream));
	for (unsigned int r = 0; r < 12U; r++) {
		put_pattern(20U * r + 4U, 0xA5A5ULL, 16);
	}
	for (unsigned int k = 0; k < 20U * 12U + 20U; k++) {
		struct gfsk_sym sym = {.t = k, .bit = stream[k]};

		queued = gfsk_sync_push(&sy, &sym);
	}
	zassert_equal(queued, GFSK_SYNC_QUEUE);
	zassert_true(sy.dropped >= 3U, "%u dropped", (unsigned int)sy.dropped);
	while (gfsk_sync_take(&sy, &m)) {
		total++;
	}
	zassert_equal(total, GFSK_SYNC_QUEUE);
	zassert_equal(total + sy.dropped, 12U);
}
