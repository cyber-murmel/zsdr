/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The inputs of the atan2 records (golden.h): integers only, so the record and the test see the same
 * pairs on any host. Shared by the test and by the program that recorded golden.h.
 */

#ifndef ZDSP_ATAN2_PATTERN_H_
#define ZDSP_ATAN2_PATTERN_H_

#include <stddef.h>
#include <stdint.h>

/* Random pairs a level: magnitudes below 2^level, for level 1 to ATAN_LEVELS32 (int32) or ATAN_LEVELS64. */
#define ATAN_LEVELS32 31U
#define ATAN_LEVELS64 48U
#define ATAN_LEVELS16 15U
#define ATAN_PER_LEVEL 65536U
#define ATAN_PER_LEVEL64 32768U
#define ATAN_PER_LEVEL_STEP 32768U
#define ATAN_PER_LEVEL_FLOAT 8192U

static inline uint32_t atan_next(uint32_t *state)
{
	uint32_t x = *state;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*state = x;
	return x;
}

static inline uint32_t atan_seed(uint32_t level, uint32_t salt)
{
	return 0x9E3779B9U * (level + 1U) + 0x85EBCA6BU * salt + 12345U;
}

/* The edge values: zero, one, the 15 bit boundary, the powers of two and the extremes. */
static const int32_t atan_edges32[] = {
	0,      1,      -1,      2,       -2,       3,        -3,      7,         100,        -100,
	255,    1000,   16383,   -16383,  16384,    -16384,   16385,   32767,     -32767,     32768,
	-32768, 32769,  65535,   65536,   -65536,   131071,   131072,  524287,    524288,     -524288,
	1 << 20, (1 << 24) - 1,  1 << 24, (1 << 30) - 1,    1 << 30,  -(1 << 30), INT32_MAX - 1, INT32_MAX,
	INT32_MIN + 1, INT32_MIN};
#define ATAN_EDGES32 (sizeof(atan_edges32) / sizeof(atan_edges32[0]))

/* The majors of the sweeps: the minor runs from zero to the major, in every octant. */
static const int32_t atan_sweep_majors[] = {100, 5000, 16384, 20000, 32767, 40000, 1 << 20, 1 << 30};
#define ATAN_SWEEP_MAJORS (sizeof(atan_sweep_majors) / sizeof(atan_sweep_majors[0]))
#define ATAN_SWEEP_STEPS 2048U
#define ATAN_SWEEP_COUNT (ATAN_SWEEP_MAJORS * ATAN_SWEEP_STEPS * 8U)
#define ATAN_EDGE_COUNT (ATAN_EDGES32 * ATAN_EDGES32 + ATAN_SWEEP_COUNT)

static inline int32_t atan_neg32(int32_t value)
{
	return (int32_t)(0U - (uint32_t)value);
}

/* Pair @p index of the edge set: every edge against every edge, then the sweeps. */
static inline void atan_edge_pair(uint32_t index, int32_t *real, int32_t *imag)
{
	if (index < ATAN_EDGES32 * ATAN_EDGES32) {
		*real = atan_edges32[index / ATAN_EDGES32];
		*imag = atan_edges32[index % ATAN_EDGES32];
		return;
	}
	index -= ATAN_EDGES32 * ATAN_EDGES32;
	uint32_t orientation = index & 7U, step = (index >> 3) % ATAN_SWEEP_STEPS;
	int32_t major = atan_sweep_majors[(index >> 3) / ATAN_SWEEP_STEPS];
	int32_t minor = (int32_t)((int64_t)major * (int64_t)step / (int64_t)(ATAN_SWEEP_STEPS - 1U));
	int32_t first = (orientation & 1U) != 0U ? minor : major, second = (orientation & 1U) != 0U ? major : minor;

	*real = (orientation & 2U) != 0U ? atan_neg32(first) : first;
	*imag = (orientation & 4U) != 0U ? atan_neg32(second) : second;
}

