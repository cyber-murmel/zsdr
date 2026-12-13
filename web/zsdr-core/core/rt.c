// SPDX-License-Identifier: GPL-3.0-or-later
#include "rt.h"

#include <stddef.h>

#define ARENA_BYTES (2u * 1024u * 1024u)
#define LN2 0.69314718055994530942

static uint8_t arena[ARENA_BYTES] __attribute__((aligned(16)));
static uint32_t arena_used_bytes;

void rt_reset_arena(void)
{
	for (uint32_t i = 0; i < arena_used_bytes; i++) {
		arena[i] = 0;
	}
	arena_used_bytes = 0;
}

void *rt_alloc_bytes(uint32_t length_bytes)
{
	uint32_t padded_bytes = (length_bytes + 15u) & ~15u;

	if (padded_bytes > ARENA_BYTES - arena_used_bytes) {
		return NULL;
	}
	void *block = &arena[arena_used_bytes];

	arena_used_bytes += padded_bytes;
	return block;
}

/* Taylor series on |x| <= pi/4: 9 terms reach 1e-17 there. */
static double sin_series(double x)
{
	double square = x * x;
	double term = x;
	double sum = x;

	for (int order = 1; order <= 9; order++) {
		term *= -square / ((2 * order) * (2 * order + 1));
		sum += term;
	}
	return sum;
}

static double cos_series(double x)
{
	double square = x * x;
	double term = 1.0;
	double sum = 1.0;

	for (int order = 1; order <= 9; order++) {
		term *= -square / ((2 * order - 1) * (2 * order));
		sum += term;
	}
	return sum;
}

/* Reduce to a quadrant count and a remainder in [-pi/4, pi/4]. */
static double reduce_quadrant(double angle_rad, int *quadrant)
{
	double quarters = angle_rad / (PI_RAD / 2);
	long nearest = (long)(quarters + (quarters < 0 ? -0.5 : 0.5));

	*quadrant = (int)(nearest & 3);
	return angle_rad - (double)nearest * (PI_RAD / 2);
}

double rt_sin_rad(double angle_rad)
{
	int quadrant;
	double rest = reduce_quadrant(angle_rad, &quadrant);

	switch (quadrant) {
	case 0:
		return sin_series(rest);
	case 1:
		return cos_series(rest);
	case 2:
		return -sin_series(rest);
	default:
		return -cos_series(rest);
	}
}

double rt_cos_rad(double angle_rad)
{
	return rt_sin_rad(angle_rad + PI_RAD / 2);
}

/* log2(m) for m in [1, 2) as 2/ln2 * atanh(t), t = (m - 1) / (m + 1) <= 1/3: the odd series to t^9 is
 * good to 2e-5, and needs one divide for 4 lanes. */
f32x4 rt_log2_f32x4(f32x4 value)
{
	i32x4 bits = (i32x4)value;
	i32x4 exponent = (bits >> 23) - 127;
	i32x4 mantissa_bits = (bits & 0x007fffff) | 0x3f800000;
	f32x4 mantissa = (f32x4)mantissa_bits;
	f32x4 one = {1.f, 1.f, 1.f, 1.f};
	f32x4 ratio = (mantissa - one) / (mantissa + one);
	f32x4 ratio_squared = ratio * ratio;
	f32x4 series = one + ratio_squared * (one / 3.f + ratio_squared * (one / 5.f
		+ ratio_squared * (one / 7.f + ratio_squared * (one / 9.f))));
	f32x4 two_over_ln2 = {(float)(2 / LN2), (float)(2 / LN2), (float)(2 / LN2), (float)(2 / LN2)};
	f32x4 exponent_f = {(float)exponent[0], (float)exponent[1], (float)exponent[2], (float)exponent[3]};

	return exponent_f + two_over_ln2 * ratio * series;
}

#ifdef __wasm__
/* The compiler lowers struct copies and zeroing to these calls. -fno-builtin keeps these loops from
 * being recognised as memcpy again. */
void *memcpy(void *restrict dest, const void *restrict src, size_t length_bytes)
{
	uint8_t *to = dest;
	const uint8_t *from = src;

	for (size_t i = 0; i < length_bytes; i++) {
		to[i] = from[i];
	}
	return dest;
}

void *memset(void *dest, int value, size_t length_bytes)
{
	uint8_t *to = dest;

	for (size_t i = 0; i < length_bytes; i++) {
		to[i] = (uint8_t)value;
	}
	return dest;
}
#endif
