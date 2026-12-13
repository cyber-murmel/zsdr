/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of lib/flrc/flrc_fec.c (flrc_fec.h): the encoder against the SX1280's recorded frames,
 * the puncture patterns, the decoder on the recordings, a round trip and a noise sweep.
 */

#include <string.h>
#include <zephyr/ztest.h>

#include <zsdr/flrc_fec.h>

#include "fec_vectors.h"

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

static uint8_t buf[FLRC_FEC_MAX_CODED];
static uint8_t info[FLRC_FEC_MAX_INFO];
static uint8_t dec[FLRC_FEC_MAX_INFO];
static uint64_t scratch[FLRC_FEC_SCRATCH_WORDS];

static unsigned int bit_at(const uint8_t *packed, unsigned int i)
{
	return (packed[i >> 3] >> (7U - (i & 7U))) & 1U;
}

static void unpack(const uint8_t *packed, unsigned int n, uint8_t *out)
{
	for (unsigned int i = 0; i < n; i++) {
		out[i] = (uint8_t)bit_at(packed, i);
	}
}

static uint32_t rng_state = 1;

static unsigned int rnd(void)
{
	rng_state = rng_state * 1664525U + 1013904223U;
	return rng_state >> 16;
}

ZTEST_SUITE(flrc_fec, NULL, NULL, NULL, NULL, NULL);

ZTEST(flrc_fec, test_coded_lengths)
{
	zassert_equal(flrc_fec_coded_bits(48, FLRC_FEC_1_2), 108);
	zassert_equal(flrc_fec_coded_bits(48, FLRC_FEC_3_4), 72);
	zassert_equal(flrc_fec_coded_bits(16 + 8 * 117 + 16, FLRC_FEC_1_2),
		      2U * (16 + 8 * 117 + 16 + 6));
	zassert_equal(flrc_fec_coded_bits(60, FLRC_FEC_3_4), 88); /* 132 mother bits, 22 periods */
}

ZTEST(flrc_fec, test_impulse_span)
{
	static const uint8_t ONES[] = {0, 1, 3, 4, 5, 6, 7, 10, 12, 13};
	unsigned int n_ones = 0;

	memset(buf, 0, sizeof(buf));
	buf[47] = 1;
	zassert_equal(flrc_fec_encode(buf, 48, sizeof(buf), FLRC_FEC_1_2), 108U);
	for (unsigned int i = 0; i < 108U; i++) {
		n_ones += buf[i];
	}
	zassert_equal(n_ones, ARRAY_LEN(ONES));
	for (unsigned int k = 0; k < ARRAY_LEN(ONES); k++) {
		zassert_equal(buf[94U + ONES[k]], 1U, "the last bit's span runs to the tail");
	}
}

ZTEST(flrc_fec, test_small_buffer)
{
	memset(buf, 0, sizeof(buf));
	zassert_equal(flrc_fec_encode(buf, 48, 107, FLRC_FEC_1_2), 0U);
	zassert_equal(flrc_fec_encode(buf, 48, 108, FLRC_FEC_1_2), 108U);
}

/* The bare code against what the SX1280 sent. With a CRC the radio inverts g1 of the first CRC
 * input when it is 1 (doc/apps/flrc-internals.md, modelled by flrc_phy_data_bits()): the only bit
 * that may differ is that one (one recorded 3/4 frame shows no flip). */
ZTEST(flrc_fec, test_encoder_matches_recordings)
{
	for (unsigned int v = 0; v < ARRAY_LEN(FEC_VECS); v++) {
		const struct fec_vec *f = &FEC_VECS[v];
		const enum flrc_fec_rate rate = f->rate_34 ? FLRC_FEC_3_4 : FLRC_FEC_1_2;
		const long flip = f->crc_start != 0U && bit_at(f->info, f->crc_start) != 0U
					  ? flrc_fec_pos(2U * f->crc_start, rate)
					  : -1L;

		unpack(f->info, f->n_info, buf);
		zassert_equal(flrc_fec_encode(buf, f->n_info, sizeof(buf), rate), f->n_coded,
			      "vector %u", v);
		for (unsigned int i = 0; i < f->n_coded; i++) {
			zassert_true(buf[i] == bit_at(f->coded, i) || (long)i == flip,
				     "vector %u: bit %u differs", v, i);
		}
	}
}

ZTEST(flrc_fec, test_decoder_recovers_recordings)
{
	for (unsigned int v = 0; v < ARRAY_LEN(FEC_VECS); v++) {
		const struct fec_vec *f = &FEC_VECS[v];
		unsigned int metric;

		unpack(f->info, f->n_info, info);
		unpack(f->coded, f->n_coded, buf);
		metric = flrc_fec_decode(buf, f->n_coded, f->n_info,
					 f->rate_34 ? FLRC_FEC_3_4 : FLRC_FEC_1_2, scratch, dec);
		zassert_mem_equal(dec, info, f->n_info, "vector %u", v);
		zassert_true(metric <= (f->crc_start != 0U ? 1U : 0U), "vector %u: metric %u", v, metric);
	}
}

