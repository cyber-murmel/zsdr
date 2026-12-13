/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Plane copy kernel (ESP32-P4 PIE v2.1) of the DSP library (lib/dsp), the C model is copy.c, the S3 kernel
 * copy_s3pie.S. The callers have the vector unit enabled and interrupts off (zdsp_vec_begin()).
 *
 * void zdsp_copy_mirror(const int16_t *si, const int16_t *sq, int16_t *di, int16_t *dq, uint32_t n);
 *   n blocks of 8 samples of two planes (all four pointers 16 byte aligned) to di and dq, and again
 *   at di + 512 and dq + 512 samples (the receiver's mirrored history, HBUF).
 */

#include <zsdr/zsdr_place.h>

	ZSDR_ASM_SECTION(PACED_SAMPLE, zdsp_copy)
	.align	2
	.global	zdsp_copy_mirror
	.type	zdsp_copy_mirror, @function

/* a0 si, a1 sq, a2 di, a3 dq, a4 n; a5, t3 the mirrored copies' pointers */
zdsp_copy_mirror:
	beqz	a4, .Lcp_done
	addi	a5, a2, 1024
	addi	t3, a3, 1024
	esp.lp.setup	0, a4, .Lcp_end
	esp.vld.128.ip	q0, a0, 16
	esp.vld.128.ip	q1, a1, 16
	esp.vst.128.ip	q0, a2, 16
	esp.vst.128.ip	q0, a5, 16
	esp.vst.128.ip	q1, a3, 16
.Lcp_end:
	esp.vst.128.ip	q1, t3, 16
.Lcp_done:
	ret
	.size	zdsp_copy_mirror, . - zdsp_copy_mirror
