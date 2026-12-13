/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Vector kernels (ESP32-S3 PIE) of the generic int16 DSP (lib/sdrdsp): the input resampler, the front end,
 * the halfband decimator, the plane copy and the power sum. Planar int16 data (I and Q apart), the
 * accumulator is ACCX, 40 bits: no product sum overflows. The sums of the resampler (sdr_pie_rs, _rs_g) are
 * floored (ACCX shifted by 15: a mean of half an LSB less, saves two instructions a plane); the elementwise
 * products of the front end are floored (ee.vmul.s16). sdrdsp_pie_model.c has every kernel in C, bit for bit.
 * The callers have the vector unit enabled and interrupts off (sdr_pie_begin()); no vector register lives
 * across a call.
 *
 * void sdr_pie_rs(const int16_t *xi, const int16_t *xq, const int16_t *h, uint32_t nvec,
 *                 int16_t *oi, int16_t *oq);
 *   One output of the input resampler: oi = sat16((sum h[n] xi[n]) >> 15) (floored), oq likewise, over
 *   8 nvec taps. xi, xq: any alignment (the same for both), reads up to one vector past the taps.
 *   h: 16 byte aligned, zero past the taps.
 *
 * void sdr_pie_rs_g(struct sdr_pie_rsg *job): resampler outputs in a row, see below.
 */

#include <zsdr/zsdr_place.h>
	ZSDR_ASM_SECTION(PACED_SAMPLE, sdr_pie)
	.align	4
	.global	sdr_pie_rs
	.type	sdr_pie_rs, @function
sdr_pie_rs:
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
	.size	sdr_pie_rs, . - sdr_pie_rs

/*
 * void sdr_pie_rs_g(struct sdr_pie_rsg *job);  (struct in zsdr/sdrdsp.h)
 *   The resampler's outputs in a row, the positions worked out here. A position is one word: the
 *   input index mod 1024 in bits 22 to 31, the fraction in bits 0 to 21; output k is at pos, its
 *   tap phase is the fraction rounded to 1/128 (0 to 128), the history index is the index mod 512.
 *   The kernel works on pos + 2^14, where the phase is bits 15 to 21 and a phase of 128 is the
 *   next position at phase 0 (the tap rows 0 and 128 are shifted copies: the same sum). Then pos += step. It stops after nmax outputs or when
 *   (int32)(pos - pmax) > 0 (the callers keep the span of a call below 512 samples). Taps 8 nvec,
 *   as sdr_pie_rs. The data vectors come through the fused load and funnel shift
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
	.global	sdr_pie_rs_g
	.type	sdr_pie_rs_g, @function
sdr_pie_rs_g:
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
	.size	sdr_pie_rs_g, . - sdr_pie_rs_g

/*
 * void sdr_pie_fe(const struct sdr_pie_fe *job);  (struct in zsdr/sdrdsp.h)
 *   The front end on blocks of 8 samples: iq (interleaved int16, 4 byte aligned, any alignment
 *   to a vector) to the planes hbi and hbq (16 byte aligned, every block written again `mirror` samples
 *   on, the history's 512 or 0): x less the DC (saturating), clamped to the range whose gain does not overflow,
 *   times the gain (Q8, SAR 8, floored), rotated by exp(-j phi) with phi = the block's phase
 *   (table lookup, a broadcast phasor) + the 8 sample phases within the block (a vector of
 *   phasors), Q inverted. The constants (each 8 lanes, 16 byte aligned): XLP, XLN, KI, KQ, G,
 *   C8, S8. The rotation is skipped when bit 1 of flags is 0, Q is inverted when bit 0 is 1.
 *   Reads past the end: the realigning loads fetch the vector after the one holding the last
 *   sample, so up to 16 bytes (12 beyond the last sample's own vector pair) past iq + 4 * 8 *
 *   blocks are read and their values dropped. The caller keeps that memory mapped (the S3 maps
 *   whole 16 byte lines, so only an iq buffer ending at the end of a memory region would fault).
 */
	.align	4
	.global	sdr_pie_fe
	.type	sdr_pie_fe, @function
