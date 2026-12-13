/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The 16 bit FFT on the ESP32-P4's vector unit (PIE v2.1; the C model: fft16.c, the S3 kernel: esp-dsp's
 * aes3 one, fft16_s3pie.c). The callers have the unit enabled and interrupts off (zdsp_vec_begin()).
 *
 * void zdsp_fft16_run(int16_t *data, uint32_t points, const int16_t *table);
 *   points a power of two, 8 or more (fewer run the model); data and table 16 byte aligned.
 *
 * The algorithm and arithmetic are esp-dsp's dsps_fft2r_sc16_arp4_ (modules/fft/fixed), which is
 * bit for bit the model for what it computes: four butterflies a vector (the stages of span 4 points and
 * more, one twiddle a group), then the span 2 stage on two groups a step and the span 1 stage on four
 * butterflies a step. The multiply by the twiddle is esp.cmul.s16 in its two halves, the top input times
 * 32767 is a vmul, both shifted down 16 (SAR), the sum and difference saturate. What esp-dsp's kernel
 * gets wrong on the P4 is the loops: its last stage runs one step short from 16 points on, and it runs
 * hardware loops of count 1 (the span 4 stage, the last two stages at 8 points), after which the next loop
 * runs once (doc/dev/_chips/02-p4.md). Here a loop of count 1 is straight code, and the last stage's count
 * is points / 8.
 */

#include <zsdr/zsdr_place.h>

	ZSDR_ASM_SECTION(PACED_SAMPLE, zdsp_fft16_run)
	.align	2
	.global	zdsp_fft16_run
	.type	zdsp_fft16_run, @function

/*
 * Four butterflies of one group of a stage of span 4 points or more: q5 the twiddle in every complex lane,
 * a5 the bottom inputs, a4 the top ones. The loop end label is before the last instruction.
 */
	.macro	STAGE_BODY end
	esp.vld.128.ip	q0, a5, 0
	esp.vld.128.ip	q2, a4, 0
	esp.cmul.s16	q1, q5, q0, 2
	esp.vmul.s16	q2, q2, q6
	esp.cmul.s16	q1, q5, q0, 3
	esp.vsub.s16	q3, q2, q1
	esp.vadd.s16.st.incp	q3, a5, q4, q2, q1
\end:
	esp.vst.128.ip	q4, a4, 16
	.endm

/* The span 2 stage on two groups (their twiddles in the lanes of q2): 8 points from a4, twiddles from a3. */
	.macro	SPAN2_BODY end
	esp.vldbc.32.ip	q2, a3, 4
	esp.vldbc.32.ip	q7, a3, 4
	esp.vunzip.32	q2, q7
	esp.vld.l.64.ip	q0, a4, 8
	esp.vld.l.64.ip	q1, a4, 8
	esp.vld.h.64.ip	q0, a4, 8
	esp.vld.h.64.ip	q1, a4, -24
	esp.vmul.s16	q0, q0, q6
	esp.cmul.s16	q3, q2, q1, 2
	esp.cmul.s16	q3, q2, q1, 3
	esp.vsub.s16	q4, q0, q3
	esp.vadd.s16	q5, q0, q3
	esp.vst.l.64.ip	q5, a4, 8
	esp.vst.l.64.ip	q4, a4, 8
	esp.vst.h.64.ip	q5, a4, 8
\end:
	esp.vst.h.64.ip	q4, a4, 8
	.endm

/* The span 1 stage: four butterflies of 8 points from a4, twiddles (one each) from a3. */
	.macro	SPAN1_BODY end
	esp.vld.128.ip	q0, a4, 16
	esp.vld.128.ip	q1, a4, -16
	esp.vld.128.ip	q2, a3, 16
	esp.vunzip.32	q0, q1
	esp.cmul.s16	q3, q2, q1, 2
	esp.vmul.s16	q0, q0, q6
	esp.cmul.s16	q3, q2, q1, 3
	esp.vsub.s16	q1, q0, q3
	esp.vadd.s16	q0, q0, q3
	esp.vzip.32	q0, q1
	esp.vst.128.ip	q0, a4, 16
\end:
	esp.vst.128.ip	q1, a4, 16
	.endm

/*
 * a0 data, a1 points then a loop count, a2 table, a3 table pointer, a4 top pointer, a5 bottom pointer,
 * t0 groups of the stage, t1 group, t3 count less 1, t4 first index of the group, t6 span (points)
 */
zdsp_fft16_run:
	li	t2, 8
	bltu	a1, t2, .Lmodel
	srli	t6, a1, 1
	li	t4, 16
	esp.movx.w.sar	t4
	addi	sp, sp, -16
	li	t4, 0x7fff
	sw	t4, 0(sp)
	mv	a3, sp
	esp.vldbc.16.ip	q6, a3, 0		/* 32767 in every lane */
	addi	sp, sp, 16
	li	t0, 1
.Lstage:
	li	t1, 0
	li	t4, 0
	mv	a3, a2
.Lgroup:
	esp.vldbc.32.ip	q5, a3, 4
	slli	t2, t4, 2
	add	a4, a0, t2
	slli	t2, t6, 2
	add	a5, a4, t2
	srli	a1, t6, 2
	addi	t3, a1, -1
	beqz	t3, .Lstage_one
	.balign	4				/* loop layout, doc/dev/_chips/02-p4.md */
	esp.lp.setup	0, a1, .Lstage_end
	STAGE_BODY	.Lstage_end
	j	.Lstage_next
.Lstage_one:
	STAGE_BODY	.Lstage_one_end
.Lstage_next:
	slli	t2, t6, 1
	add	t4, t4, t2
	addi	t1, t1, 1
	bne	t1, t0, .Lgroup
	slli	t0, t0, 1
	srli	t6, t6, 1
	li	t2, 2
	bgt	t6, t2, .Lstage

	srli	a1, t0, 1			/* points / 8 steps of each of the last two stages */
	mv	a3, a2
	mv	a4, a0
	addi	t3, a1, -1
	beqz	t3, .Lspan2_one
	.balign	4
	esp.lp.setup	0, a1, .Lspan2_end
	SPAN2_BODY	.Lspan2_end
	j	.Lspan1
.Lspan2_one:
	SPAN2_BODY	.Lspan2_one_end
.Lspan1:
	srli	a1, t0, 1
	mv	a3, a2
	mv	a4, a0
	addi	t3, a1, -1
	beqz	t3, .Lspan1_one
	.balign	4
	esp.lp.setup	0, a1, .Lspan1_end
	SPAN1_BODY	.Lspan1_end
	ret
.Lspan1_one:
	SPAN1_BODY	.Lspan1_one_end
	ret
.Lmodel:
	tail	zdsp_fft16_run_c
	.size	zdsp_fft16_run, . - zdsp_fft16_run
