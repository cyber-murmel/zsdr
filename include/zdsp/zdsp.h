/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The DSP library's core (lib/dsp, prefix zdsp_): the complex int16 types, float helpers without a
 * library call, saturation, the Q15 cosine table and NCO, and the vector unit's begin and end. The
 * modules are in their own headers (rs.h, fe.h, copy.h, pow.h, gate.h, class.h). No Zephyr dependency
 * (the vector unit's begin and end aside, in the backend).
 *
 * Every vector function X has its C model X_c, always built, and the public X: the chip's kernel when
 * the build has one (lib/dsp/zdsp.cmake picks it from the capability symbols of Kconfig.caps), else
 * an alias of X_c. The two are bit for bit the same.
 */

#ifndef ZDSP_H_
#define ZDSP_H_

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The host builds of the decoders have none: they define ALWAYS_INLINE on the command line. */
#if __has_include(<zephyr/toolchain.h>)
#include <zephyr/toolchain.h>
#endif

#include <zsdr/zsdr_dsp.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The vector kernels take 16 byte aligned data. */
#define ZDSP_ALIGN __attribute__((aligned(16)))

/* The public name X of a function as an alias of its C model C_FN (the C backend), written after the model. */
#define ZDSP_ALIAS_OF(c_fn) __attribute__((alias(#c_fn)))

/* A complex int16 sample, Q15 (the interleaved layout of the I/Q streams). */
typedef struct {
	int16_t i, q;
} zdsp_cq15;

/* A complex int8 sample. */
typedef struct {
	int8_t i, q;
} zdsp_ci8;

#define ZDSP_COS_N 1024U

/*
 * The vector unit for a run of kernel calls: begin takes the unit (interrupts off, unit enabled on the
 * chips whose registers are not part of the thread context), end gives the key back. The C backend does
 * nothing and returns 0.
 */
unsigned int zdsp_vec_begin(void);
void zdsp_vec_end(unsigned int key);
unsigned int zdsp_vec_begin_c(void);
void zdsp_vec_end_c(unsigned int key);

/* Round half away from zero with the float unit, no library call (|x| < 2^31). */
static inline float zdsp_roundf(float value)
{
	return value + (value < 0.0f ? -0.5f : 0.5f);
}

/* Round to nearest even without a library call (|x| < 2^22): the float adder does it. */
static inline float zdsp_rintf(float value)
{
	const float big = 8388608.0f;
	float rounded = value >= 0.0f ? (value + big) - big : (value - big) + big;

	return rounded;
}

/* 1 / x for a positive normal float without the division of the ROM (about 100 cycles a call): the
 * exponent trick and three Newton steps (relative error below 1e-7); zdsp_recipf2: two steps (2e-4),
 * for the interpolated bin and the noise power. */
static inline float zdsp_recipf2(float value)
{
	union {
		float as_float;
		uint32_t as_bits;
	} bits_view = { .as_float = value };
	float reciprocal;

	bits_view.as_bits = 0x7EF311C7U - bits_view.as_bits;
	reciprocal = bits_view.as_float;
	reciprocal = reciprocal * (2.0f - value * reciprocal);
	reciprocal = reciprocal * (2.0f - value * reciprocal);
	return reciprocal;
}

static inline float zdsp_recipf(float value)
{
	union {
		float as_float;
		uint32_t as_bits;
	} bits_view = { .as_float = value };
	float reciprocal;

	bits_view.as_bits = 0x7EF311C7U - bits_view.as_bits;
	reciprocal = bits_view.as_float;
	reciprocal = reciprocal * (2.0f - value * reciprocal);
	reciprocal = reciprocal * (2.0f - value * reciprocal);
	reciprocal = reciprocal * (2.0f - value * reciprocal);
	return reciprocal;
}

/* sin of an angle in [-2 pi, 2 pi] in float (error below 1e-6), no library. */
static inline float zdsp_sinf(float angle_rad)
{
	const float pi_rad = 3.14159265f, tau = 6.28318531f, hpi = 1.57079633f;
	float angle_squared;

	if (angle_rad > pi_rad) {
		angle_rad -= tau;
	} else if (angle_rad < -pi_rad) {
		angle_rad += tau;
	}
	if (angle_rad > hpi) {
		angle_rad = pi_rad - angle_rad;
	} else if (angle_rad < -hpi) {
		angle_rad = -pi_rad - angle_rad;
	}
	angle_squared = angle_rad * angle_rad;
	return angle_rad * (1.0f + angle_squared * (-1.6666667e-1f + angle_squared * (8.3333333e-3f + angle_squared * (-1.9841270e-4f +
		    angle_squared * (2.7557319e-6f + angle_squared * -2.5052108e-8f)))));
}

/*
 * The one chip test in the library's headers (tests/host/test_zdsp_layout.py allows it here): the
 * saturation is inlined into every loop that uses it, and a function call or a backend would cost more
 * than the instruction it saves.
 */
#if defined(__XTENSA__)
/* clamps: saturate to a signed 16 bit value in one instruction */
static inline int16_t zdsp_sat16(int32_t value)
{
	int32_t clamped;

	__asm__("clamps %0, %1, 15" : "=a"(clamped) : "a"(value));
	return (int16_t)clamped;
}
#else
static inline int16_t zdsp_sat16(int32_t value)
{
	return value > 32767 ? 32767 : (value < -32768 ? -32768 : (int16_t)value);
}
#endif

/* Full wave cosine table, Q15 (sine is the same table a quarter turn back). */
static inline void zdsp_cos_init(int16_t *tab)
{
	for (uint32_t i = 0; i < ZDSP_COS_N; i++) {
		tab[i] = (int16_t)lrint(32767.0 * cos(ZSDR_TAU * i / ZDSP_COS_N));
	}
}

/* exp(j 2 pi ph / 2^32) in Q15, nearest table entry. */
static inline void zdsp_cs(const int16_t *tab, uint32_t phase, int32_t *cos_out, int32_t *sin_out)
{
	uint32_t i = (phase + (1U << 21)) >> 22;

	*cos_out = tab[i & (ZDSP_COS_N - 1)];
	*sin_out = tab[(i - 256U) & (ZDSP_COS_N - 1)];
}

/*
 * x exp(-j phi) in Q15 for the phase of zdsp_cs(): (re, im) = (re c + im s, im c - re s), each rounded
 * (+ 2^14 >> 15) and saturated to int16. The inputs are int16 values in int32: with c^2 + s^2 = 1 (Q15)
 * the sums stay below 2^31. The NCO's step stays with the caller (its rounding differs between receivers).
 */
static ALWAYS_INLINE void zdsp_rotate_q15(const int16_t *tab, uint32_t phase, int32_t *real, int32_t *imag)
{
	int32_t cos_value, sin_value;

	zdsp_cs(tab, phase, &cos_value, &sin_value);
	{
		const int32_t rot_real = (*real * cos_value + *imag * sin_value + 16384) >> 15;
		const int32_t rot_imag = (*imag * cos_value - *real * sin_value + 16384) >> 15;

		*real = zdsp_sat16(rot_real);
		*imag = zdsp_sat16(rot_imag);
	}
}

#ifdef __cplusplus
}
#endif

#endif /* ZDSP_H_ */
