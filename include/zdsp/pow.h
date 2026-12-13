/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Power sum (module pow), kernels lib/dsp/pow/pow_s3pie.S (S3) and pow_p4pie.S (P4 vector unit), C model pow.c.
 */

#ifndef ZDSP_POW_H_
#define ZDSP_POW_H_

#include <zdsp/zdsp.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The sum of re^2 + im^2 over n bins of an interleaved int16 spectrum (16 byte aligned, n a
 * multiple of 4), exact up to 2^31 - 1 and that beyond; within zdsp_vec_begin(). */
uint32_t zdsp_pow_sum(const int16_t *x, uint32_t n);

/* The C model, bit for bit the kernel (and the public name when the build has no kernel). */
uint32_t zdsp_pow_sum_c(const int16_t *x, uint32_t n);

#ifdef __cplusplus
}
#endif

#endif /* ZDSP_POW_H_ */
