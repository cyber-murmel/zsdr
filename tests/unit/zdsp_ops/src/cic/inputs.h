/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The inputs of the golden CRCs of the cic test: deterministic ring words, shared with the recorder that
 * produced the CRCs from the callers' old code (a plain C program of the commit before the move).
 */

#ifndef ZDSP_CIC_TEST_INPUTS_H_
#define ZDSP_CIC_TEST_INPUTS_H_

#include <stddef.h>
#include <stdint.h>

enum cic_pattern {
	CIC_RANDOM,
	CIC_ALL_MAX,       /* every sample at its positive extreme: the integrators wrap */
	CIC_ALL_MIN,       /* and at its negative extreme */
	CIC_ALTERNATING,   /* extremes of both signs, sample by sample, I and Q opposite */
	CIC_PATTERN_COUNT,
};

/* @p count words of @p pattern. diag_dsp: two signed nibbles a byte; rx: I in bits 19:10, Q in 9:0. */
static inline void cic_fill_words(uint32_t *words, size_t count, enum cic_pattern pattern, int ten_bit)
{
	uint32_t state = 0x2545F491U + (uint32_t)pattern;

	for (size_t k = 0; k < count; k++) {
		state = state * 1664525U + 1013904223U;
		switch (pattern) {
		case CIC_ALL_MAX:
			words[k] = ten_bit ? (511U << 10) | 511U : 0x77777777U;
			break;
		case CIC_ALL_MIN:
			words[k] = ten_bit ? (512U << 10) | 512U : 0x88888888U;
			break;
		case CIC_ALTERNATING:
			words[k] = ten_bit ? ((k & 1U) ? (511U << 10) | 512U : (512U << 10) | 511U)
					   : ((k & 1U) ? 0x78787878U : 0x87878787U);
			break;
		default:
			words[k] = ten_bit ? (state & 0xFFFFFU) : state;
			break;
		}
	}
}

#endif /* ZDSP_CIC_TEST_INPUTS_H_ */
