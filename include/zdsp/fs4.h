/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The -fs/4 mixer, z[n] * j^n (module fs4): a rotation of the stream by a quarter of the sample rate,
 * which is a swap of I and Q and a sign on lanes. The block kernel runs in place on two int16 planes on the
 * vector unit (lib/dsp/fs4/fs4_s3pie.S and fs4_p4pie.S, C model fs4.c); the per sample step is inline for the heads and
 * tails that the blocks do not cover.
 *
 * The sequence of j^n is 1, j, -1, -j: (re, im) becomes (re, im), (-im, re), (-re, -im), (im, -re) for n mod 4
 * = 0, 1, 2, 3. A negation wraps (-(-32768) is -32768), so no output saturates. The S3 kernel gets this from
 * a truncating multiply, the P4 kernel from sums in the wide accumulator taken without saturation.
 */

#ifndef ZDSP_FS4_H_
#define ZDSP_FS4_H_

#include <stdint.h>

#include <zdsp/zdsp.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * One sample times j^n for the stream index @p index (only its two low bits count): the step of the
 * heads and tails of a plane. The block kernel does the same on eight lanes.
 */
static ALWAYS_INLINE void zdsp_fs4_rotate(int16_t *real, int16_t *imag, uint32_t index)
{
	switch (index & 3U) {
	case 1: {
		int16_t saved_real = *real;

		*real = (int16_t)-*imag;
		*imag = saved_real;
		break;
	}
	case 2:
		*real = (int16_t)-*real;
		*imag = (int16_t)-*imag;
		break;
	case 3: {
		int16_t saved_real = *real;

		*real = *imag;
		*imag = (int16_t)-saved_real;
		break;
	}
	default:
		break;
	}
}

/*
 * In place on two planes of @p groups8 groups of 8 samples: sample k is multiplied by j^k, so element 0 of
 * @p plane_i is the sample whose stream index is 0 mod 4 (the callers keep their planes 8 samples aligned to the
 * stream index). Preconditions: @p plane_i and @p plane_q 16 byte aligned (the kernel's vector loads and stores drop the
 * low address bits; the C model asserts it under CONFIG_ASSERT). The callers have the vector unit enabled
 * (zdsp_vec_begin()).
 */
void zdsp_fs4_rotate_planes(int16_t *plane_i, int16_t *plane_q, unsigned int groups8);

/* The C model, bit for bit the kernel (and the public name when the build has no kernel). */
void zdsp_fs4_rotate_planes_c(int16_t *plane_i, int16_t *plane_q, unsigned int groups8);

#ifdef __cplusplus
}
#endif

#endif /* ZDSP_FS4_H_ */