sdr_pie_fe:
	entry	a1, 32
	l32i	a3, a2, 0		/* iq */
	l32i	a4, a2, 4		/* blocks */
	l32i	a5, a2, 8		/* hbi */
	l32i	a6, a2, 12		/* hbq */
	l32i	a7, a2, 16		/* flags */
	l32i	a8, a2, 20		/* phase of the first block */
	l32i	a9, a2, 24		/* phase step a block */
	l32i	a10, a2, 28		/* cos table, 1024 int16 */
	l32i	a11, a2, 32		/* constants */
	l32i	a2, a2, 36		/* the mirror's offset, samples */
	slli	a2, a2, 1		/* bytes */
	beqz	a4, .Lfe_done
	movi	a14, 1
	slli	a14, a14, 21
	ee.ld.128.usar.ip	q0, a3, 16
.Lfe_blk:
	ee.ld.128.usar.ip	q1, a3, 16
	ee.src.q.qup	q2, q0, q1
	ee.ld.128.usar.ip	q1, a3, 16
	ee.src.q.qup	q3, q0, q1
	ee.vunzip.16	q2, q3			/* q2: I of the 8 samples, q3: Q */
	mov	a12, a11
	ee.vld.128.ip	q4, a12, 16		/* XLP */
	ee.vld.128.ip	q5, a12, 16		/* XLN */
	ee.vld.128.ip	q6, a12, 16		/* KI: the DC */
	ee.vld.128.ip	q7, a12, 16		/* KQ */
	ee.vsubs.s16	q2, q2, q6		/* x - dc (saturating), then the range of the gain */
	ee.vsubs.s16	q3, q3, q7
	ee.vmin.s16	q2, q2, q4
	ee.vmin.s16	q3, q3, q4
	ee.vmax.s16	q2, q2, q5
	ee.vmax.s16	q3, q3, q5
	ssai	8
	ee.vld.128.ip	q4, a12, 16		/* G */
	ee.vmul.s16	q2, q2, q4
	ee.vmul.s16	q3, q3, q4
	bbci	a7, 1, .Lfe_nonco
	ssai	15
	ee.vld.128.ip	q4, a12, 16		/* C8 */
	ee.vld.128.ip	q5, a12, 16		/* S8 */
	ee.vmul.s16	q6, q2, q4
	ee.vmul.s16	q7, q3, q5
	ee.vadds.s16	q6, q6, q7		/* yr = I C + Q S */
	ee.vmul.s16	q7, q3, q4
	ee.vmul.s16	q4, q2, q5
	ee.vsubs.s16	q7, q7, q4		/* yi = Q C - I S */
	add	a13, a8, a14
	srli	a13, a13, 22
	extui	a13, a13, 0, 10
	addi	a15, a13, -256
	extui	a15, a15, 0, 10
	addx2	a13, a13, a10
	addx2	a15, a15, a10
	ee.vldbc.16.ip	q4, a13, 0		/* cos of the block phase */
	ee.vldbc.16.ip	q5, a15, 0		/* sin */
	ee.vmul.s16	q2, q6, q4
	ee.vmul.s16	q3, q7, q5
	ee.vadds.s16	q2, q2, q3		/* zr */
	ee.vmul.s16	q3, q7, q4
	ee.vmul.s16	q4, q6, q5
	ee.vsubs.s16	q3, q3, q4		/* zi */
	add	a8, a8, a9
.Lfe_nonco:
	bbci	a7, 0, .Lfe_noinv
	ee.zero.q	q4
	ee.vsubs.s16	q3, q4, q3
.Lfe_noinv:
	add	a13, a5, a2
	add	a15, a6, a2
	ee.vst.128.ip	q2, a13, 0
	ee.vst.128.ip	q3, a15, 0
	ee.vst.128.ip	q2, a5, 16
	ee.vst.128.ip	q3, a6, 16
	addi	a4, a4, -1
	bnez	a4, .Lfe_blk
