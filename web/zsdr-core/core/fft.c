// SPDX-License-Identifier: GPL-3.0-or-later
#include "fft.h"

#include <stddef.h>

#include "rt.h"


static uint32_t reverse_bits(uint32_t value, uint32_t bits)
{
	uint32_t reversed = 0;

	for (uint32_t i = 0; i < bits; i++) {
		reversed = (reversed << 1) | ((value >> i) & 1u);
	}
	return reversed;
}

static uint32_t count_bits(uint32_t size)
{
	uint32_t bits = 0;

	while ((1u << bits) < size) {
		bits++;
	}
	return bits;
}

static void fill_twiddles(struct fft_plan *plan)
{
	for (uint32_t half = SIMD_LANES; half < plan->size; half *= 2) {
		for (uint32_t k = 0; k < half; k++) {
			double angle_rad = -PI_RAD * (double)k / (double)half;

			plan->twiddle_re[half + k] = (float)rt_cos_rad(angle_rad);
			plan->twiddle_im[half + k] = (float)rt_sin_rad(angle_rad);
		}
	}
}

int fft_check_size(uint32_t size)
{
	if (size < FFT_SIZE_MIN || size > FFT_SIZE_MAX || (size & (size - 1)) != 0) {
		return RT_ERR_INVALID;
	}
	return 0;
}

int fft_init_plan(struct fft_plan *plan, uint32_t size)
{
	int error = fft_check_size(size);

	if (error) {
		return error;
	}
	plan->size = size;
	plan->twiddle_re = rt_alloc_bytes(size * sizeof(float));
	plan->twiddle_im = rt_alloc_bytes(size * sizeof(float));
	plan->bin_of_position = rt_alloc_bytes(size * sizeof(uint16_t));
	if (!plan->twiddle_re || !plan->twiddle_im || !plan->bin_of_position) {
		return RT_ERR_NO_MEMORY;
	}
	fill_twiddles(plan);
	for (uint32_t position = 0; position < size; position++) {
		plan->bin_of_position[position] = (uint16_t)reverse_bits(position, count_bits(size));
	}
	return 0;
}

/* One radix 2 stage over spans of 2 * half samples, four butterflies at a time. */
static void run_stage(const struct fft_plan *plan, float *re, float *im, uint32_t half)
{
	const float *twiddle_re = &plan->twiddle_re[half];
	const float *twiddle_im = &plan->twiddle_im[half];

	for (uint32_t base = 0; base < plan->size; base += 2 * half) {
		for (uint32_t k = 0; k < half; k += SIMD_LANES) {
			f32x4 a_re = *(f32x4 *)&re[base + k];
			f32x4 a_im = *(f32x4 *)&im[base + k];
			f32x4 b_re = *(f32x4 *)&re[base + half + k];
			f32x4 b_im = *(f32x4 *)&im[base + half + k];
			f32x4 w_re = *(const f32x4 *)&twiddle_re[k];
			f32x4 w_im = *(const f32x4 *)&twiddle_im[k];
			f32x4 diff_re = a_re - b_re;
			f32x4 diff_im = a_im - b_im;

			*(f32x4 *)&re[base + k] = a_re + b_re;
			*(f32x4 *)&im[base + k] = a_im + b_im;
			*(f32x4 *)&re[base + half + k] = diff_re * w_re - diff_im * w_im;
			*(f32x4 *)&im[base + half + k] = diff_re * w_im + diff_im * w_re;
		}
	}
}

/* The last two stages (half span 2 and 1) on groups of four: their twiddles are 1 and -j. */
static void run_last_two_stages(const struct fft_plan *plan, float *re, float *im)
{
	for (uint32_t i = 0; i < plan->size; i += 4) {
		float sum02_re = re[i] + re[i + 2], sum02_im = im[i] + im[i + 2];
		float diff02_re = re[i] - re[i + 2], diff02_im = im[i] - im[i + 2];
		float sum13_re = re[i + 1] + re[i + 3], sum13_im = im[i + 1] + im[i + 3];
		/* (x1 - x3) * -j */
		float rot_re = im[i + 1] - im[i + 3], rot_im = re[i + 3] - re[i + 1];

		re[i] = sum02_re + sum13_re;
		im[i] = sum02_im + sum13_im;
		re[i + 1] = sum02_re - sum13_re;
		im[i + 1] = sum02_im - sum13_im;
		re[i + 2] = diff02_re + rot_re;
		im[i + 2] = diff02_im + rot_im;
		re[i + 3] = diff02_re - rot_re;
		im[i + 3] = diff02_im - rot_im;
	}
}

void fft_run_plan(const struct fft_plan *plan, float *re, float *im)
{
	for (uint32_t half = plan->size / 2; half >= SIMD_LANES; half /= 2) {
		run_stage(plan, re, im, half);
	}
	run_last_two_stages(plan, re, im);
}
