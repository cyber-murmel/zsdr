/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The input patterns of the FFT records (golden.h): integers only, so the record and the test see the
 * same samples on any host. Shared by the test and by the program that recorded golden.h.
 */

#ifndef ZDSP_FFT16_PATTERN_H_
#define ZDSP_FFT16_PATTERN_H_

#include <stdint.h>

enum fft_pattern {
	PAT_SMALL,   /* random, +-2047 */
	PAT_RADIO,   /* random, +-16352 (a 10 bit sample << 5, the scan's full scale) */
	PAT_FULL,    /* random, a quarter of the values at the int16 extremes */
	PAT_IMPULSE, /* full scale at index 0 */
	PAT_OFFSET,  /* a small impulse at index 1 */
	PAT_DC,      /* every pair (32767, -32768) */
	PAT_NYQUIST, /* alternating +-32767 in I, 0 in Q */
	PAT_RAMP,    /* a counter that wraps */
	PAT_COUNT
};

static inline uint32_t pattern_next(uint32_t *state)
{
	*state = *state * 1664525U + 1013904223U;
	return *state >> 8;
}

/* n complex points of @p pattern into @p data (2 n int16). */
static inline void pattern_fill(int16_t *data, uint32_t n, enum fft_pattern pattern)
{
	uint32_t state = 0x1234567U + (uint32_t)pattern * 7919U + n;

	for (uint32_t i = 0; i < n; i++) {
		int32_t re = 0, im = 0;

		switch (pattern) {
		case PAT_SMALL:
			re = (int32_t)(pattern_next(&state) % 4095U) - 2047;
			im = (int32_t)(pattern_next(&state) % 4095U) - 2047;
			break;
		case PAT_RADIO:
			re = (int32_t)(pattern_next(&state) % 32705U) - 16352;
			im = (int32_t)(pattern_next(&state) % 32705U) - 16352;
			break;
		case PAT_FULL:
			re = (int16_t)pattern_next(&state);
			im = (int16_t)pattern_next(&state);
			if ((pattern_next(&state) & 3U) == 0U) {
				re = (pattern_next(&state) & 1U) ? 32767 : -32768;
			}
			if ((pattern_next(&state) & 3U) == 0U) {
				im = (pattern_next(&state) & 1U) ? 32767 : -32768;
			}
			break;
		case PAT_IMPULSE:
			re = i == 0U ? 32767 : 0;
			break;
		case PAT_OFFSET:
			re = i == 1U ? 1000 : 0;
			im = i == 1U ? -2000 : 0;
			break;
		case PAT_DC:
			re = 32767;
			im = -32768;
			break;
		case PAT_NYQUIST:
			re = (i & 1U) ? -32767 : 32767;
			break;
		default:
			re = (int16_t)(i * 113U);
			im = (int16_t)(i * 211U + 5U);
			break;
		}
		data[2U * i] = (int16_t)re;
		data[2U * i + 1U] = (int16_t)im;
	}
}

#endif /* ZDSP_FFT16_PATTERN_H_ */