.Lfe_done:
	retw.n
	.size	sdr_pie_fe, . - sdr_pie_fe

/*
 * void sdr_pie_cp(const int16_t *si, const int16_t *sq, int16_t *di, int16_t *dq, uint32_t n);
 *   n blocks of 8 samples of two planes (all four pointers 16 byte aligned) to di and dq, and again
 *   at di + 512 and dq + 512 samples (the receiver's mirrored history, HBUF).
 */
	.align	4
	.global	sdr_pie_cp
	.type	sdr_pie_cp, @function
sdr_pie_cp:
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
	.size	sdr_pie_cp, . - sdr_pie_cp

/*
 * void sdr_pie_hb(const struct sdr_pie_hb_job *job);  (struct and arithmetic in zsdr/sdrdsp.h)
 *   The halfband decimator on raw samples, I and Q interleaved (a vector is 4 complex samples).
 *   Step 1: per block of 8 input samples two funnel shifted vectors and ee.vunzip.32: the 4 even
 *   samples to e, the 4 odd ones to o. Step 2: per group of 4 outputs the 4 vectors of the even
 *   scratch (16 complex samples from ein + 16 g bytes) are held in q0 to q3; tap e (1 to 12) is the
 *   window at an offset of e samples, a funnel shift of two of them by 4 e bytes (the SAR comes from a
 *   dummy ee.ld.128.usar load whose address steps by 4, by 8 across the offsets 4, 8 that are plain
 *   vectors): load, shift, multiply-accumulate with the next tap broadcast (ee.vldbc), 3 instructions
 *   or 1. The centre tap is the odd scratch at an offset of 2 samples. The 13 products of a vector
 *   sum in the QACC (4 outputs, I and Q), floored by 15, saturated, stored.
 */
	.align	4
	.global	sdr_pie_hb
	.type	sdr_pie_hb, @function
/* a3 x (then the tap pointer), a4 blocks (then 15), a5 e, a6 o, a7 groups, a8 ein, a9 oin, a10 out,
 * a12 the dummy load's address, a13 the vector pointer, a14 8, a15 4 */
sdr_pie_hb:
	entry	a1, 32
	l32i	a3, a2, 0		/* x */
	l32i	a4, a2, 4		/* nb */
	l32i	a5, a2, 8		/* e */
	l32i	a6, a2, 12		/* o */
	l32i	a7, a2, 16		/* ng */
	l32i	a8, a2, 20		/* ein */
	l32i	a9, a2, 24		/* oin */
	l32i	a10, a2, 28		/* out */
	beqz	a4, .Lhb_fir
	ee.ld.128.usar.ip	q0, a3, 16
	addi	a11, a4, -1
	loopnez	a11, .Lhb_unz
	ee.ld.128.usar.ip	q1, a3, 16
	ee.src.q.qup	q2, q0, q1
	ee.ld.128.usar.ip	q1, a3, 16
	ee.src.q.qup	q3, q0, q1
	ee.vunzip.32	q2, q3			/* q2: the 4 even samples, q3: the 4 odd ones */
	ee.vst.128.ip	q2, a5, 16
	ee.vst.128.ip	q3, a6, 16
.Lhb_unz:
	/* the last block: its third vector is read only when x is not 16 byte aligned (it holds the last
	 * samples then); an aligned x would read 16 bytes past the input, and the shift is 0 */
	ee.ld.128.usar.ip	q1, a3, 16
	ee.src.q.qup	q2, q0, q1
	extui	a11, a3, 0, 4
	beqz	a11, .Lhb_noload
	ee.ld.128.usar.ip	q1, a3, 16
.Lhb_noload:
	ee.src.q.qup	q3, q0, q1
	ee.vunzip.32	q2, q3
	ee.vst.128.ip	q2, a5, 16
	ee.vst.128.ip	q3, a6, 16
.Lhb_fir:
	beqz	a7, .Lhb_done
	movi	a4, 15
	movi	a14, 8
	movi	a15, 4
