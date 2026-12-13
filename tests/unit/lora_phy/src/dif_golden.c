/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The emulated kernel of the soft receiver (lora_fft_dif_i16 of lora_dsp.h, rounding, or flooring with
 * LORA_FFT_FLOOR) gives, on the twiddle table of lib/dsp/fft16, every transform recorded from the
 * receiver before lib/dsp/fft16 existed (golden.h of tests/unit/zdsp_fft16, M_ROUND and M_FLOOR).
 * Built with LORA_PHY_DIF_EMU only.
 */

#include <zephyr/ztest.h>
#include <zephyr/sys/crc.h>

#include "lora_dsp.h"

#include "../../zdsp_fft16/src/golden.h"

#define N_MAX 4096U

#ifdef LORA_FFT_FLOOR
#define MODEL M_FLOOR
#else
#define MODEL M_ROUND
#endif

static int16_t table[N_MAX] __aligned(16);
static int16_t data[2U * N_MAX] __aligned(16);

ZTEST(lora_phy, test_dif_emulation_matches_the_recorded_transforms)
{
	uint32_t checked = 0;

	for (uint32_t i = 0; i < ARRAY_SIZE(fft_recs); i++) {
		const struct fft_rec *rec = &fft_recs[i];

		if (rec->model != MODEL) {
			continue;
		}
		zdsp_fft16_twiddles(table, rec->n);
		pattern_fill(data, rec->n, rec->pattern);
		lora_fft_dif_i16(data, rec->n, table);
		zassert_equal(crc32_ieee((const uint8_t *)data, rec->n * 2U * sizeof(int16_t)), rec->crc,
			      "pattern %d n %u", rec->pattern, rec->n);
		checked++;
	}
	zassert_true(checked > 0U);
}
