/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The block pack on the ESP32-S31's vector unit (PIE v2.2; the C model: pack.c, the S3 kernel: pack_s3pie.S):
 * di[k] = MIN(i[k] >> 6, 127), dq[k] likewise, for k < n, the int8 of the low byte.
 *
 * void zdsp_pack_planes_shr6(int8_t *di, int8_t *dq, const int16_t *i, const int16_t *q, size_t n);
 *
 * Blocks of 16 samples a plane through unaligned vector access (cfg bit 1, set by zdsp_vec_begin(): the
 * four pointers need no alignment): >> 6 as a multiply by 1 with SAR 6, the clamp, and the low bytes of the
 * 16 lanes by esp.vunzip.8; the n mod 16 samples left are scalar. The constants {1, 127} are made on the
 * stack.
 */

#include <zdsp/zdsp_asm.h>
#include <zsdr/zsdr_place.h>

	ZSDR_ASM_SECTION(PACED_SAMPLE, zdsp_pack)
	.align	2
	.global	ZDSP_KERN(zdsp_pack_planes_shr6)
	.type	ZDSP_KERN(zdsp_pack_planes_shr6), @function

/*
 * One block of 16 samples with the loop end label before its last instruction. A hardware loop of count 1
 * is never used (it makes the next loop run once, see doc/dev/_chips/02-p4.md): one block runs straight.
 */
	.macro	PACK_BODY end
	esp.vld.128.ip	q0, a2, 16
	esp.vld.128.ip	q1, a2, 16
	esp.vld.128.ip	q2, a3, 16
	esp.vld.128.ip	q3, a3, 16
	esp.vmul.s16	q0, q0, q6
	esp.vmul.s16	q1, q1, q6
	esp.vmul.s16	q2, q2, q6
	esp.vmul.s16	q3, q3, q6
	esp.vmin.s16	q0, q0, q7
	esp.vmin.s16	q1, q1, q7
	esp.vmin.s16	q2, q2, q7
	esp.vmin.s16	q3, q3, q7
	esp.vunzip.8	q0, q1			/* q0: the low bytes of the 16 lanes */
	esp.vunzip.8	q2, q3
	esp.vst.128.ip	q0, a0, 16
\end:
	esp.vst.128.ip	q2, a1, 16
	.endm

/* a0 di, a1 dq, a2 i, a3 q, a4 n; a5 blocks, t3 constants pointer, t4 SAR, t0 .. t2 tail */
ZDSP_KERN(zdsp_pack_planes_shr6):
	srli	a5, a4, 4
	beqz	a5, .Ltail
	addi	sp, sp, -16
	li	t4, 0x007f0001
	sw	t4, 0(sp)
	mv	t3, sp
	esp.vldbc.16.ip	q6, t3, 2		/* 1 in every lane */
	esp.vldbc.16.ip	q7, t3, 0		/* 127 */
	addi	sp, sp, 16
	li	t4, 6
	esp.movx.w.sar	t4
	addi	t0, a5, -1
	beqz	t0, .Lpack_one
	.balign	4				/* loop layout, doc/dev/_chips/02-p4.md */
	esp.lp.setup	0, a5, .Lbody_end
	PACK_BODY	.Lbody_end
	j	.Ltail
.Lpack_one:
	PACK_BODY	.Lpack_one_end
.Ltail:
	andi	t0, a4, 15
	beqz	t0, .Ldone
	li	t4, 127
.Ltail_loop:
	lh	t1, 0(a2)
	lh	t2, 0(a3)
	addi	a2, a2, 2
	addi	a3, a3, 2
	srai	t1, t1, 6
	srai	t2, t2, 6
	ble	t1, t4, 1f
	mv	t1, t4
1:	ble	t2, t4, 2f
	mv	t2, t4
2:	sb	t1, 0(a0)
	sb	t2, 0(a1)
	addi	a0, a0, 1
	addi	a1, a1, 1
	addi	t0, t0, -1
	bnez	t0, .Ltail_loop
.Ldone:
	ret
	.size	ZDSP_KERN(zdsp_pack_planes_shr6), . - ZDSP_KERN(zdsp_pack_planes_shr6)
