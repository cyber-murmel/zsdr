/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Plane copy kernel (ESP32-S3 PIE) of the DSP library (lib/dsp), see rs_s3pie.S for the conventions; the C model is
 * copy.c. The callers have the vector unit enabled and interrupts off (zdsp_vec_begin()).
 */

#include <zsdr/zsdr_place.h>

/*
 * void zdsp_copy_mirror(const int16_t *si, const int16_t *sq, int16_t *di, int16_t *dq, uint32_t n);
 *   n blocks of 8 samples of two planes (all four pointers 16 byte aligned) to di and dq, and again
 *   at di + 512 and dq + 512 samples (the receiver's mirrored history, HBUF).
 */
	ZSDR_ASM_SECTION(PACED_SAMPLE, zdsp_copy)
	.align	4
	.global	zdsp_copy_mirror
	.type	zdsp_copy_mirror, @function
zdsp_copy_mirror:
	entry	a1, 16
	addmi	a7, a4, 1024
	addmi	a8, a5, 1024
	beqz	a6, .Lcp_done
	loop	a6, .Lcp_end
	ee.vld.128.ip	q0, a2, 16
	ee.vld.128.ip	q1, a3, 16
	ee.vst.128.ip	q0, a4, 16
	ee.vst.128.ip	q0, a7, 16
	ee.vst.128.ip	q1, a5, 16
	ee.vst.128.ip	q1, a8, 16
.Lcp_end:
.Lcp_done:
	retw.n
	.size	zdsp_copy_mirror, . - zdsp_copy_mirror
