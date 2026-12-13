/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Resampler kernels on the ESP32-S31's vector unit (PIE v2.2; the C model: rs.c, the S3 kernels:
 * rs_s3pie.S, see there for the arithmetic). The callers have the unit enabled and interrupts off
 * (zdsp_vec_begin()); unaligned access is on (cfg bit 1), so the history planes need no alignment and no
 * funnel shifts. The sums run in the scalar accumulator XACC (40 bits, like the S3's ACCX: 8 nvec products
 * of 2^30 fit up to nvec 63), are shifted by 15 with floor (esp.srs.s.xacc) and clamped to 16 bits here.
 *
 * void zdsp_rs_vec(const int16_t *xi, const int16_t *xq, const int16_t *h, uint32_t nvec,
 *                  int16_t *oi, int16_t *oq);
 *   h 16 byte aligned (taps), nvec 0 to 63 (0 gives 0); reads exactly the 8 nvec samples of each plane.
 * void zdsp_rs_run(struct zdsp_rs_job *job);  (struct in zdsp/rs.h)
 *   job: 0 pos (out), 4 step, 8 pmax, 12 nmax, 16 hbi, 20 hbq, 24 taps, 28 nvec, 32 oi, 36 oq, 40 n (out).
 */

#include <zdsp/zdsp_asm.h>
#include <zsdr/zsdr_place.h>

/*
 * The 8 nvec products of one plane summed, shifted and clamped: \data the sample pointer (advanced),
 * \taps_base the taps (16 byte aligned), \vectors nvec (0 gives 0, as the model; up to 63, the 40 bit XACC),
 * \tap_ptr and \count scratch, \sum the result, \shift a register holding 15, \scratch and \limit (0x7fff)
 * scalar helpers. A hardware loop of count 1 is never used (it makes the next loop run once, see
 * doc/dev/_chips/02-p4.md), so nvec 1 runs the step as straight code. The fused load form (a 2 instruction
 * body ending in esp.vmulas.s16.xacc.ld.ip) gave wrong sums from 4 vectors on in zdsp_rs_run on the badge
 * (cause not found: not the count 1 hazard), so the loads are separate and the multiply is the last
 * instruction of the loop.
 */
	.macro	RS_PLANE_SUM data, taps_base, vectors, tap_ptr, count, sum, shift, scratch, limit
	li	\sum, 0
	beqz	\vectors, .Lplane_done\@
	mv	\tap_ptr, \taps_base
	esp.zero.xacc
	addi	\count, \vectors, -1
	beqz	\count, .Lone\@
	.balign	4				/* loop layout, doc/dev/_chips/02-p4.md */
	esp.lp.setup	0, \vectors, .Lbody_end\@
	esp.vld.128.ip	q0, \data, 16
	esp.vld.128.ip	q1, \tap_ptr, 16
.Lbody_end\@:
	esp.vmulas.s16.xacc	q0, q1
	j	.Lsum\@
.Lone\@:
	esp.vld.128.ip	q0, \data, 16
	esp.vld.128.ip	q1, \tap_ptr, 16
	esp.vmulas.s16.xacc	q0, q1
.Lsum\@:
	esp.srs.s.xacc	\sum, \shift
	slli	\scratch, \sum, 16
	srai	\scratch, \scratch, 16
	beq	\scratch, \sum, .Lfits\@
	srai	\sum, \sum, 31			/* 0 or -1 */
	xor	\sum, \sum, \limit		/* 32767 or -32768 */
.Lfits\@:
.Lplane_done\@:
	.endm

	ZSDR_ASM_SECTION(PACED_SAMPLE, zdsp_rs)
	.align	2
	.global	ZDSP_KERN(zdsp_rs_vec)
	.type	ZDSP_KERN(zdsp_rs_vec), @function

/* a0 xi, a1 xq, a2 h, a3 nvec, a4 oi, a5 oq; t3 15, t4 tap pointer, t5 counter, t6 sum, t0 t1 t2 helpers */
ZDSP_KERN(zdsp_rs_vec):
	li	t3, 15
	li	t2, 0x7fff
	RS_PLANE_SUM	a0, a2, a3, t4, t5, t6, t3, t0, t2
	sh	t6, 0(a4)
	RS_PLANE_SUM	a1, a2, a3, t4, t5, t6, t3, t0, t2
	sh	t6, 0(a5)
	ret
	.size	ZDSP_KERN(zdsp_rs_vec), . - ZDSP_KERN(zdsp_rs_vec)

/*
 * a0 job; t0 pos (+ 2^14), t1 step, t2 pmax, a6 outputs left, a7 oi pointer, s2 oq pointer, s3 hbi, s4 hbq,
 * s5 taps, s6 nvec, s7 the tap row; a1 sample pointer, a2 tap pointer, a3 counter, a4 sum, a5 the history
 * offset in bytes, t3 15, t4 and t5 scratch, t6 0x7fff.
 */
	.align	2
	.global	ZDSP_KERN(zdsp_rs_run)
	.type	ZDSP_KERN(zdsp_rs_run), @function
ZDSP_KERN(zdsp_rs_run):
	addi	sp, sp, -32
	sw	s2, 0(sp)
	sw	s3, 4(sp)
	sw	s4, 8(sp)
	sw	s5, 12(sp)
	sw	s6, 16(sp)
	sw	s7, 20(sp)
	lw	t0, 0(a0)
	li	t3, 0x4000			/* half a tap phase of the 22 bit fraction */
	add	t0, t0, t3
	lw	t1, 4(a0)
	lw	t2, 8(a0)
	lw	a6, 12(a0)
	lw	s3, 16(a0)
	lw	s4, 20(a0)
	lw	s5, 24(a0)
	lw	s6, 28(a0)
	lw	a7, 32(a0)
	lw	s2, 36(a0)
	li	t3, 15
	li	t6, 0x7fff
.Lrun_top:
	beqz	a6, .Lrun_end
	sub	t4, t0, t2
	bgtz	t4, .Lrun_end			/* (int32)(pos - pmax) > 0 */
	srli	t4, t0, 15
	andi	t4, t4, 0x7f			/* tap phase 0 .. 127 */
	slli	t5, s6, 4			/* a phase's taps in bytes */
	mul	t4, t4, t5
	add	s7, s5, t4			/* its row */
	srli	a5, t0, 21
	andi	a5, a5, 0x3fe			/* the history index mod 512, in bytes */
	add	a1, s3, a5
	RS_PLANE_SUM	a1, s7, s6, a2, a3, a4, t3, t4, t6
	sh	a4, 0(a7)
	add	a1, s4, a5
	RS_PLANE_SUM	a1, s7, s6, a2, a3, a4, t3, t4, t6
	sh	a4, 0(s2)
	addi	a7, a7, 2
	addi	s2, s2, 2
	add	t0, t0, t1
	addi	a6, a6, -1
	j	.Lrun_top
.Lrun_end:
	li	t3, 0x4000
	sub	t0, t0, t3
	sw	t0, 0(a0)
	lw	t1, 32(a0)
	sub	a7, a7, t1
	srli	a7, a7, 1
	sw	a7, 40(a0)
	lw	s2, 0(sp)
	lw	s3, 4(sp)
	lw	s4, 8(sp)
	lw	s5, 12(sp)
	lw	s6, 16(sp)
	lw	s7, 20(sp)
	addi	sp, sp, 32
	ret
	.size	ZDSP_KERN(zdsp_rs_run), . - ZDSP_KERN(zdsp_rs_run)
