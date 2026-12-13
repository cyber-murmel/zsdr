/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The vector kernels of lora_pie.S in C, bit for bit: the same products, the same shifts, the same
 * saturation, in the same order. The host build (LORA_PHY_PIE_HOST) runs these in their place, so
 * that the unit tests exercise the arithmetic of the S3; `slora pietest` runs both on the board
 * and requires the same result. Change a kernel and its model together.
 */

#include "lora_dsp.h"

#if defined(LORA_PHY_PIE_KERN)

static inline int32_t s16(int64_t value)
{
	return value > 32767 ? 32767 : (value < -32768 ? -32768 : (int32_t)value);
}

/* ee.vmul.s16 with SAR = sh: the product shifted down (floor), kept in 16 bits. */
static inline int32_t vmul(int32_t lhs, int32_t rhs, unsigned sh)
{
	return (int16_t)((lhs * rhs) >> sh);
}

/* sat16((acc + 16384) >> 15): the kernels take the sum of the products as ACCX, shift it by 14,
 * add 1 and shift by 1, which is the rounding to nearest, half up. */
static inline int32_t round15(int64_t acc)
{
	return s16(((acc >> 14) + 1) >> 1);
}

void lora_pie_wdot_model(const int16_t *in_i, const int16_t *in_q, const int16_t *row, uint32_t count,
			 int16_t *out_i, int16_t *out_q)
{
	for (uint32_t k = 0; k < count; k++) {
		int64_t acc_i = 0, acc_q = 0;

		for (uint32_t i = 0; i < 9U; i++) {
			acc_i += (int32_t)in_i[k + i] * row[8U + i];
			acc_q += (int32_t)in_q[k + i] * row[8U + i];
		}
		out_i[k] = (int16_t)round15(acc_i);
		out_q[k] = (int16_t)round15(acc_q);
	}
}

void lora_pie_dechirp_model(const int16_t *in_i, const int16_t *in_q, const int16_t *cos_tab,
			    const int16_t *sin_tab, int16_t *out, uint32_t n_up)
{
	const uint32_t chip_count = n_up & 0x7FFFFFFFU;
	const bool upchirp = (n_up >> 31) != 0U;

	for (uint32_t k = 0; k < chip_count; k++) {
		const int32_t prod_ic = vmul(in_i[k], cos_tab[k], 15), prod_qs = vmul(in_q[k], sin_tab[k], 15),
			      prod_qc = vmul(in_q[k], cos_tab[k], 15), prod_is = vmul(in_i[k], sin_tab[k], 15);

		if (upchirp) {
			out[2U * k] = (int16_t)s16(prod_ic + prod_qs);
			out[2U * k + 1U] = (int16_t)s16(prod_qc - prod_is);
		} else {
			out[2U * k] = (int16_t)s16(prod_ic - prod_qs);
			out[2U * k + 1U] = (int16_t)s16(prod_is + prod_qc);
		}
	}
}

/* The kernel's products are those of lora_pie_dechirp: only the loads differ. */
void lora_pie_dechirp_u_model(const int16_t *in_i, const int16_t *in_q, const int16_t *cos_tab,
			      const int16_t *sin_tab, int16_t *out, uint32_t n_up)
{
	lora_pie_dechirp_model(in_i, in_q, cos_tab, sin_tab, out, n_up);
}

uint64_t lora_pie_pkscan_model(const int16_t *spectrum, uint32_t bin_count)
{
	uint32_t best_power = 0, best_index = 0;

	for (uint32_t j = 0; j < bin_count; j++) {
		const int32_t part_re = spectrum[2U * j], part_im = spectrum[2U * j + 1U];
		uint32_t power = (uint32_t)(part_re * part_re) + (uint32_t)(part_im * part_im);

		power = power > 0x7FFFFFFFU ? 0x7FFFFFFFU : power;
		if ((int32_t)(best_power - power) < 0) {
			best_power = power;
			best_index = j;
		}
	}
	return (uint64_t)best_power | ((uint64_t)best_index << 32);
}

/* The vector kernel returns the scalar scan's result by construction (the coarse pass only skips groups that
 * cannot hold the maximum): its model is the scan. */
uint64_t lora_pie_pkscanv_model(const int16_t *spectrum, uint32_t bin_count, uint32_t sum)
{
	(void)sum;
	return lora_pie_pkscan_model(spectrum, bin_count);
}

/* The coarse power of a bin: two floored squares >> s, added with saturation; the first strongest wins. */
uint32_t lora_pie_pkidx_model(const int16_t *spectrum, uint32_t bin_count, uint32_t sum)
{
	const int bits = 32 - __builtin_clz(sum);
	const unsigned sh = bits > 15 ? (unsigned)(bits - 15) : 0U;
	int32_t best = 0;
	uint32_t idx = 0;

	for (uint32_t k = 0; k < bin_count; k++) {
		const int32_t power = s16((int32_t)vmul(spectrum[2U * k], spectrum[2U * k], sh) + (int32_t)vmul(spectrum[2U * k + 1U], spectrum[2U * k + 1U], sh));

		if (power > best) {
			best = power;
			idx = k;
		}
	}
	return idx;
}

#endif /* LORA_PHY_PIE_KERN */
