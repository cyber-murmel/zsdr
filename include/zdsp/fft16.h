/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * int16 complex FFT (module fft16), kernels lib/dsp/fft16/fft16_s3pie.c (esp-dsp's radix 2 kernel on the
 * S3 vector unit) and fft16_p4pie.S (ours on the P4's: esp-dsp's on the P4 runs its loops wrong), C model
 * fft16.c.
 *
 * The transform is forward (e^-j), radix 2 in place on interleaved int16 (re, im) pairs, natural order in,
 * BIT REVERSED order out, every stage halves, so the output is the DFT / n. The twiddle table is esp-dsp's:
 * entry i (cos, sin of 2 pi r / n, Q15) for r the bit reversal of i over log2(n) - 1 bits, i < n / 2 (n
 * int16 in all); zdsp_fft16_twiddles() builds it, for every caller.
 */

#ifndef ZDSP_FFT16_H_
#define ZDSP_FFT16_H_

#include <zdsp/zdsp.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The twiddle table of an n point transform into @p table (n int16, 16 byte aligned for the kernel); n a
 * power of two, 2 or more. cos and sin in double, rounded to nearest. */
void zdsp_fft16_twiddles(int16_t *table, uint32_t points);

/* The transform of n points (a power of two) in place; data and table 16 byte aligned; within
 * zdsp_vec_begin(). Per butterfly a times 32767 and b times the conjugate twiddle, each shifted down 16 on its own,
 * then added and subtracted saturating. */
void zdsp_fft16_run(int16_t *data, uint32_t points, const int16_t *table);

/* The C model, bit for bit the kernel (and the public name when the build has no kernel). */
void zdsp_fft16_run_c(int16_t *data, uint32_t points, const int16_t *table);

#ifdef __cplusplus
}
#endif

#endif /* ZDSP_FFT16_H_ */
