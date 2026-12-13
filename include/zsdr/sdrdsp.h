/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Generic int16 DSP of the soft radios (lib/sdrdsp): float helpers without a library call, Q15
 * cosine table and NCO, saturation, the Kaiser windowed sinc tap table, the halfband decimator,
 * and the vector kernels of the ESP32-S3 (PIE) for resampling, the front end and the power sum,
 * each with its bit exact C model. No Zephyr dependency (the vector unit's begin and end aside).
 *
 * SDRDSP_PIE_KERN: the kernels (sdrdsp_pie.S) and models are built. SDRDSP_PIE_HOST (host
 * builds, with SDRDSP_PIE_KERN): the models stand in for the kernels.
 */

#ifndef ZSDR_SDRDSP_H_
#define ZSDR_SDRDSP_H_

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <zsdr/zsdr_dsp.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SDR_COS_N 1024U

/* Round half away from zero with the float unit, no library call (|x| < 2^31). */
static inline float sdr_roundf(float value)
{
	return value + (value < 0.0f ? -0.5f : 0.5f);
}

/* Round to nearest even without a library call (|x| < 2^22): the float adder does it. */
static inline float sdr_rintf(float value)
{
	const float big = 8388608.0f;
	float rounded = value >= 0.0f ? (value + big) - big : (value - big) + big;

	return rounded;
}

/* 1 / x for a positive normal float without the division of the ROM (about 100 cycles a call): the
 * exponent trick and three Newton steps (relative error below 1e-7); sdr_recipf2: two steps (2e-4),
 * for the interpolated bin and the noise power. */
static inline float sdr_recipf2(float value)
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

static inline float sdr_recipf(float value)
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
static inline float sdr_sinf(float angle_rad)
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

#if defined(__XTENSA__)
/* clamps: saturate to a signed 16 bit value in one instruction */
static inline int16_t sdr_sat16(int32_t value)
{
	int32_t clamped;

	__asm__("clamps %0, %1, 15" : "=a"(clamped) : "a"(value));
	return (int16_t)clamped;
}
#else
static inline int16_t sdr_sat16(int32_t value)
{
	return value > 32767 ? 32767 : (value < -32768 ? -32768 : (int16_t)value);
}
#endif

/* Full wave cosine table, Q15 (sine is the same table a quarter turn back). */
static inline void sdr_cos_init(int16_t *tab)
{
	for (uint32_t i = 0; i < SDR_COS_N; i++) {
		tab[i] = (int16_t)lrint(32767.0 * cos(ZSDR_TAU * i / SDR_COS_N));
	}
}

/* exp(j 2 pi ph / 2^32) in Q15, nearest table entry. */
static inline void sdr_cs(const int16_t *tab, uint32_t phase, int32_t *cos_out, int32_t *sin_out)
{
	uint32_t i = (phase + (1U << 21)) >> 22;

	*cos_out = tab[i & (SDR_COS_N - 1)];
	*sin_out = tab[(i - 256U) & (SDR_COS_N - 1)];
}

/* Tap table: (phases + 1) x nt Q15 taps of the Kaiser (beta 8) windowed sinc, cutoff fc BW
 * (0.5: BW / 2), half width hw chips, for the fractional positions f / phases of the output
 * instant. */
static inline void sdr_taps_init(int16_t *taps, double samples_per_chip, uint32_t tap_count, uint32_t stride_taps, uint32_t phases,
				  double half_width_chips, double cutoff, double off)
{
	const float beta = 8.0f;
	const double i0b = (double)zsdr_bessel_i0f(beta);

	for (uint32_t phase_index = 0; phase_index <= phases; phase_index++) {
		double fraction = off + (double)phase_index / phases;

		for (uint32_t tap_index = 0; tap_index < tap_count; tap_index++) {
			double tap_offset = (tap_index - fraction) / samples_per_chip;
			double kaiser_arg = 1.0 - (tap_offset / half_width_chips) * (tap_offset / half_width_chips);
			double window_value = 0.0, tap_value;
			long q;

			if (fabs(tap_offset) < half_width_chips) {
				window_value = (double)zsdr_bessel_i0f((float)((double)beta * sqrt(kaiser_arg < 0 ? 0 : kaiser_arg))) / i0b;
			}
			tap_value = 2.0 * cutoff * zsdr_sinc(2.0 * cutoff * tap_offset) * window_value / samples_per_chip;
			q = lrint(tap_value * 32768.0);
			taps[phase_index * stride_taps + tap_index] = (int16_t)(q > 32767 ? 32767 : (q < -32768 ? -32768 : q));
		}
		for (uint32_t tap_index = tap_count; tap_index < stride_taps; tap_index++) {
			taps[phase_index * stride_taps + tap_index] = 0;
		}
	}
}

/*
 * The halfband decimator (kernel sdr_pie_hb, used by lora_phy.c): 23 taps h[0..22], the nonzero ones at the
 * even indices (tab[0..11] = h[0], h[2] .. h[22]) and the centre h[11] (tab[12]). The input samples
 * (complex, I and Q interleaved) of even and of odd index are kept apart: E[p] = x[2 p], O[p] = x[2 p + 1].
 * Output m is the filter over x[2 m - 22 .. 2 m]: tab[k] E[m - 11 + k] (k < 12) and tab[12] O[m - 6]. In
 * the scratch arrays the first new even sample is at index SDR_HB_HE and the first new odd one at
 * SDR_HB_HO, so with e and o at the scratch index of output j: tab[k] e[j + 1 + k], tab[12] o[j + 2].
 * Each part is the sum floored, shifted by 15 and saturated (no rounding: the DC remover that follows
 * takes the half LSB out). The sum is exact in 32 bits: the taps' absolute sum is 51.9 k, times 32768
 * is below 2^31.
 */
#define SDR_HB_TAPS 23U
#define SDR_HB_HE   12U
#define SDR_HB_HO   8U
static inline void sdr_hb_one(const int16_t *even, const int16_t *odd, const int16_t *tab, int16_t *out)
{
	for (uint32_t component = 0; component < 2U; component++) {
		int32_t acc = tab[12] * (int32_t)odd[4U + component];

		for (uint32_t k = 0; k < 12U; k++) {
			acc += tab[k] * (int32_t)even[2U * (k + 1U) + component];
		}
		acc >>= 15;
		out[component] = (int16_t)(acc > 32767 ? 32767 : (acc < -32768 ? -32768 : acc));
	}
}

#if defined(SDRDSP_PIE_KERN)
/* sdrdsp_pie.S (the vector unit, interrupts off between begin and end), see there. */
#if !defined(SDRDSP_PIE_HOST)
unsigned int sdr_pie_begin(void);
void sdr_pie_end(unsigned int key);
#endif
void sdr_pie_rs(const int16_t *xi, const int16_t *xq, const int16_t *h, uint32_t nvec, int16_t *oi,
		 int16_t *oq);
/* The input history's size in samples (the planes are mirrored: 2 SDR_HBUF each; sdr_pie_rs_g
 * takes the index mod 512). */
#define SDR_HBUF 512U
/*
 * sdr_pie_rs_g's job: resampler outputs from position pos in steps of step, until nmax of them
 * are done or pos is past pmax (signed difference, so the span stays below 512 samples). pos and
 * n are results too.
 */
struct sdr_pie_rsg {
	uint32_t pos, step; /* index mod 1024 << 22 | 22 bit fraction; in and out (pos) */
	uint32_t pmax, nmax;
	const int16_t *hbi, *hbq, *taps;
	uint32_t nvec;
	int16_t *oi, *oq;
	uint32_t n;
};
void sdr_pie_rs_g(struct sdr_pie_rsg *job);
/* sdr_pie_fe's job. */
struct sdr_pie_fe_job {
	const int16_t *iq;
	uint32_t blocks;
	int16_t *hbi, *hbq;
	uint32_t flags; /* bit 0: invert Q, bit 1: rotate */
	uint32_t ph, ph_step; /* the first block's phase, the step of a block (8 samples) */
	const int16_t *cos_tab;
	const int16_t *consts; /* XLP, XLN, KI, KQ, G, C8, S8: 8 int16 each, 16 byte aligned */
	uint32_t mirror; /* every block is stored a second time this many samples further (0: in place) */
};
void sdr_pie_fe(const struct sdr_pie_fe_job *job);
/*
 * sdr_pie_hb's job, two steps in one call. 1: nb blocks of 8 input samples (x: interleaved I, Q, any 4
 * byte alignment, reads up to 32 bytes past the last block) are split into the 4 even and the 4 odd
 * samples of the block: the evens to e, the odds to o (16 byte aligned, 16 bytes a block). 2: ng groups
 * of 4 outputs from the scratch arrays ein and oin (16 byte aligned, the window of output 0, see
 * sdr_hb_one): out (16 byte aligned) gets 4 samples, I and Q interleaved, a group. taps: sdr_hb_one's
 * table, 16 byte aligned.
 */
struct sdr_pie_hb_job {
	const int16_t *x;
	uint32_t nb;
	int16_t *e, *o;
	uint32_t ng;
	const int16_t *ein, *oin;
	int16_t *out;
	const int16_t *taps;
};
void sdr_pie_hb(const struct sdr_pie_hb_job *job);
/* n blocks of 8 samples of two planes (16 byte aligned) to the history and its mirror 512 on. */
void sdr_pie_cp(const int16_t *si, const int16_t *sq, int16_t *di, int16_t *dq, uint32_t n);
/* The sum of re^2 + im^2 over n bins of an interleaved int16 spectrum (16 byte aligned, n a
 * multiple of 4), exact up to 2^31 - 1 and that beyond; within sdr_pie_begin(). */
uint32_t sdr_pie_powsum(const int16_t *x, uint32_t n);

/* sdrdsp_pie_model.c: each kernel in C, bit for bit (`slora pietest` compares them on the board). */
void sdr_pie_rs_model(const int16_t *xi, const int16_t *xq, const int16_t *h, uint32_t nvec,
		       int16_t *oi, int16_t *oq);
void sdr_pie_rs_g_model(struct sdr_pie_rsg *job);
void sdr_pie_fe_model(const struct sdr_pie_fe_job *job);
void sdr_pie_cp_model(const int16_t *si, const int16_t *sq, int16_t *di, int16_t *dq, uint32_t n);
void sdr_pie_hb_model(const struct sdr_pie_hb_job *job);
uint32_t sdr_pie_powsum_model(const int16_t *x, uint32_t n);

#if defined(SDRDSP_PIE_HOST)
/* The host: the models in place of the kernels (no vector unit, nothing to switch off). */
#define sdr_pie_rs sdr_pie_rs_model
#define sdr_pie_rs_g sdr_pie_rs_g_model
#define sdr_pie_fe sdr_pie_fe_model
#define sdr_pie_cp sdr_pie_cp_model
#define sdr_pie_hb sdr_pie_hb_model
#define sdr_pie_powsum sdr_pie_powsum_model
static inline unsigned int sdr_pie_begin(void)
{
	return 0;
}
static inline void sdr_pie_end(unsigned int key)
{
	(void)key;
}
#endif
#endif

#ifdef __cplusplus
}
#endif

#endif /* ZSDR_SDRDSP_H_ */
