/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The -fs/4 mixer on the ESP32-S31's vector unit (PIE v2.2; the C model: fs4.c, the S3 kernel: fs4_s3pie.S).
 * The callers have the unit enabled and interrupts off (zdsp_vec_begin()).
 *
 * void zdsp_fs4_rotate_planes(int16_t *wi, int16_t *wq, unsigned groups8);
 * In place: z[n] *= j^n, n = 0 at wi[0]. Masks (zdsp_fs4_masks): m1 = {1,0,-1,0,..}, m2 = {0,-1,0,1,..},
 * m3 = -m2, 16 bytes each, 16 byte aligned. I' = I*m1 + Q*m2, Q' = Q*m1 + I*m3.
 *
 * The vector multiply saturates (-32768 * -1 is 32767) where the model's negation wraps, so the two
 * products of a result are summed in QACC, whose lanes are wide, and srcmb with select 0 takes the low
 * 16 bits of the sum (no saturation), as the C model's cast does.
 */

#include <zdsp/zdsp_asm.h>
#include <zsdr/zsdr_place.h>

	ZSDR_ASM_SECTION(PACED_SAMPLE, zdsp_fs4)
	.align	2
	.global	ZDSP_KERN(zdsp_fs4_rotate_planes)
	.type	ZDSP_KERN(zdsp_fs4_rotate_planes), @function

/*
 * One group with the loop end label before its last instruction. A hardware loop of count 1 is never used
 * (it makes the next loop run once, see doc/dev/_chips/02-p4.md): one group runs the body straight.
 */
	.macro	ROT_BODY end
	esp.vld.128.ip	q0, a0, 16	/* I */
	esp.vld.128.ip	q1, a1, 16	/* Q */
	esp.zero.qacc
	esp.vmulas.s16.qacc	q0, q4
	esp.vmulas.s16.qacc	q1, q5
	esp.srcmb.s16.qacc	q2, t3, 0
	esp.zero.qacc
	esp.vmulas.s16.qacc	q1, q4
	esp.vmulas.s16.qacc	q0, q6
	esp.srcmb.s16.qacc	q3, t3, 0
	esp.vst.128.ip	q2, a3, 16
\end:
	esp.vst.128.ip	q3, a4, 16
	.endm

/* a0 wi, a1 wq, a2 groups8; a3, a4 store pointers, t3 the shift (0), a5 masks, t4 scratch */
ZDSP_KERN(zdsp_fs4_rotate_planes):
	beqz	a2, .Lrot_done
	la	a5, zdsp_fs4_masks
	esp.vld.128.ip	q4, a5, 16
	esp.vld.128.ip	q5, a5, 16
	esp.vld.128.ip	q6, a5, 0
	mv	a3, a0
	mv	a4, a1
	li	t3, 0
	addi	t4, a2, -1
	beqz	t4, .Lrot_one
	.balign	4				/* loop layout, doc/dev/_chips/02-p4.md */
	esp.lp.setup	0, a2, .Lrot_end
	ROT_BODY	.Lrot_end
	ret
.Lrot_one:
	ROT_BODY	.Lrot_one_end
.Lrot_done:
	ret
	.size	ZDSP_KERN(zdsp_fs4_rotate_planes), . - ZDSP_KERN(zdsp_fs4_rotate_planes)
