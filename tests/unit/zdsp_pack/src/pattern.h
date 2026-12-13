/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The inputs of the pack records (golden.h): integers only, so the record and the test see the same
 * samples on any host. Shared by the test and by the program that recorded golden.h.
 */

#ifndef ZDSP_PACK_PATTERN_H_
#define ZDSP_PACK_PATTERN_H_

#include <stddef.h>
#include <stdint.h>

enum pack_pattern {
	PP_FULL,   /* random over the int16 range (the int8 range for int8 inputs) */
	PP_STREAM, /* random, +-8192 (the ring sink's stream; +-64 for int8) */
	PP_EDGES,  /* the values at the clamps and at the steps of the shift, in turn */
	PP_RAMP,   /* a counter that wraps */
	PP_COUNT
};

/* The lengths of the block records: no block, one, around the 16 sample block of the kernel, odd tails. */
static const uint32_t pack_lengths[] = {0, 1, 2, 3, 15, 16, 17, 31, 32, 33, 47, 63, 64, 65, 99, 100, 255, 256, 257};

/* The offsets (in samples) of the output and of the input from a 16 byte boundary. */
static const uint32_t pack_dst_offsets[] = {0, 5};
static const uint32_t pack_src_offsets[] = {0, 3};

static inline uint32_t pattern_next(uint32_t *state)
{
	*state = *state * 1664525U + 1013904223U;
	return *state >> 8;
}

static const int16_t pattern_edges16[] = {
	32767, -32768, 32766, -32767, 16383, 16384, -16384, -16385, 8192, -8192, 8191, -8193, 8128,
	8127,  8129,   -8128, -8129,  127,   128,   -127,   -128,   63,    64,    -63,   -64,   65,
	1,     -1,     0,     8255,   8256,  -8256, -8257,  192,    -192};

static const int8_t pattern_edges8[] = {-128, 127, -127, 126, 0, 1, -1, 64, -64, 63, -63, 100, -100};

/* n int16 samples of @p pattern; @p seed tells the planes apart. */
static inline void pattern_fill16(int16_t *data, size_t n, enum pack_pattern pattern, uint32_t seed)
{
	uint32_t state = 0x2468ACEU + seed * 7919U + (uint32_t)pattern * 104729U + (uint32_t)n;

	for (size_t k = 0; k < n; k++) {
		int32_t value;

		switch (pattern) {
		case PP_FULL:
			value = (int16_t)pattern_next(&state);
			if ((pattern_next(&state) & 7U) == 0U) {
				value = (pattern_next(&state) & 1U) ? 32767 : -32768;
			}
			break;
		case PP_STREAM:
			value = (int32_t)(pattern_next(&state) % 16385U) - 8192;
			break;
		case PP_EDGES:
			value = pattern_edges16[(k + seed) % (sizeof(pattern_edges16) / sizeof(pattern_edges16[0]))];
			break;
		default:
			value = (int16_t)(k * 211U + 5U * seed);
			break;
		}
		data[k] = (int16_t)value;
	}
}

/* n int8 samples of @p pattern. */
static inline void pattern_fill8(int8_t *data, size_t n, enum pack_pattern pattern, uint32_t seed)
{
	uint32_t state = 0x13579BDU + seed * 7919U + (uint32_t)pattern * 104729U + (uint32_t)n;

	for (size_t k = 0; k < n; k++) {
		int32_t value;

		switch (pattern) {
		case PP_FULL:
			value = (int8_t)pattern_next(&state);
			break;
		case PP_STREAM:
			value = (int32_t)(pattern_next(&state) % 129U) - 64;
			break;
		case PP_EDGES:
			value = pattern_edges8[(k + seed) % (sizeof(pattern_edges8) / sizeof(pattern_edges8[0]))];
			break;
		default:
			value = (int8_t)(k * 7U + 3U * seed);
			break;
		}
		data[k] = (int8_t)value;
	}
}

/* The saturation sweeps: every int32 value from -SWEEP_HALF to SWEEP_HALF, then the extremes. */
#define SWEEP_HALF 70000
static const int32_t sweep_extremes[] = {INT32_MIN, INT32_MIN + 1, -1073741824, -1000000, 1000000, 1073741823,
					 INT32_MAX - 1, INT32_MAX};
#define SWEEP_COUNT (2U * SWEEP_HALF + 1U + 8U)

static inline int32_t sweep_at(uint32_t index)
{
	return index <= 2U * SWEEP_HALF ? (int32_t)index - SWEEP_HALF : sweep_extremes[index - 2U * SWEEP_HALF - 1U];
}

#endif /* ZDSP_PACK_PATTERN_H_ */
