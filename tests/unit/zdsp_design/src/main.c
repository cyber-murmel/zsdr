/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of lib/dsp/design (include/zdsp/design.h) on native_sim: every table the module makes
 * equals, bit for bit, what the code of its callers made before it moved there (golden.h, recorded
 * from commit 82f336b3). Floats are compared as bit patterns, tables by length, CRC-32 and the first
 * and last value. Also: the module reproduces the fixed 802.15.4 receive taps.
 */

#include <stdlib.h>
#include <string.h>

#include <zephyr/ztest.h>
#include <zephyr/sys/crc.h>

#include <zdsp/design.h>
#include <zdsp/rs.h>
#include <ieee154_dsp.h>

#include "golden.h"

#define TABLE_MAX 4096U

/* The table fields of a record, as a struct gold. */
#define GOLD_OF(record) ((struct gold){.n = (record)->n, .crc = (record)->crc, \
				       .first = (record)->first, .last = (record)->last})

static uint64_t bits_of_float(float value)
{
	uint32_t bits;

	memcpy(&bits, &value, sizeof(bits));
	return bits;
}

static uint64_t bits_of_double(double value)
{
	uint64_t bits;

	memcpy(&bits, &value, sizeof(bits));
	return bits;
}

static void check_floats(const float *table, uint32_t count, const struct gold *want,
			 const char *what)
{
	zassert_equal(count, want->n, "%s: count", what);
	zassert_equal(crc32_ieee((const uint8_t *)table, count * sizeof(float)), want->crc,
		      "%s: crc", what);
	zassert_equal(bits_of_float(table[0]), want->first, "%s: first", what);
	zassert_equal(bits_of_float(table[count - 1U]), want->last, "%s: last", what);
}

static void check_doubles(const double *table, uint32_t count, const struct gold *want,
			  const char *what)
{
	zassert_equal(count, want->n, "%s: count", what);
	zassert_equal(crc32_ieee((const uint8_t *)table, count * sizeof(double)), want->crc,
		      "%s: crc", what);
	zassert_equal(bits_of_double(table[0]), want->first, "%s: first", what);
	zassert_equal(bits_of_double(table[count - 1U]), want->last, "%s: last", what);
}

static void check_q15(const int16_t *table, uint32_t count, const struct gold *want,
		      const char *what)
{
	zassert_equal(count, want->n, "%s: count", what);
	zassert_equal(crc32_ieee((const uint8_t *)table, count * sizeof(int16_t)), want->crc,
		      "%s: crc", what);
	zassert_equal((uint64_t)(uint16_t)table[0], want->first, "%s: first", what);
	zassert_equal((uint64_t)(uint16_t)table[count - 1U], want->last, "%s: last", what);
}

ZTEST(zdsp_design, test_window_matches_the_recording)
{
	static float table[TABLE_MAX];

	for (size_t row = 0; row < ARRAY_SIZE(gold_window); row++) {
		const struct gold_prim *want = &gold_window[row];

		for (uint32_t index = 0; index <= want->span; index++) {
			table[index] = zdsp_window((enum zdsp_window)want->kind, index, want->span);
		}
		check_floats(table, want->span + 1U, &GOLD_OF(want), "window");
	}
}

ZTEST(zdsp_design, test_sinc_and_kaiser_primitives_match_the_recording)
{
	static float table_f[TABLE_MAX];
	static double table_d[TABLE_MAX];
	uint32_t count = 0;

	for (int step = -512; step <= 512; step++) {
		table_f[count] = zdsp_sincf((float)step / 64.0f);
		table_d[count++] = zdsp_sinc((double)step / 64.0);
	}
	check_floats(table_f, count, &gold_sincf, "sincf");
	check_doubles(table_d, count, &gold_sinc, "sinc");

	for (count = 0; count <= 120U; count++) {
		table_f[count] = zdsp_bessel_i0f((float)count / 4.0f);
	}
	check_floats(table_f, count, &gold_bessel_i0f, "bessel_i0f");
	for (count = 0; count <= 120U; count++) {
		table_f[count] = zdsp_kaiser_beta((float)count);
	}
	check_floats(table_f, count, &gold_kaiser_beta, "kaiser_beta");
}

ZTEST(zdsp_design, test_proto_matches_the_recording)
{
	static float table[TABLE_MAX];

	for (size_t row = 0; row < ARRAY_SIZE(gold_pfb); row++) {
		const struct gold_pfb *want = &gold_pfb[row];

		zdsp_design_pfb_proto(table, want->channels, want->taps_per_branch, want->stop_db,
				  want->gain);
		check_floats(table, want->channels * want->taps_per_branch,
			     &GOLD_OF(want), "proto");
	}
}

ZTEST(zdsp_design, test_ring_kaiser_tap_matches_the_recording)
{
	static float table[TABLE_MAX];

	for (size_t row = 0; row < ARRAY_SIZE(gold_ring); row++) {
		const struct gold_ring *want = &gold_ring[row];
		const float cutoff = 0.5f / (float)want->decimation;

		for (uint32_t index = 0; index < want->taps; index++) {
			table[index] = zdsp_design_kaiser_tap(index, want->taps, cutoff, 5.65f);
		}
		check_floats(table, want->taps, &GOLD_OF(want), "ring");
	}
}

ZTEST(zdsp_design, test_kaiser_lowpass_q_matches_the_recording)
{
	static int16_t taps[TABLE_MAX];
	static float scratch[TABLE_MAX];

	for (size_t row = 0; row < ARRAY_SIZE(gold_chancap); row++) {
		const struct gold_chancap *want = &gold_chancap[row];

		zdsp_design_kaiser_lowpass_q(taps, scratch, want->taps, want->cutoff,
					     zdsp_kaiser_beta(want->atten_db), 14U);
		check_q15(taps, want->taps, &GOLD_OF(want), "chancap");
	}
}

