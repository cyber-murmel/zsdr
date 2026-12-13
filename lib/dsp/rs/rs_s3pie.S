/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Resampler kernels (ESP32-S3 PIE) of the DSP library (lib/dsp). Planar int16 data (I and Q apart), the
 * accumulator is ACCX, 40 bits: no product sum overflows up to nvec 63 (8 nvec products of 2^30), the
 * callers keep to that (ZDSP_RS_NVEC_MAX). The sums of the resampler (zdsp_rs_vec, _rs_g) are
 * floored (ACCX shifted by 15: a mean of half an LSB less, saves two instructions a plane). rs.c has every
 * kernel in C, bit for bit. The callers have the vector unit enabled and interrupts off (zdsp_vec_begin());
 * no vector register lives across a call.
 *
 * void zdsp_rs_vec(const int16_t *xi, const int16_t *xq, const int16_t *h, uint32_t nvec,
 *                 int16_t *oi, int16_t *oq);
 *   One output of the input resampler: oi = sat16((sum h[n] xi[n]) >> 15) (floored), oq likewise, over
 *   8 nvec taps. xi, xq: any alignment (the same for both), reads up to one vector past the taps.
 *   h: 16 byte aligned, zero past the taps.
 *
 * void zdsp_rs_run(struct zdsp_rs_job *job): resampler outputs in a row, see below.
 */

#include <zsdr/zsdr_place.h>
	ZSDR_ASM_SECTION(PACED_SAMPLE, zdsp_rs)
	.align	4
	.global	zdsp_rs_vec
	.type	zdsp_rs_vec, @function
zdsp_rs_vec:
	entry	a1, 32
	movi	a8, 15
	/* I */
	ee.zero.accx
	mov	a9, a2
	mov	a10, a4
	ee.ld.128.usar.ip	q0, a9, 16
	loopnez	a5, .Lrs_i
	ee.ld.128.usar.ip	q1, a9, 16
	ee.vld.128.ip	q2, a10, 16
	ee.src.q.qup	q3, q0, q1
	ee.vmulas.s16.accx	q3, q2
.Lrs_i:
	ee.srs.accx	a11, a8, 0
	clamps	a11, a11, 15
	s16i	a11, a6, 0
	/* Q */
	ee.zero.accx
	mov	a9, a3
	mov	a10, a4
	ee.ld.128.usar.ip	q0, a9, 16
	loopnez	a5, .Lrs_q
	ee.ld.128.usar.ip	q1, a9, 16
	ee.vld.128.ip	q2, a10, 16
	ee.src.q.qup	q3, q0, q1
	ee.vmulas.s16.accx	q3, q2
.Lrs_q:
	ee.srs.accx	a11, a8, 0
	clamps	a11, a11, 15
	s16i	a11, a7, 0
	retw.n
	.size	zdsp_rs_vec, . - zdsp_rs_vec

