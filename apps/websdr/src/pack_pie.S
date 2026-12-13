/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ESP32-S31 PIE (xespv2p2, CPU 1 only): the packer's copy of a payload from the radio's ring, with its sum and its
 * over-range flag in the same pass. Assembled by Espressif's assembler (CMakeLists.txt), the rest by Zephyr's. The
 * accumulators are those of apps/vrt_49_2/src/sum_pie.S: the sum of the 16 bit halves is congruent mod 0xffff to the sum
 * of the words, and the signed byte max (0x7f) and min (-128 = 0x80) show a byte of either.
 *
 * Per 16 byte block: the raw load (stored to the copy), the widening load of the same bytes, two adds, max, min.
 */

/* void ws_pie_enable(void): CSR 0x7f2 on for this core (per core, not saved by the context switch) */
	.section .text.ws_pie_enable, "ax", @progbits
	.align	2
	.global	ws_pie_enable
	.type	ws_pie_enable, @function
ws_pie_enable:
	li	a0, 1
	csrw	0x7f2, a0
	ret
	.size	ws_pie_enable, . - ws_pie_enable

/* void ws_pie_copy_sum(uint8_t *dst, const uint8_t *src, uint32_t blocks16, uint32_t out[16])  a0, a1, a2, a3
 * dst, src, out 16 byte aligned. out: bytes 0..31 eight u32 sum lanes, 32..47 signed byte max, 48..63 signed byte min.
 */
	.macro	COPY_BLOCK
	esp.vld.128.ip	q2, a1, 0
	esp.vldext.u16.ip	q0, q1, a1, 16
	esp.vst.128.ip	q2, a0, 16
	esp.vadd.u32	q4, q4, q0
	esp.vadd.u32	q5, q5, q1
	esp.vmax.s8	q6, q6, q2
	esp.vmin.s8	q7, q7, q2
	.endm

	.section .text.ws_pie_copy_sum, "ax", @progbits
	.align	2
	.global	ws_pie_copy_sum
	.type	ws_pie_copy_sum, @function
ws_pie_copy_sum:
	esp.zero.q	q4
	esp.zero.q	q5
	esp.zero.q	q6
	esp.zero.q	q7
	andi	a4, a2, 1
	beqz	a4, 2f
	COPY_BLOCK
2:
	srli	a2, a2, 1
	beqz	a2, 4f
3:
	COPY_BLOCK
	COPY_BLOCK
	addi	a2, a2, -1
	bnez	a2, 3b
4:
	esp.vst.128.ip	q4, a3, 16
	esp.vst.128.ip	q5, a3, 16
	esp.vst.128.ip	q6, a3, 16
	esp.vst.128.ip	q7, a3, 16
	ret
	.size	ws_pie_copy_sum, . - ws_pie_copy_sum
