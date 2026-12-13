/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Front end and halfband decimator kernels on the ESP32-S31's vector unit (PIE v2.2; the C model: fe.c, the S3
 * kernels: fe_s3pie.S, see there for the arithmetic). The callers have the unit enabled and interrupts off
 * (zdsp_vec_begin()); unaligned vector access is on (cfg bit 1), so no buffer needs alignment and nothing
 * reads past the data.
 */

#include <zdsp/zdsp_asm.h>
#include <zsdr/zsdr_place.h>

/*
 * dst = (x * y) >> shift per lane, floored, kept in 16 bits without saturation: the model's vmul. The vector
 * multiply saturates (-32768 * -32768 >> 15 is 32767 there, -32768 in the model), so the product goes through
 * the wide accumulator, whose srcmb with select 0 takes the low 16 bits. \shift is a register.
 */
	.macro	VMUL_WRAP dst, x, y, shift
	esp.zero.qacc
	esp.vmulas.s16.qacc	\x, \y
	esp.srcmb.s16.qacc	\dst, \shift, 0
	.endm

/*
 * void zdsp_fe_run(const struct zdsp_fe_job *job);  (struct in zdsp/fe.h)
 *   Blocks of 8 samples: I and Q split, less the DC (saturating), min XLP, max XLN (XLN <= XLP), times the
 *   gain (Q8), rotated by the 8 sample phasors (Q15) and the block's phasor, Q inverted (saturating),
 *   stored to hbi and hbq and `mirror` samples on. The consts are the 7 vectors XLP, XLN, KI, KQ, G, C8, S8.
 *   job: 0 iq, 4 blocks, 8 hbi, 12 hbq, 16 flags, 20 ph, 24 ph_step, 28 cos_tab, 32 consts, 36 mirror.
 */
	ZSDR_ASM_SECTION(PACED_SAMPLE, zdsp_fe)
	.align	2
	.global	ZDSP_KERN(zdsp_fe_run)
	.type	ZDSP_KERN(zdsp_fe_run), @function

/* a0 job, t0 blocks left, t1 flags, t2 phase, a6 phase step, a7 cos table; a1 iq, a2 constants, a3 hbi,
 * a4 hbq, a5 mirror store pointer, t3 and t4 cos and sin pointers, t5 8, t6 15 (the shift registers) */
ZDSP_KERN(zdsp_fe_run):
	lw	t0, 4(a0)
	beqz	t0, .Lrun_done
	lw	a1, 0(a0)
	lw	a3, 8(a0)
	lw	a4, 12(a0)
	lw	t1, 16(a0)
	lw	t2, 20(a0)
	lw	a6, 24(a0)
	lw	a7, 28(a0)
	li	t5, 8
	li	t6, 15
.Lblock:
	esp.vld.128.ip	q0, a1, 16
	esp.vld.128.ip	q1, a1, 16
	lw	a2, 32(a0)
	esp.vunzip.16	q0, q1			/* q0: I of the 8 samples, q1: Q */
	esp.vld.128.ip	q2, a2, 16		/* XLP */
	esp.vld.128.ip	q3, a2, 16		/* XLN */
	esp.vld.128.ip	q4, a2, 16		/* KI */
	esp.vld.128.ip	q5, a2, 16		/* KQ */
	esp.vsub.s16	q0, q0, q4
	esp.vsub.s16	q1, q1, q5
	esp.vmin.s16	q0, q0, q2
	esp.vmin.s16	q1, q1, q2
	esp.vmax.s16	q0, q0, q3
	esp.vmax.s16	q1, q1, q3
	esp.vld.128.ip	q2, a2, 16		/* G */
	VMUL_WRAP	q0, q0, q2, t5
	VMUL_WRAP	q1, q1, q2, t5
	andi	t3, t1, 2
	beqz	t3, .Lno_rotation
	esp.vld.128.ip	q2, a2, 16		/* C8 */
	esp.vld.128.ip	q3, a2, 16		/* S8 */
	VMUL_WRAP	q4, q0, q2, t6
	VMUL_WRAP	q5, q1, q3, t6
	esp.vadd.s16	q4, q4, q5		/* yr = I C + Q S */
	VMUL_WRAP	q5, q1, q2, t6
	VMUL_WRAP	q6, q0, q3, t6
	esp.vsub.s16	q5, q5, q6		/* yi = Q C - I S */
	lui	t3, 0x200			/* 2^21: the phase rounded to 1/1024 of a turn */
	add	t3, t3, t2
	srli	t3, t3, 22			/* the cosine's index, 0 .. 1023 */
	addi	t4, t3, -256
	andi	t4, t4, 1023			/* the sine's */
	slli	t3, t3, 1
	slli	t4, t4, 1
	add	t3, t3, a7
	add	t4, t4, a7
	esp.vldbc.16.ip	q2, t3, 0		/* cos of the block phase */
	esp.vldbc.16.ip	q3, t4, 0		/* sin */
	VMUL_WRAP	q0, q4, q2, t6
	VMUL_WRAP	q6, q5, q3, t6
	esp.vadd.s16	q0, q0, q6		/* zr */
	VMUL_WRAP	q1, q5, q2, t6
	VMUL_WRAP	q6, q4, q3, t6
	esp.vsub.s16	q1, q1, q6		/* zi */
	add	t2, t2, a6
.Lno_rotation:
	andi	t3, t1, 1
	beqz	t3, .Lstore
	esp.zero.q	q4
	esp.vsub.s16	q1, q4, q1		/* the inverted Q saturates: -(-32768) is 32767 */
