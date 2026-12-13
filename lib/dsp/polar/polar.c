/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The reference of module polar (include/zdsp/polar.h): the bit exact binary angle of atan2.h and the
 * magnitude as the exact square root rounded to the nearest integer.
 */

#include <zdsp/atan2.h>
#include <zdsp/polar.h>

/* Floor of the square root of @p value, by the bitwise method started at the value's top bit pair. */
static uint32_t floor_sqrt(uint32_t value)
{
	uint32_t root = 0;
	uint32_t bit;

	if (value == 0U) {
		return 0;
	}
	bit = 1U << (30 - (zdsp_clz32(value) & ~1));
	for (; bit != 0U; bit >>= 2) {
		if (value >= root + bit) {
			value -= root + bit;
			root = (root >> 1) + bit;
		} else {
			root >>= 1;
		}
	}
	return root;
}

/* The square root of @p value rounded to the nearest integer: one up where value exceeds root^2 + root. */
static uint32_t round_sqrt(uint32_t value)
{
	const uint32_t root = floor_sqrt(value);

	return root + (uint32_t)(value - root * root > root);
}

void zdsp_polar_run_c(const int16_t *i, const int16_t *q, int16_t *phase, uint16_t *magnitude,
		      uint32_t sample_count)
{
	for (uint32_t k = 0; k < sample_count; k++) {
		const int32_t real = i[k], imag = q[k];

		phase[k] = (int16_t)zdsp_atan2_wrap(zdsp_atan2_bangle(imag, real));
		magnitude[k] = (uint16_t)round_sqrt((uint32_t)(real * real) + (uint32_t)(imag * imag));
	}
}

#if defined(ZDSP_POLAR_BACKEND_C)
void zdsp_polar_run(const int16_t *i, const int16_t *q, int16_t *phase, uint16_t *magnitude,
		    uint32_t sample_count) ZDSP_ALIAS_OF(zdsp_polar_run_c);
#endif
