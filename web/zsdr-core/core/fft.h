/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Complex FFT of 256 to 8192 points on split float arrays, decimation in frequency. */
#ifndef ZSDR_FFT_H
#define ZSDR_FFT_H

#include <stdint.h>

#define FFT_SIZE_MIN 256u
#define FFT_SIZE_MAX 8192u

struct fft_plan {
	uint32_t size;
	/* Stage with half span h reads entries h .. 2h-1: exp(-i pi k / h). */
	float *twiddle_re;
	float *twiddle_im;
	/* Natural frequency bin of each output position (the output is in bit reversed order). */
	uint16_t *bin_of_position;
};

/* 0 when size is a power of two within the limits, else RT_ERR_INVALID. */
int fft_check_size(uint32_t size);

/* Allocates from the arena. size must be a power of two within the limits. Returns 0 or an rt_error. */
int fft_init_plan(struct fft_plan *plan, uint32_t size);

/* In place, forward, unscaled. The result for bin b sits at the position p with bin_of_position[p] == b. */
void fft_run_plan(const struct fft_plan *plan, float *re, float *im);

#endif