/*
 * void zdsp_rs_run(struct zdsp_rs_job *job);  (struct in zdsp/rs.h)
 *   The resampler's outputs in a row, the positions worked out here. A position is one word: the
 *   input index mod 1024 in bits 22 to 31, the fraction in bits 0 to 21; output k is at pos, its
 *   tap phase is the fraction rounded to 1/128 (0 to 128), the history index is the index mod 512.
 *   The kernel works on pos + 2^14, where the phase is bits 15 to 21 and a phase of 128 is the
 *   next position at phase 0 (the tap rows 0 and 128 are shifted copies: the same sum). Then pos += step. It stops after nmax outputs or when
 *   (int32)(pos - pmax) > 0 (the callers keep the span of a call below 512 samples). Taps 8 nvec,
 *   as zdsp_rs_vec. The data vectors come through the fused load and funnel shift
 *   (ee.vmulas.accx.ld.ip.qup): one vector instruction and one tap load a vector of taps. nvec
 *   1, 2, 3 and 4 keep the taps in registers for both planes and loop without a counter register.
 *   job: 0 pos (out), 4 step, 8 pmax, 12 nmax, 16 hbi, 20 hbq, 24 taps, 28 nvec, 32 oi, 36 oq,
 *   40 n (out).
 *   The tap table is read up to 16 bytes past its last row (the last vector load of a phase), so
 *   the table must be padded by 16 bytes (the caller does, e.g. lora_phy_mem_regions()).
 */
	.macro	RSG_END
	addmi	a3, a3, -0x4000
	s32i	a3, a2, 0
	sub	a5, a8, a5
	srli	a5, a5, 1
	s32i	a5, a2, 40
	retw.n
	.endm

	.macro	RSG_SRS op
	ee.srs.accx	a10, a14, 0
	clamps	a10, a10, 15
	s16i	a10, \op, 0
	addi	\op, \op, 2
	.endm

	.macro	RSG_PLANE1 hb, op
	add	a10, \hb, a11
	ee.ld.128.usar.ip	q1, a10, 16
	ee.ld.128.usar.ip	q2, a10, 16
	ee.src.q	q1, q1, q2
	ee.zero.accx
	ee.vmulas.s16.accx	q5, q1
	RSG_SRS	\op
	.endm

	.macro	RSG_PLANE2 hb, op
	add	a10, \hb, a11
	ee.ld.128.usar.ip	q1, a10, 16
	ee.ld.128.usar.ip	q2, a10, 16
	ee.src.q.ld.ip	q3, a10, 16, q1, q2
	ee.zero.accx
	ee.vmulas.s16.accx.ld.ip.qup	q4, a10, 16, q5, q1, q2, q3
	ee.vmulas.s16.accx.ld.ip.qup	q1, a10, 16, q6, q2, q3, q4
	RSG_SRS	\op
	.endm

	.macro	RSG_PLANE3 hb, op
	add	a10, \hb, a11
	ee.ld.128.usar.ip	q1, a10, 16
	ee.ld.128.usar.ip	q2, a10, 16
	ee.src.q.ld.ip	q3, a10, 16, q1, q2
	ee.zero.accx
	ee.vmulas.s16.accx.ld.ip.qup	q4, a10, 16, q5, q1, q2, q3
	ee.vmulas.s16.accx.ld.ip.qup	q1, a10, 16, q6, q2, q3, q4
	ee.vmulas.s16.accx.ld.ip.qup	q2, a10, 16, q7, q3, q4, q1
	RSG_SRS	\op
	.endm

	.macro	RSG_PLANE4 hb, op
	add	a10, \hb, a11
	ee.ld.128.usar.ip	q1, a10, 16
	ee.ld.128.usar.ip	q2, a10, 16
	ee.src.q.ld.ip	q3, a10, 16, q1, q2
	ee.zero.accx
	ee.vmulas.s16.accx.ld.ip.qup	q4, a10, 16, q5, q1, q2, q3
	ee.vmulas.s16.accx.ld.ip.qup	q1, a10, 16, q6, q2, q3, q4
	ee.vmulas.s16.accx.ld.ip.qup	q2, a10, 16, q7, q3, q4, q1
	ee.vmulas.s16.accx.ld.ip.qup	q3, a10, 16, q0, q4, q1, q2
	RSG_SRS	\op
	.endm

	/* one plane, any nvec: a11 the byte offset, a13 the tap row; a10 the data pointer, a12 the tap
	 * pointer, a15 a counter */
	.macro	RSG_PLANEN hbo, op
	l32i	a10, a2, \hbo
	add	a10, a10, a11
	mov	a12, a13
	ee.ld.128.usar.ip	q1, a10, 16
	ee.ld.128.usar.ip	q2, a10, 16
	ee.src.q.ld.ip	q3, a10, 16, q1, q2
	ee.zero.accx
	ee.vld.128.ip	q0, a12, 16
	l32i	a15, a2, 28
	srli	a15, a15, 2
	loopnez	a15, 2f
	ee.vld.128.ip	q5, a12, 16
	ee.vmulas.s16.accx.ld.ip.qup	q4, a10, 16, q0, q1, q2, q3
	ee.vld.128.ip	q0, a12, 16
	ee.vmulas.s16.accx.ld.ip.qup	q1, a10, 16, q5, q2, q3, q4
	ee.vld.128.ip	q5, a12, 16
	ee.vmulas.s16.accx.ld.ip.qup	q2, a10, 16, q0, q3, q4, q1
	ee.vld.128.ip	q0, a12, 16
	ee.vmulas.s16.accx.ld.ip.qup	q3, a10, 16, q5, q4, q1, q2
2:
	l32i	a15, a2, 28
	extui	a15, a15, 0, 2
	beqz	a15, 3f
	ee.vld.128.ip	q5, a12, 16
	ee.vmulas.s16.accx.ld.ip.qup	q4, a10, 16, q0, q1, q2, q3
	addi	a15, a15, -1
	beqz	a15, 3f
	ee.vld.128.ip	q0, a12, 16
	ee.vmulas.s16.accx.ld.ip.qup	q1, a10, 16, q5, q2, q3, q4
	addi	a15, a15, -1
	beqz	a15, 3f
	ee.vld.128.ip	q5, a12, 16
	ee.vmulas.s16.accx.ld.ip.qup	q2, a10, 16, q0, q3, q4, q1
