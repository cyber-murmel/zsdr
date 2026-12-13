/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Power sum kernel (ESP32-S3 PIE) of the DSP library (lib/dsp), see rs_s3pie.S for the conventions; the C model is
 * pow.c. The callers have the vector unit enabled and interrupts off (zdsp_vec_begin()).
 */

#include <zsdr/zsdr_place.h>

/*
 * uint32_t zdsp_pow_sum(const int16_t *x, uint32_t n);
 *   the sum of the squares of the 2 n int16 (16 byte aligned, n a multiple of 4), exact up to
 *   2^31 - 1 and that from there on (ee.srs.accx saturates).
 */
	ZSDR_ASM_SECTION(PACED_SAMPLE, zdsp_pow)
	.align	4
	.global	zdsp_pow_sum
	.type	zdsp_pow_sum, @function
zdsp_pow_sum:
	entry	a1, 32
	srli	a3, a3, 2
	movi	a4, 0
	ee.zero.accx
	loopnez	a3, .Lps_end
	ee.vld.128.ip	q0, a2, 16
	ee.vmulas.s16.accx	q0, q0
.Lps_end:
	ee.srs.accx	a2, a4, 0
	retw.n
	.size	zdsp_pow_sum, . - zdsp_pow_sum
