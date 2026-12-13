/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The Viterbi trellis of flrc_fec.c on the ESP32-S3 vector unit (PIE), bit for bit what
 * trellis_steps_model() in flrc_fec.c computes. The 64 path metrics are int16 (ee.vadds saturates,
 * the twin would wrap: they agree while a metric stays below 0x7FFF, which flrc_fec.c guarantees
 * with 0x4000 + 2 per step and a bound on the steps), eight states a vector, kept as the even-numbered
 * (E) and the odd-numbered (O) states apart: butterfly j joins E[j] and O[j] to the next states j
 * and j + 32. The caller has the vector unit enabled and interrupts off (zdsp_vec_begin()).
 *
 * void flrc_fec_pie_steps(int16_t *work, const uint8_t *sel, uint32_t steps, uint64_t *surv,
 *                         const void *tab);
 *   work: 256 bytes, 16 byte aligned: E0 O0 E1 O1 E2 O2 E3 O3 (the metrics, chunk k holding the
 *         butterflies 8k to 8k + 7), then 128 bytes of scratch.
 *   sel: per step the index 0 to 8 of the received pair (see flrc_fec.c); surv: per step the two
 *         words of the survivor bits, bit s of the 64 for the next state s (1: the odd
 *         predecessor won, strictly cheaper); tab: 9 x 128 bytes (per sel: S0 C0 S1 C1 S2 C2 S3
 *         C3, the branch costs straight and crossed), then the 8 lane weights 1, 2, 4 .. 128.
 * Per step: four chunks of E + S, O + C, E + C, O + S, the minima (the next metrics of the states
 * j and j + 32), the comparisons packed to bits (ee.vmulas of the all ones lanes with the weights,
 * read from ACCX), then ee.vunzip.16 turns the 64 next metrics (low half, high half) back into
 * E and O.
 */

#include <zsdr/zsdr_place.h>

	ZSDR_ASM_SECTION(SAMPLE, flrc_fec_pie)
	.align	4
	.global	flrc_fec_pie_steps
	.type	flrc_fec_pie_steps, @function
flrc_fec_pie_steps:
	entry	a1, 16
	beqz	a4, .Lfp_out
	addi	a15, a6, 1152		/* the lane weights */
	addi	a14, a2, 192		/* high half scratch */
.Lfp_step:
	l8ui	a8, a3, 0		/* sel */
	addi	a3, a3, 1
	slli	a8, a8, 7
	add	a12, a6, a8		/* S0 C0 .. of the step */
	mov	a11, a2			/* E0 O0 .. */
	addi	a13, a2, 128		/* low half scratch */
	movi	a9, 0
	movi	a10, 0
	.macro	fp_chunk sh
	ee.vld.128.ip	q0, a11, 16
	ee.vld.128.ip	q1, a11, 16
	ee.vld.128.ip	q2, a12, 16
	ee.vld.128.ip	q3, a12, 16
	ee.vadds.s16	q4, q0, q2		/* low, from E */
	ee.vadds.s16	q5, q1, q3		/* low, from O */
	ee.vadds.s16	q6, q0, q3		/* high, from E */
	ee.vadds.s16	q7, q1, q2		/* high, from O */
	ee.vld.128.ip	q2, a15, 0
	ee.vcmp.lt.s16	q0, q5, q4		/* low: the odd path is strictly cheaper */
	ee.vcmp.lt.s16	q1, q7, q6
	ee.vmin.s16	q4, q4, q5
	ee.vmin.s16	q6, q6, q7
	ee.vst.128.ip	q4, a13, 16
	ee.vst.128.ip	q6, a14, 16
	ee.zero.accx
	ee.vmulas.s16.accx	q0, q2
	rur.accx_0	a7
	neg	a7, a7
	slli	a7, a7, \sh
	or	a9, a9, a7
	ee.zero.accx
	ee.vmulas.s16.accx	q1, q2
	rur.accx_0	a7
	neg	a7, a7
	slli	a7, a7, \sh
	or	a10, a10, a7
	.endm
	fp_chunk 0
	fp_chunk 8
	fp_chunk 16
	fp_chunk 24
	s32i	a9, a5, 0
	s32i	a10, a5, 4
	addi	a5, a5, 8
	/* the 64 next metrics (low half, then high half) as E and O again */
	addi	a13, a2, 128
	mov	a11, a2
	.macro	fp_unzip
	ee.vld.128.ip	q0, a13, 16
	ee.vld.128.ip	q1, a13, 16
	ee.vunzip.16	q0, q1
	ee.vst.128.ip	q0, a11, 16
	ee.vst.128.ip	q1, a11, 16
	.endm
	fp_unzip
	fp_unzip
	fp_unzip
	fp_unzip
	addi	a14, a2, 192
	addi	a4, a4, -1
	bnez	a4, .Lfp_step
.Lfp_out:
	retw.n
	.size	flrc_fec_pie_steps, . - flrc_fec_pie_steps
