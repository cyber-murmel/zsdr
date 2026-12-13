/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Vector kernels (ESP32-S3 PIE) of the soft LoRa receiver (the generic ones are in the *_s3pie.S files of lib/dsp). Planar int16 data (I and Q apart), the
 * accumulator is ACCX (or QACC in lora_pie_wdot), 40 bits: no product sum overflows. The sums of lora_pie_wdot are rounded (+16384
 * in the QACC); the elementwise products of the dechirp are
 * floored (ee.vmul.s16). lora_pie_model.c has every kernel in C, bit for bit. The callers have the vector unit enabled
 * and interrupts off (zdsp_vec_begin()); no vector register lives across a call.
 *
 * uint64_t lora_pie_pkscan(const int16_t *x, uint32_t n);
 *   The strongest of n complex bins (interleaved int16, any alignment to 2 bytes, n >= 1): the low
 *   word of the result is its power re^2 + im^2 (capped at 2^31 - 1), the high word its index; the
 *   first of equal powers wins. A scalar loop without branches (conditional moves).
 *
 * uint64_t lora_pie_pkscanv(const int16_t *x, uint32_t n, uint32_t sum);
 *   The same result as lora_pie_pkscan, faster: x 16 byte aligned, n a multiple of 32, 0 < sum < 2^31 - 1
 *   the sum of all powers (zdsp_pow_sum). Pass 1: the power of every bin as the sum of two
 *   floored squares >> s (s from sum: the 16 bit lanes never saturate), lane maximum. Pass 2: the
 *   blocks of 32 bins that have a lane above max - 2 (the floors err by less than 2) are scanned
 *   exactly, as pkscan does; the strongest bin and every bin equal to it are in such a group.
 *
 * void lora_pie_wdot(const int16_t *xi, const int16_t *xq, const int16_t *row, uint32_t n,
 *                    int16_t *zi, int16_t *zq);
 *   The interpolator over a window: zi[k] = sat16((sum_{i<9} h[i] xi[k + i] + 16384) >> 15), zq likewise,
 *   for k < n (a multiple of 8). row: 16 byte aligned, 40 int16: 8 zeros, h[0..8] (the taps
 *   past the filter's zeros), zeros. zi, zq 16 byte aligned. xi, xq any alignment (the same),
 *   read up to 16 samples past the n + 8. Eight outputs a step in the QACC: per tap one funnel shifted
 *   data vector (ee.ld.128.usar + ee.src.q) times the broadcast tap, plus a rounding 16384, then
 *   ee.srcmb.s16.qacc by 15 (saturating): sat16((sum + 16384) >> 15), like the model.
 *
 * void lora_pie_dechirp(const int16_t *zi, const int16_t *zq, const int16_t *cc, const int16_t *cs,
 *                       int16_t *out, uint32_t n_up);
 *   out (interleaved re, im) = z * (cc - j cs) if up, else z * (cc + j cs), Q15, all 16 byte
 *   aligned. n_up = n | up << 31, n a multiple of 8 (six arguments are all the registers take).
 */

#include <zsdr/zsdr_place.h>
	ZSDR_ASM_SECTION(PACED_SAMPLE, lora_pie)
	.align	4
	.global	lora_pie_pkscan
	.type	lora_pie_pkscan, @function
lora_pie_pkscan:
	entry	a1, 16
	movi	a4, 0			/* best power */
	movi	a5, 0			/* its index */
	movi	a6, 0			/* index */
	movi	a9, -1
	srli	a9, a9, 1		/* 2^31 - 1 */
	beqz	a3, .Lpk_out		/* n = 0: a zero count would run the loop 2^32 times */
	loop	a3, .Lpk_end
	l16si	a7, a2, 0
	l16si	a8, a2, 2
	addi	a2, a2, 4
	mull	a7, a7, a7
	mull	a8, a8, a8
	add	a7, a7, a8
	minu	a7, a7, a9
	sub	a8, a4, a7
	movltz	a4, a7, a8
	movltz	a5, a6, a8
	addi	a6, a6, 1
.Lpk_end:
	nop
.Lpk_out:
	mov	a2, a4
	mov	a3, a5
	retw.n
	.size	lora_pie_pkscan, . - lora_pie_pkscan

	.align	4
	.global	lora_pie_pkscanv
	.type	lora_pie_pkscanv, @function
lora_pie_pkscanv:
	entry	a1, 16
	nsau	a5, a4			/* leading zeros of the sum */
	movi	a6, 17
	sub	a6, a6, a5		/* bits - 15 */
	movi	a7, 0
	max	a6, a6, a7
	ssr	a6			/* s */
	srli	a5, a3, 3		/* groups */
	ee.zero.q	q7
	mov	a8, a2
	loopnez	a5, .Lpv1_end
	ee.vld.128.ip	q0, a8, 16
	ee.vld.128.ip	q1, a8, 16
	ee.vunzip.16	q0, q1
	ee.vmul.s16	q2, q0, q0
	ee.vmul.s16	q3, q1, q1
	ee.vadds.s16	q2, q2, q3
	ee.vmax.s16	q7, q7, q2
.Lpv1_end:
	/* the maximum of the 8 lanes, a13 */
	ee.movi.32.a	q7, a9, 0
	ee.movi.32.a	q7, a10, 1
	ee.movi.32.a	q7, a11, 2
	ee.movi.32.a	q7, a12, 3
	sext	a13, a9, 15
	srai	a9, a9, 16
	max	a13, a13, a9
	sext	a9, a10, 15
	srai	a10, a10, 16
	max	a9, a9, a10
	max	a13, a13, a9
	sext	a9, a11, 15
	srai	a11, a11, 16
	max	a9, a9, a11
	max	a13, a13, a9
	sext	a9, a12, 15
	srai	a12, a12, 16
	max	a9, a9, a12
	max	a13, a13, a9
	addi	a13, a13, -2		/* a lane above this is a candidate */
	extui	a9, a13, 0, 16
	slli	a10, a13, 16
	or	a9, a9, a10
	ee.movi.32.q	q6, a9, 0
	ee.movi.32.q	q6, a9, 1
	ee.movi.32.q	q6, a9, 2
	ee.movi.32.q	q6, a9, 3
	/* pass 2 */
	movi	a13, 0
	srli	a5, a3, 5		/* blocks of 32 bins */
	movi	a4, 0			/* best power */
	movi	a14, 0			/* its index */
	movi	a15, 0			/* index of the group's first bin */
	movi	a12, -1
	srli	a12, a12, 1		/* 2^31 - 1 */
	mov	a8, a2
.Lpv2:
	/* 32 bins a pass: the four groups' lane maximum above the threshold, one test */
	ee.vld.128.ip	q0, a8, 16
	ee.vld.128.ip	q1, a8, 16
	ee.vunzip.16	q0, q1
	ee.vmul.s16	q2, q0, q0
	ee.vmul.s16	q3, q1, q1
	ee.vadds.s16	q2, q2, q3
	ee.vld.128.ip	q0, a8, 16
	ee.vld.128.ip	q1, a8, 16
	ee.vunzip.16	q0, q1
	ee.vmul.s16	q3, q0, q0
	ee.vmul.s16	q4, q1, q1
	ee.vadds.s16	q3, q3, q4
	ee.vmax.s16	q2, q2, q3
	ee.vld.128.ip	q0, a8, 16
	ee.vld.128.ip	q1, a8, 16
	ee.vunzip.16	q0, q1
	ee.vmul.s16	q3, q0, q0
	ee.vmul.s16	q4, q1, q1
	ee.vadds.s16	q3, q3, q4
	ee.vmax.s16	q2, q2, q3
	ee.vld.128.ip	q0, a8, 16
	ee.vld.128.ip	q1, a8, 16
	ee.vunzip.16	q0, q1
	ee.vmul.s16	q3, q0, q0
	ee.vmul.s16	q4, q1, q1
	ee.vadds.s16	q3, q3, q4
	ee.vmax.s16	q2, q2, q3
	ee.vcmp.gt.s16	q3, q2, q6
	ee.zero.accx
	ee.vmulas.s16.accx	q3, q3
	ee.srs.accx	a10, a13, 0	/* a13 is 0: the number of lanes above */
	bnez	a10, .Lpv_cand
.Lpv_next:
	addi	a15, a15, 32
	addi	a5, a5, -1
	bnez	a5, .Lpv2
	mov	a2, a4
	mov	a3, a14
	retw.n
.Lpv_cand:
	/* the block holds a candidate: its four groups of 8 bins one by one, the groups with a lane
	 * above the threshold exactly */
	addi	a9, a8, -128
	movi	a2, 4
	mov	a11, a15
.Lpv_g:
	ee.vld.128.ip	q0, a9, 16
	ee.vld.128.ip	q1, a9, 16
	ee.vunzip.16	q0, q1
	ee.vmul.s16	q2, q0, q0
	ee.vmul.s16	q3, q1, q1
	ee.vadds.s16	q2, q2, q3
	ee.vcmp.gt.s16	q3, q2, q6
	ee.zero.accx
	ee.vmulas.s16.accx	q3, q3
	ee.srs.accx	a10, a13, 0
	beqz	a10, .Lpv_gn
	addi	a10, a9, -32
	movi	a7, 8
.Lpv_bin:
	l16si	a6, a10, 0
	l16si	a3, a10, 2
	addi	a10, a10, 4
	mull	a6, a6, a6
	mull	a3, a3, a3
	add	a6, a6, a3
	minu	a6, a6, a12
	sub	a3, a4, a6
	movltz	a4, a6, a3
	movltz	a14, a11, a3
	addi	a11, a11, 1
	addi	a7, a7, -1
	bnez	a7, .Lpv_bin
	j	.Lpv_gd
.Lpv_gn:
	addi	a11, a11, 8
.Lpv_gd:
	addi	a2, a2, -1
	bnez	a2, .Lpv_g
	j	.Lpv_next
	.size	lora_pie_pkscanv, . - lora_pie_pkscanv

/*
 * uint32_t lora_pie_pkidx(const int16_t *x, uint32_t n, uint32_t sum);
 *   The index of the strongest of n complex bins (interleaved int16, 16 byte aligned, n a multiple of 8, 0 < sum <
 *   2^31 - 1 the sum of all powers) by one vector pass: the power of a bin is the sum of two floored squares >> s
 *   (s as in lora_pie_pkscanv: the 16 bit lanes never saturate), the strongest by that coarse power, the lowest
 *   index of equal ones. Bins whose powers differ by less than 2^(s+1) may be taken for each other (the detect
 *   state's peak: the power of the bin itself is read exactly afterwards).
 */
	.align	4
	.global	lora_pie_pkidx
	.type	lora_pie_pkidx, @function
lora_pie_pkidx:
	entry	a1, 16
	nsau	a5, a4			/* leading zeros of the sum */
	movi	a6, 17
	sub	a6, a6, a5		/* bits - 15 */
	movi	a7, 0
	max	a6, a6, a7
	ssr	a6			/* s */
	srli	a5, a3, 3		/* blocks of 8 bins */
	ee.zero.q	q7		/* the lane maxima */
	ee.zero.q	q6		/* the block of each lane's maximum */
	ee.zero.q	q5		/* the block number */
	movi	a8, 1
	slli	a9, a8, 16
	or	a8, a8, a9
	ee.movi.32.q	q4, a8, 0
	ee.movi.32.q	q4, a8, 1
	ee.movi.32.q	q4, a8, 2
	ee.movi.32.q	q4, a8, 3	/* 1 in every lane */
	mov	a8, a2
	loopnez	a5, .Lpi_end
	ee.vld.128.ip	q0, a8, 16
	ee.vld.128.ip	q1, a8, 16
	ee.vunzip.16	q0, q1
	ee.vmul.s16	q2, q0, q0
	ee.vmul.s16	q3, q1, q1
	ee.vadds.s16	q2, q2, q3
	ee.vcmp.gt.s16	q3, q2, q7	/* lanes above their maximum so far */
	ee.vmax.s16	q7, q7, q2
	ee.andq	q0, q3, q5
	ee.notq	q1, q3
	ee.andq	q1, q1, q6
	ee.orq	q6, q0, q1
	ee.vadds.s16	q5, q5, q4
.Lpi_end:
	/* the best lane: key = (maximum << 16) - bin over the 8 lanes, in a2; the low 16 bits of the largest are
	 * 65536 - bin. Word i of the two vectors holds lanes 2i (low half) and 2i + 1. */
	movi	a2, 0
	.macro PI_WORD i
	ee.movi.32.a	q7, a8, \i
	ee.movi.32.a	q6, a9, \i
	sext	a11, a8, 15
	extui	a12, a9, 0, 16
	slli	a12, a12, 3
	addi	a12, a12, 2 * \i
	slli	a11, a11, 16
	sub	a11, a11, a12
	max	a2, a2, a11
	srai	a11, a8, 16
	srli	a12, a9, 16
	slli	a12, a12, 3
	addi	a12, a12, 2 * \i + 1
	slli	a11, a11, 16
	sub	a11, a11, a12
	max	a2, a2, a11
	.endm
	PI_WORD	0
	PI_WORD	1
	PI_WORD	2
	PI_WORD	3
	neg	a2, a2
	extui	a2, a2, 0, 16
	retw.n
	.size	lora_pie_pkidx, . - lora_pie_pkidx

	.align	4
	.global	lora_pie_wdot
	.type	lora_pie_wdot, @function
/* a2 xi, a3 xq, a4 row, a5 n, a6 zi, a7 zq; a12 outputs a class, a13 classes left */
lora_pie_wdot:
	entry	a1, 32
	srli	a12, a5, 3		/* groups of 8 outputs */
	movi	a8, 15
	movi	a15, -14		/* back to the next tap's address */
	movi	a9, 0x0001
	slli	a10, a9, 16
	or	a9, a9, a10		/* 1 in every lane */
	ee.movi.32.q	q5, a9, 0
	ee.movi.32.q	q5, a9, 1
	ee.movi.32.q	q5, a9, 2
	ee.movi.32.q	q5, a9, 3
	movi	a9, 0x4000
	slli	a10, a9, 16
	or	a9, a9, a10		/* 16384, the rounding */
	ee.movi.32.q	q6, a9, 0
	ee.movi.32.q	q6, a9, 1
	ee.movi.32.q	q6, a9, 2
	ee.movi.32.q	q6, a9, 3
	beqz	a12, .Lw_done
.macro WPLANE x, z
	mov	a9, \x
	mov	a10, \z
	mov	a11, a12
1:
	ee.zero.qacc
	mov	a13, a9
	addi	a14, a4, 16
	ee.vldbc.16.ip	q3, a14, 2
	ee.ld.128.usar.ip	q0, a13, 16
	ee.ld.128.usar.xp	q1, a13, a15
	ee.src.q	q2, q0, q1
	ee.ld.128.usar.ip	q0, a13, 16
	ee.ld.128.usar.xp	q1, a13, a15
	ee.vmulas.s16.qacc.ldbc.incp	q4, a14, q2, q3
	ee.src.q	q7, q0, q1
	ee.ld.128.usar.ip	q0, a13, 16
	ee.ld.128.usar.xp	q1, a13, a15
	ee.vmulas.s16.qacc.ldbc.incp	q3, a14, q7, q4
	ee.src.q	q2, q0, q1
	ee.ld.128.usar.ip	q0, a13, 16
	ee.ld.128.usar.xp	q1, a13, a15
	ee.vmulas.s16.qacc.ldbc.incp	q4, a14, q2, q3
	ee.src.q	q7, q0, q1
	ee.ld.128.usar.ip	q0, a13, 16
	ee.ld.128.usar.xp	q1, a13, a15
	ee.vmulas.s16.qacc.ldbc.incp	q3, a14, q7, q4
	ee.src.q	q2, q0, q1
	ee.ld.128.usar.ip	q0, a13, 16
	ee.ld.128.usar.xp	q1, a13, a15
	ee.vmulas.s16.qacc.ldbc.incp	q4, a14, q2, q3
	ee.src.q	q7, q0, q1
	ee.ld.128.usar.ip	q0, a13, 16
	ee.ld.128.usar.xp	q1, a13, a15
	ee.vmulas.s16.qacc.ldbc.incp	q3, a14, q7, q4
	ee.src.q	q2, q0, q1
	ee.ld.128.usar.ip	q0, a13, 16
	ee.ld.128.usar.xp	q1, a13, a15
	ee.vmulas.s16.qacc.ldbc.incp	q4, a14, q2, q3
	ee.src.q	q7, q0, q1
	ee.ld.128.usar.ip	q0, a13, 16
	ee.ld.128.usar.xp	q1, a13, a15
	ee.vmulas.s16.qacc.ldbc.incp	q3, a14, q7, q4
	ee.src.q	q2, q0, q1
	ee.vmulas.s16.qacc.ldbc.incp	q4, a14, q2, q3
	ee.vmulas.s16.qacc	q5, q6
	ee.srcmb.s16.qacc	q7, a8, 0
	ee.vst.128.ip	q7, a10, 16
	addi	a9, a9, 16
	addi	a11, a11, -1
	bnez	a11, 1b
.endm
	WPLANE	a2, a6
	WPLANE	a3, a7
.Lw_done:
	retw.n
	.size	lora_pie_wdot, . - lora_pie_wdot

	.align	4
	.global	lora_pie_dechirp
	.type	lora_pie_dechirp, @function
/* a2 zi, a3 zq, a4 cc, a5 cs, a6 out, a7 n_up */
lora_pie_dechirp:
	entry	a1, 32
	srli	a8, a7, 31
	slli	a7, a7, 1
	srli	a7, a7, 4
	ssai	15
	beqz	a8, .Ld_down
	loopnez	a7, .Ld_up_end
	ee.vld.128.ip	q0, a2, 16	/* zr */
	ee.vld.128.ip	q1, a3, 16	/* zi */
	ee.vld.128.ip	q2, a4, 16	/* c */
	ee.vld.128.ip	q3, a5, 16	/* s */
	ee.vmul.s16	q4, q0, q2
	ee.vmul.s16	q5, q1, q3
	ee.vadds.s16	q4, q4, q5	/* zr c + zi s */
	ee.vmul.s16	q5, q1, q2
	ee.vmul.s16	q6, q0, q3
	ee.vsubs.s16	q5, q5, q6	/* zi c - zr s */
	ee.vzip.16	q4, q5
	ee.vst.128.ip	q4, a6, 16
	ee.vst.128.ip	q5, a6, 16
.Ld_up_end:
	retw.n
.Ld_down:
	loopnez	a7, .Ld_down_end
	ee.vld.128.ip	q0, a2, 16
	ee.vld.128.ip	q1, a3, 16
	ee.vld.128.ip	q2, a4, 16
	ee.vld.128.ip	q3, a5, 16
	ee.vmul.s16	q4, q0, q2
	ee.vmul.s16	q5, q1, q3
	ee.vsubs.s16	q4, q4, q5	/* zr c - zi s */
	ee.vmul.s16	q5, q0, q3
	ee.vmul.s16	q6, q1, q2
	ee.vadds.s16	q5, q5, q6	/* zr s + zi c */
	ee.vzip.16	q4, q5
	ee.vst.128.ip	q4, a6, 16
	ee.vst.128.ip	q5, a6, 16
.Ld_down_end:
	retw.n
	.size	lora_pie_dechirp, . - lora_pie_dechirp

/*
 * void lora_pie_dechirp_u(const int16_t *xi, const int16_t *xq, const int16_t *cc, const int16_t *cs,
 *                         int16_t *out, uint32_t n_up);
 *   lora_pie_dechirp on samples that are not 16 byte aligned: the chip ring read in place, no
 *   interpolation (the detect windows sit on a whole chip, where the interpolator's phase 0 is the
 *   identity). xi, xq any alignment (the same for both), read up to 8 samples past the n; cc, cs, out 16
 *   byte aligned; n a multiple of 8. The same products as lora_pie_dechirp (fused loads and funnel shifts).
 */
	.align	4
	.global	lora_pie_dechirp_u
	.type	lora_pie_dechirp_u, @function
lora_pie_dechirp_u:
	entry	a1, 32
	srli	a8, a7, 31
	slli	a7, a7, 1
	srli	a7, a7, 4
	ssai	15
	ee.ld.128.usar.ip	q0, a2, 16	/* xi, first block */
	ee.ld.128.usar.ip	q7, a3, 16	/* xq, first block */
	beqz	a8, .Ldu_down
	loopnez	a7, .Ldu_up_end
	ee.ld.128.usar.ip	q1, a2, 16
	ee.src.q.qup	q2, q0, q1	/* zr */
	ee.ld.128.usar.ip	q3, a3, 16
	ee.src.q.qup	q4, q7, q3	/* zi */
	ee.vld.128.ip	q5, a4, 16	/* c */
	ee.vld.128.ip	q6, a5, 16	/* s */
	ee.vmul.s16	q1, q2, q5
	ee.vmul.s16	q3, q4, q6
	ee.vadds.s16	q1, q1, q3	/* zr c + zi s */
	ee.vmul.s16	q3, q4, q5
	ee.vmul.s16	q2, q2, q6
	ee.vsubs.s16	q3, q3, q2	/* zi c - zr s */
	ee.vzip.16	q1, q3
	ee.vst.128.ip	q1, a6, 16
	ee.vst.128.ip	q3, a6, 16
.Ldu_up_end:
	retw.n
.Ldu_down:
	loopnez	a7, .Ldu_down_end
	ee.ld.128.usar.ip	q1, a2, 16
	ee.src.q.qup	q2, q0, q1
	ee.ld.128.usar.ip	q3, a3, 16
	ee.src.q.qup	q4, q7, q3
	ee.vld.128.ip	q5, a4, 16
	ee.vld.128.ip	q6, a5, 16
	ee.vmul.s16	q1, q2, q5
	ee.vmul.s16	q3, q4, q6
	ee.vsubs.s16	q1, q1, q3	/* zr c - zi s */
	ee.vmul.s16	q3, q4, q5
	ee.vmul.s16	q2, q2, q6
	ee.vadds.s16	q3, q3, q2	/* zi c + zr s */
	ee.vzip.16	q1, q3
	ee.vst.128.ip	q1, a6, 16
	ee.vst.128.ip	q3, a6, 16
.Ldu_down_end:
	retw.n
	.size	lora_pie_dechirp_u, . - lora_pie_dechirp_u
