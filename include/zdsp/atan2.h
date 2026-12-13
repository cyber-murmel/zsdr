/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The angle of a complex value, in integers and floats (module atan2): the phase step from one I/Q sample to
 * the next, and the arctangent that the demodulators and the frequency estimates take of an accumulated sum.
 * Every function is inline: a loop calling it has it in its body, with the constant parameters folded. The
 * variants differ in what the callers measured and chose, and none is another's with a parameter changed:
 *
 * - zdsp_atan2_bangle(), the pcap decoders' and the MicroPython FSK modem's binary angle: a 15 bit quotient
 *   and a polynomial, 65536 to a turn. The quotient is a divide, or a table reciprocal where that wins
 *   (ZDSP_CAP_RECIP_DIV); zdsp_atan2_bangle_div() and zdsp_atan2_bangle_recip() are the two and give the
 *   same bits (the Python model of the modem, _fsk.py, shifts the major down only: the same result);
 * - zdsp_atan2_q16(), the GFSK receiver's frequency estimate: 64 bit inputs, a finer polynomial;
 * - zdsp_atan2_rad(), the float arctangent of the symbol rate estimate.
 *
 * A binary angle has 65536 to a turn. The arguments are (imag, real), as atan2() has them.
 */

#ifndef ZDSP_ATAN2_H_
#define ZDSP_ATAN2_H_

#include <zdsp/zdsp.h>

/* The host builds of the decoders have none: they define ALWAYS_INLINE on the command line. */
#if __has_include(<zephyr/toolchain.h>)
#include <zephyr/toolchain.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 2^31 / (2^14 + 64 i) rounded up in bits 9 .. 26, its step down to entry i + 1 in bits 0 .. 8: the reciprocal of
 * a 15-bit major from its top 8 bits, interpolated linearly, never below 1 / major (the chord of a convex
 * curve): the quotient comes out right or one too large, and the correction of zdsp_atan2_ratio_recip()
 * takes that away (every pair of 15-bit major and minor <= major is checked by tests/unit/zdsp_ops, suite zdsp_atan2).
 * One definition, in lib/dsp/atan2/atan2.c (module atan2).
 */
extern const uint32_t zdsp_atan2_recip[256];

/*
 * The leading zeros of @p value, 1 .. 2^31, through the exponent of value as a float: one less where
 * rounding carried it to the next power of 2. For the cores that have no count instruction and an FPU, where
 * __builtin_clz() calls a library function (ZDSP_CAP_CLZ_FLOAT).
 */
static ALWAYS_INLINE int zdsp_clz32_float(uint32_t value)
{
	const float as_float = (float)value;
	uint32_t float_bits;
	int exponent;

	memcpy(&float_bits, &as_float, sizeof(float_bits));
	exponent = (int)(float_bits >> 23) - 127;
	exponent -= (int)((value >> exponent) == 0U);
	return 31 - exponent;
}

/* The leading zeros of @p value, 1 .. 2^31: the count instruction, or the float exponent where the chip has none. */
static ALWAYS_INLINE int zdsp_clz32(uint32_t value)
{
#if defined(CONFIG_ZDSP_CAP_CLZ_FLOAT)
	return zdsp_clz32_float(value);
#else
	return __builtin_clz(value);
#endif
}

/*
 * The quotient of the binary angle: (minor << 15) / major of the top 15 bits of two values normalised to bit 31
 * (major_norm has its top one in bit 31, minor_norm <= major_norm), by divide.
 */
static ALWAYS_INLINE uint32_t zdsp_atan2_ratio_div(uint32_t major_norm, uint32_t minor_norm)
{
	const uint32_t m15 = major_norm >> 17, n15 = minor_norm >> 17;

	return (n15 << 15) / m15;
}

/*
 * The same quotient from the table: n15 times the reciprocal (2^31 / m15, at most 2^17, from the table and
 * the next 6 bits of major_norm), corrected once. Equal to zdsp_atan2_ratio_div() for every m15 and n15 <= m15.
 */
