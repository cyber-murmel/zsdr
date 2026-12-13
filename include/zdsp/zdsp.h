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

#include <zdsp/zdsp_asm.h>
#include <zsdr/zsdr_dsp.h>
#include <zsdr/zsdr_place.h>

/* arch_curr_cpu() for zdsp_vec_usable() of the CPU policy "the C model on the other core". */
#if defined(CONFIG_ZDSP_VEC_OFF_CORE_FALLBACK_C)
#include <zephyr/kernel.h>
#endif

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
 * The vector unit for a run of kernel calls: begin takes the unit, end gives the key back. The C backend
 * does nothing and returns 0.
 *
 * The preemption rule. The vector registers (and the unit's enable) are per core and no chip's thread
 * context saves them, so a run holds the interrupt lock of its core from begin to end: nothing else, no
 * thread, no interrupt, runs there meanwhile and the registers stay the run's own. The run must not
 * block or sleep, and is short. Every backend's begin does so. The kernels clobber q0-q7, QACC, XACC, SAR and
 * hardware loop 0 (on the S3 the equivalent state) and each sets every piece of unit state it reads. A
 * zdsp run must not share a core with a user of the unit that runs preemptibly unless that user locks
 * too (lib/zsdr/src/zsdr_pfbq.c does: every kernel step is between begin and end). A thread
 * that migrates between two runs is fine: begin enables the unit on the core it runs on.
 *
 * A chip whose unit is not on every core (ZDSP_CAP_VEC_PARTIAL_CORES) has a CPU policy, chosen by
 * Kconfig (ZDSP_VEC_OFF_CORE): the callers pin their threads to the core that has it (begin asserts it),
 * or the backends run their C model on the other core, zdsp_vec_usable() says which. In both, begin on
 * a core without the unit runs no vector instruction.
 */
unsigned int zdsp_vec_begin(void);
void zdsp_vec_end(unsigned int key);
unsigned int zdsp_vec_begin_c(void);
void zdsp_vec_end_c(unsigned int key);

/*
 * A self test of the vector unit for the bench: out = in + 0 for 8 int16 values, through a vector
 * register (loaded, added to a zeroed one, stored). Both pointers 16 byte aligned, a call inside begin and
 * end. The C backend copies. Built only with CONFIG_ZDSP_CORE_SMOKE (the bench).
 */
void zdsp_core_smoke(int16_t *out, const int16_t *input);
void zdsp_core_smoke_c(int16_t *out, const int16_t *input);

/*
 * Whether the kernels of the vector backends may run on this CPU now. Always true where the unit is on
 * every core (and with the policy "callers pin"); false on the cores without it under the policy "C
 * model on the other core". Valid while the thread cannot migrate (inside begin and end).
 */
#if defined(CONFIG_ZDSP_VEC_OFF_CORE_FALLBACK_C)
static ALWAYS_INLINE bool zdsp_vec_usable(void)
{
	return arch_curr_cpu()->id == CONFIG_ZDSP_CAP_VEC_CORE;
}

/*
 * The public symbol of a vector kernel under the policy "C model on the other core" as a thin C wrapper,
 * written in the backend's C file after the kernel's declaration; the .S names the kernel
 * ZDSP_KERN(name) (zdsp_asm.h). A function with a result: ZDSP_VEC_WRAP(ret, name, (params), (args)),
 * without: ZDSP_VEC_WRAP_VOID. Under the policy "callers pin" they expand to nothing, name is the kernel.
 * Example, for void zdsp_x_run(int16_t *buf, unsigned n):
 *
 *	ZDSP_VEC_WRAP_VOID(zdsp_x_run, (int16_t *buf, unsigned n), (buf, n))
 */
#define ZDSP_VEC_WRAP(ret, name, params, args)                                                     \
	ret name##_kern params;                                                                    \
	ZSDR_CODE(PACED_SAMPLE, name) ret name params                                              \
	{                                                                                          \
		if (zdsp_vec_usable()) {                                                           \
			return name##_kern args;                                                   \
		}                                                                                  \
		return name##_c args;                                                              \
	}

#define ZDSP_VEC_WRAP_VOID(name, params, args)                                                     \
	void name##_kern params;                                                                   \
	ZSDR_CODE(PACED_SAMPLE, name) void name params                                             \
	{                                                                                          \
		if (zdsp_vec_usable()) {                                                           \
			name##_kern args;                                                          \
		} else {                                                                           \
			name##_c args;                                                             \
		}                                                                                  \
	}
#else
static ALWAYS_INLINE bool zdsp_vec_usable(void)
{
	return true;
}

#define ZDSP_VEC_WRAP(ret, name, params, args)
#define ZDSP_VEC_WRAP_VOID(name, params, args)
#endif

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
