/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Plane copy kernel (ESP32-S31 PIE v2.2) of the DSP library (lib/dsp), the C model is copy.c, the S3 kernel
 * copy_s3pie.S. The callers have the vector unit enabled and interrupts off (zdsp_vec_begin()).
 *
 * void zdsp_copy_mirror(const int16_t *si, const int16_t *sq, int16_t *di, int16_t *dq, uint32_t n);
 *   n blocks of 8 samples of two planes (all four pointers 16 byte aligned) to di and dq, and again
 *   at di + 512 and dq + 512 samples (the receiver's mirrored history, HBUF).
 */

#include <zdsp/zdsp_asm.h>
#include <zsdr/zsdr_place.h>

	ZSDR_ASM_SECTION(PACED_SAMPLE, zdsp_copy)
	.align	2
	.global	ZDSP_KERN(zdsp_copy_mirror)
	.type	ZDSP_KERN(zdsp_copy_mirror), @function

/*
 * One block (16 byte pair) with the loop end label before its last instruction. A hardware loop of count 1
 * is never used (it makes the next loop run once, see doc/dev/_chips/02-p4.md): n = 1 runs the body straight.
 */
	.macro	COPY_BODY end
	esp.vld.128.ip	q0, a0, 16
	esp.vld.128.ip	q1, a1, 16
	esp.vst.128.ip	q0, a2, 16
	esp.vst.128.ip	q0, a5, 16
	esp.vst.128.ip	q1, a3, 16
\end:
	esp.vst.128.ip	q1, t3, 16
	.endm

/* a0 si, a1 sq, a2 di, a3 dq, a4 n; a5, t3 the mirrored copies' pointers */
ZDSP_KERN(zdsp_copy_mirror):
	beqz	a4, .Lcp_done
	addi	a5, a2, 1024
	addi	t3, a3, 1024
	addi	t4, a4, -1
	beqz	t4, .Lcp_one
	.balign	4				/* loop layout, doc/dev/_chips/02-p4.md */
	esp.lp.setup	0, a4, .Lcp_end
	COPY_BODY	.Lcp_end
	ret
.Lcp_one:
	COPY_BODY	.Lcp_one_end
.Lcp_done:
	ret
	.size	ZDSP_KERN(zdsp_copy_mirror), . - ZDSP_KERN(zdsp_copy_mirror)