/* Random data of several lengths, both rates: encode, decode clean; then flip isolated bits. */
ZTEST(flrc_fec, test_round_trip_and_noise)
{
	static const unsigned int LENS[] = {48, 64, 200, 936, FLRC_FEC_MAX_INFO};

	for (unsigned int rate = 0; rate < 2U; rate++) {
		for (unsigned int l = 0; l < ARRAY_LEN(LENS); l++) {
			unsigned int n = LENS[l], nc;

			for (unsigned int i = 0; i < n; i++) {
				info[i] = (uint8_t)(rnd() & 1U);
			}
			memcpy(buf, info, n);
			nc = (unsigned int)flrc_fec_encode(buf, n, sizeof(buf),
							   (enum flrc_fec_rate)rate);
			zassert_equal(nc, flrc_fec_coded_bits(n, (enum flrc_fec_rate)rate));
			zassert_equal(
				flrc_fec_decode(buf, nc, n, (enum flrc_fec_rate)rate, scratch, dec),
				0U);
			zassert_mem_equal(dec, info, n);
			buf[7] ^= 1U;
			buf[nc / 2U] ^= 1U;
			zassert_equal(
				flrc_fec_decode(buf, nc, n, (enum flrc_fec_rate)rate, scratch, dec),
				2U);
			zassert_mem_equal(dec, info, n, "rate %u, %u bits", rate, n);
		}
	}
}

/* A flip among the first coded bits costs exactly one: no state but the start state is a valid
 * origin (the unreachable states must not look cheaper than the real path). */
ZTEST(flrc_fec, test_flip_at_the_start)
{
	enum { N = 48 };

	for (unsigned int rate = 0; rate < 2U; rate++) {
		for (unsigned int trial = 0; trial < 40U; trial++) {
			unsigned int nc;

			for (unsigned int i = 0; i < N; i++) {
				info[i] = (uint8_t)(rnd() & 1U);
			}
			for (unsigned int flip = 0; flip < 12U; flip++) {
				memcpy(buf, info, N);
				nc = (unsigned int)flrc_fec_encode(buf, N, sizeof(buf),
								   (enum flrc_fec_rate)rate);
				buf[flip] ^= 1U;
				zassert_equal(flrc_fec_decode(buf, nc, N, (enum flrc_fec_rate)rate,
							      scratch, dec),
					      1U, "rate %u trial %u flip %u", rate, trial, flip);
				zassert_mem_equal(dec, info, N, "rate %u trial %u flip %u", rate,
						  trial, flip);
			}
		}
	}
}

/*
 * A plain Viterbi decoder that shares nothing with the library's: every state and both inputs per
 * step straight from the generator polynomials, the same cost and tie rule (the odd predecessor
 * wins only when strictly cheaper). The reference of test_matches_reference.
 */
#define REF_INF 0x4000

static uint8_t ref_from[FLRC_FEC_MAX_INFO + FLRC_FEC_TAIL][64];

static unsigned int ref_parity(unsigned int word)
{
	unsigned int ones = 0;

	for (; word != 0U; word >>= 1) {
		ones += word & 1U;
	}
	return ones & 1U;
}

static unsigned int ref_cost(const uint8_t *coded, size_t n_coded, size_t mother_idx,
			     enum flrc_fec_rate rate, unsigned int bit)
{
	long pos = flrc_fec_pos(mother_idx, rate);

	if (pos < 0 || (size_t)pos >= n_coded || coded[pos] > 1U) {
		return 0U;
	}
	return coded[pos] != bit ? 1U : 0U;
}

static unsigned int ref_decode(const uint8_t *coded, size_t n_coded, size_t n_info,
			       enum flrc_fec_rate rate, uint8_t *out)
{
	const size_t steps = n_info + FLRC_FEC_TAIL;
	int metric[64], next[64];