static ALWAYS_INLINE uint32_t zdsp_atan2_ratio_recip(uint32_t major_norm, uint32_t minor_norm)
{
	const uint32_t m15 = major_norm >> 17, n15 = minor_norm >> 17;
	const uint32_t entry = zdsp_atan2_recip[(major_norm >> 23) & 255U];
	const uint32_t rcp = (entry >> 9) - (((entry & 511U) * ((major_norm >> 17) & 63U)) >> 6);
	uint32_t quot = (n15 * rcp) >> 16;

	quot -= (uint32_t)(quot * m15 > (n15 << 15));
	return quot;
}

/*
 * The larger and the smaller of |imag| and |real|, both shifted left until the larger has its top one in bit 31
 * (the smaller is not above it, so loses nothing). False for 0 + j0.
 */
static ALWAYS_INLINE bool zdsp_atan2_normalise(int32_t imag, int32_t real, uint32_t *major_norm, uint32_t *minor_norm)
{
	const uint32_t abs_real = real >= 0 ? (uint32_t)real : -(uint32_t)real;
	const uint32_t abs_imag = imag >= 0 ? (uint32_t)imag : -(uint32_t)imag;
	const uint32_t major = abs_real >= abs_imag ? abs_real : abs_imag;
	const uint32_t minor = abs_real >= abs_imag ? abs_imag : abs_real;
	int shift;

	if (major == 0U) {
		return false;
	}
	shift = zdsp_clz32(major);
	*major_norm = major << shift;
	*minor_norm = minor << shift;
	return true;
}

/*
 * The angle from the quotient @p ratio (Q15, minor / major, 0 .. 32768): a polynomial for 0 .. 1/8 turn, then
 * the octant (|imag| > |real|), the half plane (real < 0) and the sign of imag. -32768 .. 32768 for -pi .. pi
 * (+32768 at pi itself, real < 0 and imag == 0: a caller that stores an int16 has -32768, the same angle).
 */
static ALWAYS_INLINE int32_t zdsp_atan2_octant(int32_t imag, int32_t real, int32_t ratio)
{
	const uint32_t abs_real = real >= 0 ? (uint32_t)real : -(uint32_t)real;
	const uint32_t abs_imag = imag >= 0 ? (uint32_t)imag : -(uint32_t)imag;
	int32_t angle = (ratio >> 2) + ((((ratio * (32768 - ratio)) >> 15) * 2847) >> 15);

	if (abs_imag > abs_real) {
		angle = 16384 - angle;
	}
	if (real < 0) {
		angle = 32768 - angle;
	}
	if (imag < 0) {
		angle = -angle;
	}
	return angle;
}

/*
 * The binary angle (65536 to a turn, 0.25 degrees) of real + j imag, the quotient by divide: the major cut to
 * its top 15 bits (a smaller one has been shifted up first, the quotient is the same). Argument order as atan2().
 */
static ALWAYS_INLINE int32_t zdsp_atan2_bangle_div(int32_t imag, int32_t real)
{
	uint32_t major_norm, minor_norm;

	if (!zdsp_atan2_normalise(imag, real, &major_norm, &minor_norm)) {
		return 0;
	}
	return zdsp_atan2_octant(imag, real, (int32_t)zdsp_atan2_ratio_div(major_norm, minor_norm));
}

/*
 * The same with the quotient from the reciprocal table (zdsp_atan2_recip, module atan2): the same bits. A load
 * and two multiplies in place of the divide, where that is faster (ZDSP_CAP_RECIP_DIV).
 */
static ALWAYS_INLINE int32_t zdsp_atan2_bangle_recip(int32_t imag, int32_t real)
{
	uint32_t major_norm, minor_norm;

	if (!zdsp_atan2_normalise(imag, real, &major_norm, &minor_norm)) {
		return 0;
	}
	return zdsp_atan2_octant(imag, real, (int32_t)zdsp_atan2_ratio_recip(major_norm, minor_norm));
}

/*
 * The binary angle with the quotient the chip does fastest: the table on the P4 and the S31 (the Bluetooth LE
 * decoder 16.5 against 20.0 ms on a fixed stream), the divide on the S3 (21.1 against 23.3 ms). Where
 * ZDSP_CAP_RECIP_DIV is set the caller needs module atan2 (the table); the preprocessor picks, so that a build
 * without it, even at -O0, never refers to the table.
 */
