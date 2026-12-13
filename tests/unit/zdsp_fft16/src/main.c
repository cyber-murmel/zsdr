/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of lib/dsp/fft16 (include/zdsp/fft16.h) on native_sim: the twiddle builder gives every table
 * the callers made before it, and the kernel model gives every transform of theirs, bit for bit (golden.h,
 * recorded from commit 393f894f). native_sim has no S3 vector unit: the kernel is proven equal to
 * zdsp_fft16_run_c by tests/bench/zdsp_kern on the board. Also: a tone lands in its bin, the transform is
 * the DFT / n within a few LSB, and the public run is the model on this build.
 */

#include <math.h>
#include <string.h>

#include <zephyr/ztest.h>
#include <zephyr/sys/crc.h>

#include <zdsp/fft16.h>

#include "golden.h"

#define N_MAX 4096U

static int16_t table[N_MAX] __aligned(16);
static int16_t data[2U * N_MAX] __aligned(16);

static uint32_t pair_at(const int16_t *values, uint32_t index)
{
	return (uint16_t)values[index] | ((uint32_t)(uint16_t)values[index + 1U] << 16);
}

ZTEST(zdsp_fft16, test_twiddles_match_every_caller)
{
	for (uint32_t i = 0; i < ARRAY_SIZE(tab_recs); i++) {
		const struct tab_rec *rec = &tab_recs[i];

		memset(table, 0, sizeof(table));
		zdsp_fft16_twiddles(table, rec->n);
		zassert_equal(crc32_ieee((const uint8_t *)table, rec->n * sizeof(int16_t)), rec->crc,
			      "table %d n %u", rec->table, rec->n);
		zassert_equal(pair_at(table, 0U), rec->first, "table %d n %u first", rec->table, rec->n);
		zassert_equal(pair_at(table, rec->n - 2U), rec->last, "table %d n %u last", rec->table,
			      rec->n);
	}
}

/* The records of the other models (M_ESPDSP_C, M_ROUND, M_FLOOR) are checked by the tests that keep those
 * models: ubertooth_specan and lora_phy. */
ZTEST(zdsp_fft16, test_kernel_model_matches_every_caller)
{
	for (uint32_t i = 0; i < ARRAY_SIZE(fft_recs); i++) {
		const struct fft_rec *rec = &fft_recs[i];

		if (rec->model != M_KERNEL) {
			continue;
		}
		zdsp_fft16_twiddles(table, rec->n);
		pattern_fill(data, rec->n, rec->pattern);
		zdsp_fft16_run_c(data, rec->n, table);
		zassert_equal(crc32_ieee((const uint8_t *)data, rec->n * 2U * sizeof(int16_t)), rec->crc,
			      "model %d table %d pattern %d n %u", rec->model, rec->table, rec->pattern,
			      rec->n);
		zassert_equal(pair_at(data, 0U), rec->first, "record %u first", i);
		zassert_equal(pair_at(data, 2U * rec->n - 2U), rec->last, "record %u last", i);
	}
}

ZTEST(zdsp_fft16, test_public_run_is_the_model)
{
#ifdef ZDSP_FFT16_BACKEND_C
	static int16_t other[2U * 256U] __aligned(16);

	zdsp_fft16_twiddles(table, 256U);
	pattern_fill(other, 256U, PAT_FULL);
	zdsp_fft16_run(other, 256U, table);
	pattern_fill(data, 256U, PAT_FULL);
	zdsp_fft16_run_c(data, 256U, table);
	zassert_mem_equal(data, other, sizeof(other));
#endif
}

/* The transform is the DFT / n, bins in bit reversed order, within a few LSB per stage of rounding. */
ZTEST(zdsp_fft16, test_tone_and_dft)
{
	const uint32_t n = 256U;
	const uint32_t bin = 37U;
	uint32_t bits = 8U;

	zdsp_fft16_twiddles(table, n);
	for (uint32_t i = 0; i < n; i++) {
		double phase = 6.283185307179586 * (double)((bin * i) % n) / (double)n;

		data[2U * i] = (int16_t)lrint(16000.0 * cos(phase));
		data[2U * i + 1U] = (int16_t)lrint(16000.0 * sin(phase));
	}
	zdsp_fft16_run_c(data, n, table);
	for (uint32_t k = 0; k < n; k++) {
		uint32_t reversed = 0U;

		for (uint32_t b = 0; b < bits; b++) {
			reversed |= ((k >> b) & 1U) << (bits - 1U - b);
		}
		int expect_re = reversed == bin ? 16000 : 0;

		zassert_within(data[2U * k], expect_re, 24, "bin %u re %d", reversed, data[2U * k]);
		zassert_within(data[2U * k + 1U], 0, 24, "bin %u im %d", reversed, data[2U * k + 1U]);
	}
}

ZTEST_SUITE(zdsp_fft16, NULL, NULL, NULL, NULL, NULL);