	for (unsigned int s = 0; s < 64U; s++) {
		metric[s] = s == 0U ? 0 : REF_INF;
	}
	for (size_t t = 0; t < steps; t++) {
		for (unsigned int n = 0; n < 64U; n++) {
			int best = 0;

			for (unsigned int x = 0; x < 2U; x++) {
				const unsigned int pred = ((n & 31U) << 1) | x;
				const unsigned int reg = ((n >> 5) << 6) | pred;
				const unsigned int g1 = ref_parity(reg & 0133U);
				const unsigned int g2 = ref_parity(reg & 0171U);
				const int via = metric[pred] +
						(int)ref_cost(coded, n_coded, 2U * t, rate, g1) +
						(int)ref_cost(coded, n_coded, 2U * t + 1U, rate, g2);

				if (x == 0U || via < best) {
					best = via;
					ref_from[t][n] = (uint8_t)x;
				}
			}
			next[n] = best;
		}
		memcpy(metric, next, sizeof(metric));
	}
	for (size_t t = steps, s = 0; t-- > 0;) {
		if (t < n_info) {
			out[t] = (uint8_t)(s >> 5);
		}
		s = ((s & 31U) << 1) | ref_from[t][s];
	}
	return (unsigned int)metric[0];
}

/* Long random frames, flips and erasures at both rates: the decoder (its trellis twin) and the
 * reference agree on the metric and every decoded bit. */
ZTEST(flrc_fec, test_matches_reference)
{
	static uint8_t ref_info[FLRC_FEC_MAX_INFO];

	for (unsigned int rate = 0; rate < 2U; rate++) {
		for (unsigned int trial = 0; trial < 12U; trial++) {
			const unsigned int n = trial < 2U ? FLRC_FEC_MAX_INFO : 40U + rnd() % 1000U;
			unsigned int nc;

			for (unsigned int i = 0; i < n; i++) {
				info[i] = (uint8_t)(rnd() & 1U);
			}
			memcpy(buf, info, n);
			nc = (unsigned int)flrc_fec_encode(buf, n, sizeof(buf),
							   (enum flrc_fec_rate)rate);
			for (unsigned int k = 0; k < nc / 12U; k++) {
				buf[rnd() % nc] ^= 1U;
			}
			for (unsigned int k = 0; k < nc / 20U; k++) {
				buf[rnd() % nc] = FLRC_FEC_ERASED;
			}
			zassert_equal(flrc_fec_decode(buf, nc, n, (enum flrc_fec_rate)rate,
						      scratch, dec),
				      ref_decode(buf, nc, n, (enum flrc_fec_rate)rate, ref_info),
				      "rate %u trial %u: metric", rate, trial);
			zassert_mem_equal(dec, ref_info, n, "rate %u trial %u: bits", rate, trial);
		}
	}
}

/* Erased bits (a frame cut short, or soft decisions that are not known) cost nothing. */
ZTEST(flrc_fec, test_erasures)
{
	unsigned int n = 100, nc;

	for (unsigned int i = 0; i < n; i++) {
		info[i] = (uint8_t)(rnd() & 1U);
	}
	memcpy(buf, info, n);
	nc = (unsigned int)flrc_fec_encode(buf, n, sizeof(buf), FLRC_FEC_1_2);
	for (unsigned int i = 20; i < nc; i += 9) {
		buf[i] = FLRC_FEC_ERASED;
	}
	zassert_equal(flrc_fec_decode(buf, nc, n, FLRC_FEC_1_2, scratch, dec), 0U);
	zassert_mem_equal(dec, info, n);
}

/* Bit error rate sweep on hard bits: at 1 percent on the coded bits the decoder gets most frames
 * through; the rate 3/4 code is weaker than 1/2 (the numbers are a regression guard, from the first
 * run). */
ZTEST(flrc_fec, test_noise_sweep)
{
	static const unsigned int PER_MILLE[] = {5, 10, 20};
	unsigned int n = 16 + 8 * 20 + 16;

	for (unsigned int rate = 0; rate < 2U; rate++) {
		for (unsigned int s = 0; s < ARRAY_LEN(PER_MILLE); s++) {
			unsigned int bad = 0, nc = 0;

			for (unsigned int frame = 0; frame < 200U; frame++) {
				for (unsigned int i = 0; i < n; i++) {
					info[i] = (uint8_t)(rnd() & 1U);
				}
				memcpy(buf, info, n);
				nc = (unsigned int)flrc_fec_encode(buf, n, sizeof(buf),
								   (enum flrc_fec_rate)rate);
				for (unsigned int i = 0; i < nc; i++) {
					buf[i] ^= (rnd() % 1000U) < PER_MILLE[s];
				}
				flrc_fec_decode(buf, nc, n, (enum flrc_fec_rate)rate, scratch, dec);
				bad += memcmp(dec, info, n) != 0;
			}
			printk("rate %u, %u.%u%% bit errors: %u of 200 frames wrong\n",
			       rate ? 34U : 12U, PER_MILLE[s] / 10U, PER_MILLE[s] % 10U, bad);
			if (s == 0U) {
				zassert_true(bad <= 6U, "rate %u at 0.5%%: %u wrong", rate, bad);
			}
		}
	}
}