static ALWAYS_INLINE int32_t zdsp_atan2_bangle(int32_t imag, int32_t real)
{
#if defined(CONFIG_ZDSP_CAP_RECIP_DIV)
	return zdsp_atan2_bangle_recip(imag, real);
#else
	return zdsp_atan2_bangle_div(imag, real);
#endif
}

/* A binary angle into -32768 .. 32767: +32768 (pi) is -32768, the same angle. */
static ALWAYS_INLINE int32_t zdsp_atan2_wrap(int32_t angle)
{
	return (int32_t)(((uint32_t)(angle + 32768) & 0xFFFFU)) - 32768;
}

/*
 * The phase step from the first to the second sample (int16 I, Q): the angle of second conj(first), a binary
 * angle (zdsp_atan2_bangle()). The inputs are halved so that the products stay within 32 bits.
 */
static ALWAYS_INLINE int32_t zdsp_atan2_step(int16_t first_i, int16_t first_q, int16_t second_i, int16_t second_q)
{
	int32_t half_first_i = first_i >> 1, half_first_q = first_q >> 1;
	int32_t i = second_i >> 1, q = second_q >> 1;

	return zdsp_atan2_bangle(q * half_first_i - i * half_first_q, i * half_first_i + q * half_first_q);
}

/*
 * Turns (Q16, +-0.5, 65536 a turn) of the angle of real + j imag, to 0.0015 rad: the GFSK receiver's, for the
 * 64 bit sums of its symbols. Inputs below 2^48, the quotient of their 15 bit scaled ratio is 64 bit.
 */
static ALWAYS_INLINE int32_t zdsp_atan2_q16(int64_t imag, int64_t real)
{
	uint64_t abs_x = (uint64_t)(real < 0 ? -real : real), abs_y = (uint64_t)(imag < 0 ? -imag : imag);
	bool swap = abs_y > abs_x;
	uint64_t num = swap ? abs_x : abs_y, den = swap ? abs_y : abs_x;
	int64_t ratio, poly, turns;

	if (den == 0U) {
		return 0;
	}
	/* The ratio is at most 1: below 2^17 the quotient is one 32 bit division (no libgcc call). */
	ratio = den < (1ULL << 17) ? (int64_t)(((uint32_t)num << 15) / (uint32_t)den)
				   : (int64_t)((num << 15) / den);
	poly = ((25736 * ratio) >> 15) +
	       ((((ratio * (32768 - ratio)) >> 15) * (8018 + ((2172 * ratio) >> 15))) >> 15);
	turns = (poly * 20861) >> 16;
	if (swap) {
		turns = 16384 - turns;
	}
	if (real < 0) {
		turns = 32768 - turns;
	}
	return (int32_t)(imag < 0 ? -turns : turns);
}

/* atan(x) for |x| <= 1, error below 1e-5 rad (the 5 term odd minimax polynomial). */
static inline float zdsp_atan_unit(float arg)
{
	float sqr = arg * arg;

	return arg * (0.99986600f + sqr * (-0.33029950f + sqr * (0.18014100f + sqr * (-0.08513300f +
		      sqr * 0.02083510f))));
}

/* atan2(imag, real) in radians, error below 1e-5, with no libm call: for what runs once per estimate. */
static inline float zdsp_atan2_rad(float imag, float real)
{
	const float half_pi = 1.5707963f;
	float abs_re = real < 0.0f ? -real : real, abs_im = imag < 0.0f ? -imag : imag, ang;

	if (abs_re == 0.0f && abs_im == 0.0f) {
		return 0.0f;
	}
	ang = abs_im <= abs_re ? zdsp_atan_unit(abs_im / abs_re) : half_pi - zdsp_atan_unit(abs_re / abs_im);
	if (real < 0.0f) {
		ang = 2.0f * half_pi - ang;
	}
	return imag < 0.0f ? -ang : ang;
}

#ifdef __cplusplus
}
#endif

#endif /* ZDSP_ATAN2_H_ */