3:
	RSG_SRS	\op
	.endm

	.align	4
	.global	zdsp_rs_run
	.type	zdsp_rs_run, @function
zdsp_rs_run:
	entry	a1, 32
	l32i	a3, a2, 0		/* pos */
	addmi	a3, a3, 0x4000		/* + half a tap phase (2^14 of the 22 bit fraction): the phase is then a plain field */
	l32i	a4, a2, 4		/* step */
	l32i	a7, a2, 8		/* pmax */
	l32i	a6, a2, 12		/* nmax */
	l32i	a8, a2, 32		/* oi */
	l32i	a9, a2, 36		/* oq */
	l32i	a10, a2, 28		/* nvec */
	l32i	a12, a2, 16		/* hbi */
	l32i	a13, a2, 20		/* hbq */
	l32i	a15, a2, 24		/* taps */
	mov	a5, a8			/* the first output, for the count */
	movi	a14, 15
	beqz	a6, .Lrg_end
	beqi	a10, 1, .Lrg1
	beqi	a10, 2, .Lrg2
	beqi	a10, 3, .Lrg3
	beqi	a10, 4, .Lrg4
	/* any nvec: a11 byte offset, a13 tap row */
.Lrgn_top:
	sub	a10, a3, a7
	bgei	a10, 1, .Lrg_end
	extui	a10, a3, 15, 7
	l32i	a11, a2, 28
	slli	a11, a11, 4
	mull	a10, a10, a11
	l32i	a13, a2, 24
	add	a13, a13, a10
	extui	a11, a3, 22, 9
	slli	a11, a11, 1
	RSG_PLANEN 16, a8
	RSG_PLANEN 20, a9
	add	a3, a3, a4
	addi	a6, a6, -1
	bnez	a6, .Lrgn_top
.Lrg_end:
	RSG_END

.Lrg1:
	loop	a6, .Lrg1_end
	sub	a10, a3, a7
	bgei	a10, 1, .Lrg1_out
	extui	a10, a3, 15, 7
	slli	a10, a10, 4
	add	a10, a10, a15
	ee.vld.128.ip	q5, a10, 16
	extui	a11, a3, 22, 9
	slli	a11, a11, 1
	RSG_PLANE1 a12, a8
	RSG_PLANE1 a13, a9
	add	a3, a3, a4
.Lrg1_end:
	nop
.Lrg1_out:
	RSG_END

.Lrg2:
	loop	a6, .Lrg2_end
	sub	a10, a3, a7
	bgei	a10, 1, .Lrg2_out
	extui	a10, a3, 15, 7
	slli	a10, a10, 5
	add	a10, a10, a15
	ee.vld.128.ip	q5, a10, 16
	ee.vld.128.ip	q6, a10, 16
	extui	a11, a3, 22, 9
	slli	a11, a11, 1
	RSG_PLANE2 a12, a8
	RSG_PLANE2 a13, a9
	add	a3, a3, a4
.Lrg2_end:
	nop
.Lrg2_out:
	RSG_END

.Lrg3:
	loop	a6, .Lrg3_end
	sub	a10, a3, a7
	bgei	a10, 1, .Lrg3_out
	extui	a10, a3, 15, 7
	addx2	a10, a10, a10
	slli	a10, a10, 4
	add	a10, a10, a15
	ee.vld.128.ip	q5, a10, 16
	ee.vld.128.ip	q6, a10, 16
	ee.vld.128.ip	q7, a10, 16
	extui	a11, a3, 22, 9
	slli	a11, a11, 1
	RSG_PLANE3 a12, a8
	RSG_PLANE3 a13, a9
	add	a3, a3, a4
.Lrg3_end:
	nop
.Lrg3_out:
	RSG_END

.Lrg4:
	loop	a6, .Lrg4_end
	sub	a10, a3, a7
	bgei	a10, 1, .Lrg4_out
	extui	a10, a3, 15, 7
	slli	a10, a10, 6
	add	a10, a10, a15
	ee.vld.128.ip	q5, a10, 16
	ee.vld.128.ip	q6, a10, 16
	ee.vld.128.ip	q7, a10, 16
	ee.vld.128.ip	q0, a10, 16
	extui	a11, a3, 22, 9
	slli	a11, a11, 1
	RSG_PLANE4 a12, a8
	RSG_PLANE4 a13, a9
	add	a3, a3, a4
.Lrg4_end:
	nop
.Lrg4_out:
	RSG_END
	.size	zdsp_rs_run, . - zdsp_rs_run