.Lhb_group:
	l32i	a3, a2, 32		/* the taps */
	ee.zero.qacc
	mov	a13, a8
	ee.vld.128.ip	q0, a13, 16
	ee.vld.128.ip	q1, a13, 16
	ee.vld.128.ip	q2, a13, 16
	ee.vld.128.ip	q3, a13, 16
	addi	a12, a8, 4
	ee.vldbc.16.ip	q4, a3, 2
	ee.ld.128.usar.xp	q6, a12, a15	/* shift 1: SAR = 4 e */
	ee.src.q	q6, q0, q1
	ee.vmulas.s16.qacc.ldbc.incp	q5, a3, q6, q4
	ee.ld.128.usar.xp	q6, a12, a15	/* shift 2: SAR = 4 e */
	ee.src.q	q6, q0, q1
	ee.vmulas.s16.qacc.ldbc.incp	q4, a3, q6, q5
	ee.ld.128.usar.xp	q6, a12, a14	/* shift 3: SAR = 4 e */
	ee.src.q	q6, q0, q1
	ee.vmulas.s16.qacc.ldbc.incp	q5, a3, q6, q4
	ee.vmulas.s16.qacc.ldbc.incp	q4, a3, q1, q5
	ee.ld.128.usar.xp	q6, a12, a15	/* shift 5: SAR = 4 e */
	ee.src.q	q6, q1, q2
	ee.vmulas.s16.qacc.ldbc.incp	q5, a3, q6, q4
	ee.ld.128.usar.xp	q6, a12, a15	/* shift 6: SAR = 4 e */
	ee.src.q	q6, q1, q2
	ee.vmulas.s16.qacc.ldbc.incp	q4, a3, q6, q5
	ee.ld.128.usar.xp	q6, a12, a14	/* shift 7: SAR = 4 e */
	ee.src.q	q6, q1, q2
	ee.vmulas.s16.qacc.ldbc.incp	q5, a3, q6, q4
	ee.vmulas.s16.qacc.ldbc.incp	q4, a3, q2, q5
	ee.ld.128.usar.xp	q6, a12, a15	/* shift 9: SAR = 4 e */
	ee.src.q	q6, q2, q3
	ee.vmulas.s16.qacc.ldbc.incp	q5, a3, q6, q4
	ee.ld.128.usar.xp	q6, a12, a15	/* shift 10: SAR = 4 e */
	ee.src.q	q6, q2, q3
	ee.vmulas.s16.qacc.ldbc.incp	q4, a3, q6, q5
	ee.ld.128.usar.xp	q6, a12, a14	/* shift 11: SAR = 4 e */
	ee.src.q	q6, q2, q3
	ee.vmulas.s16.qacc.ldbc.incp	q5, a3, q6, q4
	ee.vmulas.s16.qacc.ldbc.incp	q4, a3, q3, q5
	/* the centre tap: the odd scratch at an offset of 2 samples */
	mov	a13, a9
	ee.vld.128.ip	q0, a13, 16
	ee.vld.128.ip	q1, a13, 16
	addi	a12, a9, 8
	ee.ld.128.usar.xp	q6, a12, a15
	ee.src.q	q6, q0, q1
	ee.vmulas.s16.qacc	q6, q4
	ee.srcmb.s16.qacc	q7, a4, 0
	ee.vst.128.ip	q7, a10, 16
	addi	a8, a8, 16
	addi	a9, a9, 16
	addi	a7, a7, -1
	bnez	a7, .Lhb_group
.Lhb_done:
	retw.n
	.size	sdr_pie_hb, . - sdr_pie_hb

/*
 * uint32_t sdr_pie_powsum(const int16_t *x, uint32_t n);
 *   the sum of the squares of the 2 n int16 (16 byte aligned, n a multiple of 4), exact up to
 *   2^31 - 1 and that from there on (ee.srs.accx saturates).
 */
	.align	4
	.global	sdr_pie_powsum
	.type	sdr_pie_powsum, @function
sdr_pie_powsum:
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
	.size	sdr_pie_powsum, . - sdr_pie_powsum
