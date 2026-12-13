/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The -fs/4 mixer on the vector unit (the C model: fs4.c), moved from the ring's s3_firdot kernels
 * (lib/zsdr/src/zsdr_ring_fir.S) unchanged but for the masks, which the module owns.
 *
 * void zdsp_fs4_rotate_planes(int16_t *wi, int16_t *wq, unsigned groups8);
 * In place: z[n] *= j^n (shift by +fs/4), n = 0 at wi[0] (callers keep wi 8-aligned
 * to the stream index). Masks (zdsp_fs4_masks): m1 = {1,0,-1,0,..}, m2 = {0,-1,0,1,..}, m3 = -m2,
 * 16 bytes each, 16-byte aligned.  I' = I*m1 + Q*m2, Q' = Q*m1 + I*m3.
 */

#include <zsdr/zsdr_place.h>

	ZSDR_ASM_SECTION(PACED_SAMPLE, zdsp_fs4)
	.align	4
	.global	zdsp_fs4_rotate_planes
	.type	zdsp_fs4_rotate_planes, @function

/* a2 wi, a3 wq, a4 groups8 */
zdsp_fs4_rotate_planes:
	entry	a1, 32
	movi	a5, zdsp_fs4_masks
	ee.vld.128.ip	q4, a5, 16
	ee.vld.128.ip	q5, a5, 16
	ee.vld.128.ip	q6, a5, 16
	ssai	0
	mov	a6, a2			/* store pointers */
	mov	a7, a3
	loopnez	a4, .Lrot_end
	ee.vld.128.ip	q0, a2, 16	/* I */
	ee.vld.128.ip	q1, a3, 16	/* Q */
	ee.vmul.s16	q2, q0, q4
	ee.vmul.s16	q3, q1, q5
	ee.vadds.s16	q2, q2, q3
	ee.vmul.s16	q3, q1, q4
	ee.vmul.s16	q7, q0, q6
	ee.vadds.s16	q3, q3, q7
	ee.vst.128.ip	q2, a6, 16
	ee.vst.128.ip	q3, a7, 16
.Lrot_end:
	retw.n
	.size	zdsp_fs4_rotate_planes, . - zdsp_fs4_rotate_planes