ZTEST(zdsp_design, test_interp_q15_matches_the_recording)
{
	int16_t coef[8][8];
	double scratch[64];

	for (size_t row = 0; row < ARRAY_SIZE(gold_paced); row++) {
		const struct gold_paced *want = &gold_paced[row];

		memset(coef, 0, sizeof(coef));
		zdsp_design_interp_q15(&coef[0][0], 8U, want->interp, 8U, ZDSP_WIN_BLACKMAN,
				       scratch);
		zassert_mem_equal(coef, want->coef, want->interp * 8U * sizeof(int16_t),
				  "interp %u", want->interp);
	}
}

ZTEST(zdsp_design, test_rs_taps_match_the_recording)
{
	static int16_t taps[TABLE_MAX * 4U];

	for (size_t row = 0; row < ARRAY_SIZE(gold_rs); row++) {
		const struct gold_rs *want = &gold_rs[row];

		zdsp_rs_taps_init(taps, want->spc, want->nt, want->stride, want->phases, want->hw,
				  want->cutoff, want->off);
		check_q15(taps, (want->phases + 1U) * want->stride, &GOLD_OF(want),
			  "rs");
	}
}

static double sum_of(const double *table, uint32_t count)
{
	double sum = 0.0;

	for (uint32_t index = 0; index < count; index++) {
		sum += table[index];
	}
	return sum;
}

ZTEST(zdsp_design, test_lowpass_direct_sinc_matches_ofdm_sim)
{
	double taps[31];

	for (size_t row = 0; row < ARRAY_SIZE(gold_sim); row++) {
		const struct gold_lp *want = &gold_sim[row];
		double sum;

		zdsp_design_lowpass_d(taps, 31U, 0.45 / want->rx_div, ZDSP_WIN_HANN,
				      ZDSP_LOWPASS_DIRECT_SINC);
		sum = sum_of(taps, 31U);
		for (uint32_t index = 0; index < 31U; index++) {
			taps[index] /= sum;
		}
		check_doubles(taps, 31U, &GOLD_OF(want), "ofdm_sim");
	}
}

ZTEST(zdsp_design, test_lowpass_float_window_matches_link_test)
{
	double taps[31];

	for (size_t row = 0; row < ARRAY_SIZE(gold_link); row++) {
		const struct gold_lp *want = &gold_link[row];

		zdsp_design_lowpass_d(taps, 31U, 0.45 / want->rx_div, ZDSP_WIN_HANN,
				      ZDSP_LOWPASS_FLOAT_WINDOW);
		check_doubles(taps, 31U, &GOLD_OF(want), "link");
		zassert_equal(bits_of_double(sum_of(taps, 31U)), want->sum, "link: sum");
	}
}

ZTEST(zdsp_design, test_lowpass_hamming_matches_gapless_sort)
{
	double taps[129];

	for (size_t row = 0; row < ARRAY_SIZE(gold_sort); row++) {
		const struct gold_sort *want = &gold_sort[row];

		zdsp_design_lowpass_d(taps, 129U, want->width_hz / 2.0 / 80e6, ZDSP_WIN_HAMMING, 0U);
		check_doubles(taps, 129U, &GOLD_OF(want), "gapless_sort");
	}
}

ZTEST(zdsp_design, test_lowpass_hamming_matches_gfsk_sim_wifi)
{
	double taps[65];

	for (size_t row = 0; row < ARRAY_SIZE(gold_wifi); row++) {
		const struct gold_cutoff *want = &gold_wifi[row];

		zdsp_design_lowpass_d(taps, want->count, want->cutoff, ZDSP_WIN_HAMMING,
				      ZDSP_LOWPASS_DIRECT_SINC);
		check_doubles(taps, want->count, &GOLD_OF(want), "gfsk_sim wifi");
	}
}

/* decim_n 1 is one tap with a window of 1 (the span of a window of one tap is 0). */
ZTEST(zdsp_design, test_lowpass_hamming_matches_gfsk_sim_decim)
{
	double taps[64];

	for (size_t row = 0; row < ARRAY_SIZE(gold_decim); row++) {
		const struct gold_cutoff *want = &gold_decim[row];

		zdsp_design_lowpass_d(taps, want->count, want->cutoff, ZDSP_WIN_HAMMING,
				      ZDSP_LOWPASS_DIRECT_SINC);
		check_doubles(taps, want->count, &GOLD_OF(want), "gfsk_sim decim");
	}
}

/*
 * The 802.15.4 receive taps (ieee154_dsp_taps: Hamming windowed sinc, cutoff 1.6 MHz at 16 MS/s, Q14)
 * stay a fixed table. The design module reproduces them: 27 taps, cutoff 0.1 cycles a sample, Hamming,
 * DC gain normalized to 1 and rounded to Q14 give every table entry.
 */
ZTEST(zdsp_design, test_ieee154_table_is_reproduced)
{
	double taps[IEEE154_DSP_NTAPS];
	int max_difference = 0;
	double sum;

	zdsp_design_lowpass_d(taps, IEEE154_DSP_NTAPS, 0.1, ZDSP_WIN_HAMMING, 0U);
	sum = sum_of(taps, IEEE154_DSP_NTAPS);
	for (uint32_t index = 0; index < IEEE154_DSP_NTAPS; index++) {
		int designed = (int)lround(taps[index] / sum * 16384.0);
		int difference = abs(designed - ieee154_dsp_taps[index]);

		max_difference = difference > max_difference ? difference : max_difference;
	}
	zassert_equal(max_difference, 0, "the design differs from ieee154_dsp_taps by %d",
		      max_difference);
}

ZTEST_SUITE(zdsp_design, NULL, NULL, NULL, NULL, NULL);
