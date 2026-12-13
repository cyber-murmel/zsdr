/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The inputs of the golden CRCs of the fs4 test: deterministic ring words (I in bits 9:0, Q in 19:10) and
 * their unpacking to the int16 samples of the ring's planes (value << 6), shared with the recorder that
 * produced the CRCs from the ring's old code (a plain C program of the commit before the move).
 */

#ifndef ZDSP_FS4_TEST_INPUTS_H_
#define ZDSP_FS4_TEST_INPUTS_H_

#include <stddef.h>
#include <stdint.h>

enum fs4_pattern {
	FS4_RANDOM,
	FS4_ALL_MAX,     /* +511 in both: +32704 after the shift */
	FS4_ALL_MIN,     /* -512 in both: -32768, whose negation wraps */
	FS4_ALTERNATING, /* extremes of both signs, I and Q opposite */
	FS4_PATTERN_COUNT,
};

static inline void fs4_fill_words(uint32_t *words, size_t count, enum fs4_pattern pattern)
{
	uint32_t state = 0x2545F491U + (uint32_t)pattern;

	for (size_t k = 0; k < count; k++) {
		state = state * 1664525U + 1013904223U;
		switch (pattern) {
		case FS4_ALL_MAX:
			words[k] = (511U << 10) | 511U;
			break;
		case FS4_ALL_MIN:
			words[k] = (512U << 10) | 512U;
			break;
		case FS4_ALTERNATING:
			words[k] = (k & 1U) ? (511U << 10) | 512U : (512U << 10) | 511U;
			break;
		default:
			words[k] = state & 0xFFFFFU;
			break;
		}
	}
}

/* The samples of one word as the ring's plane stores them. */
static inline int16_t fs4_word_i(uint32_t word)
{
	return (int16_t)(((int32_t)(word << 22) >> 22) * 64);
}

static inline int16_t fs4_word_q(uint32_t word)
{
	return (int16_t)(((int32_t)(word << 12) >> 22) * 64);
}

#endif /* ZDSP_FS4_TEST_INPUTS_H_ */