/* One random pair below 2^level (level 1 to 31): signs, axes, diagonals and a small component mixed in. */
static inline void atan_pair32(uint32_t *state, uint32_t level, int32_t *real, int32_t *imag)
{
	uint32_t mask = (1U << level) - 1U, r1 = atan_next(state), r2 = atan_next(state), r3 = atan_next(state);
	int32_t first = (int32_t)(r1 & mask), second = (int32_t)(r2 & mask);

	if ((r3 & 1U) != 0U) {
		first = -first;
	}
	if ((r3 & 2U) != 0U) {
		second = -second;
	}
	switch ((r3 >> 4) & 15U) {
	case 0:
		second = 0;
		break;
	case 1:
		first = 0;
		break;
	case 2:
		second = first;
		break;
	case 3:
		second = -first;
		break;
	case 4:
	case 5:
		second >>= (r3 >> 8) % level;
		break;
	case 6:
		first >>= (r3 >> 8) % level;
		break;
	default:
		break;
	}
	*real = first;
	*imag = second;
}

/* The same below 2^level (level 1 to 48) as int64. */
static inline void atan_pair64(uint32_t *state, uint32_t level, int64_t *real, int64_t *imag)
{
	uint64_t mask = (1ULL << level) - 1ULL;
	uint64_t r1 = ((uint64_t)atan_next(state) << 32) | atan_next(state);
	uint64_t r2 = ((uint64_t)atan_next(state) << 32) | atan_next(state);
	uint32_t r3 = atan_next(state);
	int64_t first = (int64_t)(r1 & mask), second = (int64_t)(r2 & mask);

	if ((r3 & 1U) != 0U) {
		first = -first;
	}
	if ((r3 & 2U) != 0U) {
		second = -second;
	}
	switch ((r3 >> 4) & 15U) {
	case 0:
		second = 0;
		break;
	case 1:
		first = 0;
		break;
	case 2:
		second = first;
		break;
	case 3:
		second = -first;
		break;
	case 4:
	case 5:
		second >>= (r3 >> 8) % level;
		break;
	case 6:
		first >>= (r3 >> 8) % level;
		break;
	default:
		break;
	}
	*real = first;
	*imag = second;
}

/* The edge pairs as int64, and the extremes of the Q16 variant (its inputs are accumulated sums). */
static const int64_t atan_edges64[] = {0, 1, -1, 3, -3, 131071, 131072, 131073, -131072, (1LL << 31) - 1, 1LL << 31,
				       -(1LL << 31), (1LL << 40) + 12345, -(1LL << 40), (1LL << 48) - 1, -(1LL << 48)};
#define ATAN_EDGES64 (sizeof(atan_edges64) / sizeof(atan_edges64[0]))
#define ATAN_EDGE_COUNT64 (ATAN_EDGES64 * ATAN_EDGES64)

/* The edge values of the phase step's int16 inputs: every combination of four. */
static const int16_t atan_edges16[] = {-32768, -32767, -16384, -1, 0, 1, 16383, 32767};
#define ATAN_EDGES16 (sizeof(atan_edges16) / sizeof(atan_edges16[0]))
#define ATAN_EDGE_COUNT_STEP (ATAN_EDGES16 * ATAN_EDGES16 * ATAN_EDGES16 * ATAN_EDGES16)

static inline void atan_edge_quad(uint32_t index, int16_t quad[4])
{
	for (uint32_t k = 0; k < 4U; k++) {
		quad[k] = atan_edges16[index % ATAN_EDGES16];
		index /= ATAN_EDGES16;
	}
}

/* Four random samples below 2^level (level 1 to 15 is up to the int16 range). */
static inline void atan_quad(uint32_t *state, uint32_t level, int16_t quad[4])
{
	uint32_t mask = (1U << level) - 1U;

	for (uint32_t k = 0; k < 4U; k++) {
		quad[k] = (int16_t)((int32_t)(atan_next(state) & mask) - (int32_t)(1U << (level - 1U)));
	}
}

#endif /* ZDSP_ATAN2_PATTERN_H_ */