.Lstore:
	lw	t3, 36(a0)
	slli	t3, t3, 1
	add	a5, a3, t3
	esp.vst.128.ip	q0, a5, 0
	add	a5, a4, t3
	esp.vst.128.ip	q1, a5, 0
	esp.vst.128.ip	q0, a3, 16
	esp.vst.128.ip	q1, a4, 16
	addi	t0, t0, -1
	bnez	t0, .Lblock
.Lrun_done:
	ret
	.size	ZDSP_KERN(zdsp_fe_run), . - ZDSP_KERN(zdsp_fe_run)

/*
 * One tap of the halfband sum: the vector at \data times the tap in \tap_now (the broadcast of tab[k]), the
 * next tap broadcast into \tap_next in the same instruction, and the vector two taps on loaded into \load
 * (4 bytes further: the window moves a complex sample a tap) while the multiply runs.
 */
	.macro	HB_TAP data, tap_now, tap_next, load
	esp.vmulas.s16.qacc.ldbc.incp	\tap_next, a5, \data, \tap_now
	esp.vld.128.xp	\load, a4, t4
	.endm
/* The last two taps have no vector left to load. */
	.macro	HB_TAP_LAST data, tap_now, tap_next
	esp.vmulas.s16.qacc.ldbc.incp	\tap_next, a5, \data, \tap_now
	.endm

/*
 * void zdsp_fe_hb(const struct zdsp_fe_hb_job *job);  (struct and arithmetic in zdsp/fe.h)
 *   job: 0 x, 4 nb, 8 e, 12 o, 16 ng, 20 ein, 24 oin, 28 out, 32 taps.
 *   Step 1: per block of 8 samples two vectors and esp.vunzip.32: the 4 even samples to e, the 4 odd to o.
 *   Step 2: per group of 4 outputs the 12 even taps are the vectors at ein + 16 g + 4 (k + 1) bytes, each
 *   times the broadcast tap, and the centre tap the vector at oin + 16 g + 8, summed in QACC, floored by 15
 *   and saturated (srcmb, select 1).
 */
	.align	2
	.global	ZDSP_KERN(zdsp_fe_hb)
	.type	ZDSP_KERN(zdsp_fe_hb), @function

/*
 * One block of 8 samples split, with the loop end label before its last instruction. A hardware loop of
 * count 1 is never used (it makes the next loop run once, see doc/dev/_chips/02-p4.md): one block runs
 * straight.
 */
	.macro	HB_SPLIT end
	esp.vld.128.ip	q0, a1, 16
	esp.vld.128.ip	q1, a1, 16
	esp.vunzip.32	q0, q1			/* q0: the 4 even samples, q1: the 4 odd ones */
	esp.vst.128.ip	q0, a2, 16
\end:
	esp.vst.128.ip	q1, a3, 16
	.endm

/* a0 job, t0 groups left; a1 x then ein, a2 e then oin + 8, a3 o then out, a4 the data pointer, a5 the taps
 * pointer, t3 the shift (15), t4 the step (4), t5 the sum, t6 the taps */
ZDSP_KERN(zdsp_fe_hb):
	lw	a4, 4(a0)
	lw	a1, 0(a0)
	lw	a2, 8(a0)
	lw	a3, 12(a0)
	beqz	a4, .Lhb_fir
	addi	t0, a4, -1
	beqz	t0, .Lsplit_one
	.balign	4				/* loop layout, doc/dev/_chips/02-p4.md */
	esp.lp.setup	0, a4, .Lsplit_end
	HB_SPLIT	.Lsplit_end
	j	.Lhb_fir
.Lsplit_one:
	HB_SPLIT	.Lsplit_one_end
.Lhb_fir:
	lw	t0, 16(a0)
	beqz	t0, .Lhb_done
	lw	a1, 20(a0)
	lw	a2, 24(a0)
	lw	a3, 28(a0)
	lw	t6, 32(a0)
	addi	a2, a2, 8
	li	t3, 15
	li	t4, 4
.Lgroup:
	mv	a5, t6
	addi	a4, a1, 4
	esp.zero.qacc
	esp.vldbc.16.ip	q4, a5, 2		/* tab[0] */
	esp.vld.128.xp	q0, a4, t4		/* ein, tap k at an offset of k + 1 samples */
	esp.vld.128.xp	q1, a4, t4
	esp.vld.128.ip	q3, a2, 16		/* the odd vector of the centre tap */
	HB_TAP		q0, q4, q5, q2
	HB_TAP		q1, q5, q4, q0
	HB_TAP		q2, q4, q5, q1
	HB_TAP		q0, q5, q4, q2
	HB_TAP		q1, q4, q5, q0
	HB_TAP		q2, q5, q4, q1
	HB_TAP		q0, q4, q5, q2
	HB_TAP		q1, q5, q4, q0
	HB_TAP		q2, q4, q5, q1
	HB_TAP		q0, q5, q4, q2
	HB_TAP_LAST	q1, q4, q5
	HB_TAP_LAST	q2, q5, q4
	esp.vmulas.s16.qacc	q3, q4		/* tab[12] */
	esp.srcmb.s16.qacc	q6, t3, 1
	esp.vst.128.ip	q6, a3, 16
	addi	a1, a1, 16
	addi	t0, t0, -1
	bnez	t0, .Lgroup
.Lhb_done:
	ret
	.size	ZDSP_KERN(zdsp_fe_hb), . - ZDSP_KERN(zdsp_fe_hb)
