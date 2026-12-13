/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The power sum on the ESP32-S31's vector unit (PIE v2.2; the C model: pow.c, the S3 kernel: pow_s3pie.S).
 * The callers have the unit enabled and interrupts off (zdsp_vec_begin()).
 *
 * uint32_t zdsp_pow_sum(const int16_t *x, uint32_t n);
 *   the sum of the squares of the 2 n int16, exact up to 2^31 - 1 and that from there on, for any n (a
 *   multiple of 4 as the header says, x 16 byte aligned).
 *
 * The scalar accumulator XACC is 40 bits and a vector adds up to 8 * 2^30 to it, so the sum runs in chunks of
 * 32 vectors (below 2^38): each chunk is read saturated to 31 bits and added in a register, which saturates
 * as the model does. Two vectors a loop step, loaded ahead of their multiply-adds (a vector used by the
 * next instruction stalls a cycle).
 *
 * The hardware loop hazard (doc/dev/_chips/02-p4.md): a loop of count 1 makes the next loop that runs, in this
 * or a later call, do one iteration whatever its count. So the loop runs only for 2 or more pairs, one pair
 * (the chunk of 2 or 3 vectors) is straight code.
 */

#include <zdsp/zdsp_asm.h>
#include <zsdr/zsdr_place.h>

	.equ	CHUNK_VECTORS, 32

	ZSDR_ASM_SECTION(PACED_SAMPLE, zdsp_pow)
	.align	2
	.global	ZDSP_KERN(zdsp_pow_sum)
	.type	ZDSP_KERN(zdsp_pow_sum), @function

/* a0 x, a1 vectors left, a2 vectors of the chunk, a3 pairs of the chunk, t0 the sum, t1 the chunk size,
 * t3 the chunk's sum, t4 the shift (0), t5 the 31 bit limit */
ZDSP_KERN(zdsp_pow_sum):
	srli	a1, a1, 2
	li	t0, 0
	li	t1, CHUNK_VECTORS
	li	t4, 0
	li	t5, 0x7fffffff
.Lchunk:
	beqz	a1, .Ldone
	mv	a2, a1
	bleu	a1, t1, 1f
	mv	a2, t1
1:	sub	a1, a1, a2
	srli	a3, a2, 1
	esp.zero.xacc
	beqz	a3, .Lodd
	addi	t6, a3, -1
	beqz	t6, .Lone_pair
	.balign	4				/* loop layout, doc/dev/_chips/02-p4.md */
	esp.lp.setup	0, a3, .Lpair_end
	esp.vld.128.ip	q0, a0, 16
	esp.vld.128.ip	q1, a0, 16
	esp.vmulas.s16.xacc	q0, q0
.Lpair_end:
	esp.vmulas.s16.xacc	q1, q1
	j	.Lodd
.Lone_pair:
	esp.vld.128.ip	q0, a0, 16
	esp.vld.128.ip	q1, a0, 16
	esp.vmulas.s16.xacc	q0, q0
	esp.vmulas.s16.xacc	q1, q1
.Lodd:
	andi	a3, a2, 1
	beqz	a3, .Lsum
	esp.vld.128.ip	q0, a0, 16
	esp.vmulas.s16.xacc	q0, q0
.Lsum:
	esp.srs.s.xacc	t3, t4
	add	t0, t0, t3
	bgez	t0, .Lchunk
	mv	t0, t5
	j	.Lchunk
.Ldone:
	mv	a0, t0
	ret
	.size	ZDSP_KERN(zdsp_pow_sum), . - ZDSP_KERN(zdsp_pow_sum)
