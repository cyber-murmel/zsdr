/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The 16 bit FFT of fft16_s3pie.c (esp-dsp's dsps_fft2r_sc16_aes3_) and of fft16_p4pie.S in C, bit for
 * bit, and the twiddle table every caller uses. Always built: the
 * public run aliases the kernel's model when the build has no kernel, and tests/bench/zdsp_kern compares
 * both on the board. Change the kernel and its model together.
 */

#include <zdsp/fft16.h>

#include "../model.h"

static uint32_t reverse_bits(uint32_t value, uint32_t bits)
{
	uint32_t reversed = 0;

	for (uint32_t bit = 0; bit < bits; bit++) {
		reversed |= ((value >> bit) & 1U) << (bits - 1U - bit);
	}
	return reversed;
}

void zdsp_fft16_twiddles(int16_t *table, uint32_t points)
{
	const uint32_t bits = 31U - (uint32_t)__builtin_clz(points);

	for (uint32_t i = 0; i < points / 2U; i++) {
		const uint32_t reversed = reverse_bits(i, bits - 1U);

		table[2U * i] = (int16_t)lrint(32767.0 * cos(ZSDR_TAU * reversed / points));
		table[2U * i + 1U] = (int16_t)lrint(32767.0 * sin(ZSDR_TAU * reversed / points));
	}
}

/* The kernel: the vector multiplies shift down 16 (floor) each, the adds saturate. */
static inline void butterfly_kernel(int16_t *top, int16_t *bottom, int32_t twiddle_cos,
				    int32_t twiddle_sin)
{
	const int32_t top_re = (top[0] * 32767) >> 16, top_im = (top[1] * 32767) >> 16;
	const int32_t twiddled_re = (bottom[0] * twiddle_cos + bottom[1] * twiddle_sin) >> 16;
	const int32_t twiddled_im = (bottom[1] * twiddle_cos - bottom[0] * twiddle_sin) >> 16;

	bottom[0] = (int16_t)s16(top_re - twiddled_re);
	bottom[1] = (int16_t)s16(top_im - twiddled_im);
	top[0] = (int16_t)s16(top_re + twiddled_re);
	top[1] = (int16_t)s16(top_im + twiddled_im);
}

/* One group of a stage: half butterflies on the table entry (twiddle_cos, twiddle_sin). */
static void group_c(int16_t *top, uint32_t half, int32_t twiddle_cos, int32_t twiddle_sin)
{
	for (uint32_t i = 0; i < half; i++, top += 2) {
		butterfly_kernel(top, top + 2U * half, twiddle_cos, twiddle_sin);
	}
}

void zdsp_fft16_run_c(int16_t *data, uint32_t points, const int16_t *table)
{
	for (uint32_t half = points / 2U, groups = 1U; half > 0U; half >>= 1, groups <<= 1) {
		for (uint32_t group = 0; group < groups; group++) {
			group_c(&data[2U * 2U * group * half], half, table[2U * group], table[2U * group + 1U]);
		}
	}
}

#if defined(ZDSP_FFT16_BACKEND_C)
void zdsp_fft16_run(int16_t *data, uint32_t points, const int16_t *table) ZDSP_ALIAS_OF(zdsp_fft16_run_c);
#endif
