/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Front end and halfband decimator kernels (ESP32-S3 PIE) of the DSP library (lib/dsp), see rs_s3pie.S for the conventions; the C model is
 * fe.c. The callers have the vector unit enabled and interrupts off (zdsp_vec_begin()).
 */

#include <zsdr/zsdr_place.h>

/*
 * void zdsp_fe_run(const struct zdsp_fe_run *job);  (struct in zdsp/fe.h)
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
	ZSDR_ASM_SECTION(PACED_SAMPLE, zdsp_fe)
	.align	4
	.global	zdsp_fe_run
	.type	zdsp_fe_run, @function
zdsp_fe_run:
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
	.size	zdsp_fe_run, . - zdsp_fe_run

/*
 * void zdsp_fe_hb(const struct zdsp_fe_hb_job *job);  (struct and arithmetic in zdsp/fe.h)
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
	.global	zdsp_fe_hb
	.type	zdsp_fe_hb, @function
/* a3 x (then the tap pointer), a4 blocks (then 15), a5 e, a6 o, a7 groups, a8 ein, a9 oin, a10 out,
 * a12 the dummy load's address, a13 the vector pointer, a14 8, a15 4 */
zdsp_fe_hb:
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
	.size	zdsp_fe_hb, . - zdsp_fe_hb
