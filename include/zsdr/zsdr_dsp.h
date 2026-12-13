/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file
 * @brief Small signal processing helpers shared by the library, the apps, the tests and the
 * host tools.
 *
 * The turn constant, an in-place radix-2 FFT and whole-cycle tone tables (windows, sinc and the
 * filter design are in <zdsp/design.h>). Header only, plain C and libm without Zephyr, so that host builds
 * (apps/link/tools, apps/osmosdr/tools) and the native_sim unit tests use the same code.
 */

#ifndef ZSDR_ZSDR_DSP_H_
#define ZSDR_ZSDR_DSP_H_

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @addtogroup zsdr_dsp
 * @{
 */

/** Radians per turn; pi is ZSDR_TAU / 2. */
#define ZSDR_TAU   6.28318530717958647692
/** ZSDR_TAU as a float. */
#define ZSDR_TAU_F 6.28318530717958647692f

/**
 * @brief Twiddle factors for zsdr_fft().
 *
 * @param tw_cos Out: cos(-tau k / n) for k below n / 2.
 * @param tw_sin Out: sin(-tau k / n) for k below n / 2.
 * @param n The largest transform the tables serve, a power of two.
 */
static inline void zsdr_fft_twiddles(float *tw_cos, float *tw_sin, uint32_t n)
{
	for (uint32_t k = 0; k < n / 2U; k++) {
		float a = -ZSDR_TAU_F * (float)k / (float)n;

		tw_cos[k] = cosf(a);
		tw_sin[k] = sinf(a);
	}
}

/**
 * @brief Forward FFT in place, radix 2, output in natural order (DC first).
 *
 * @param re Real parts, @p n entries.
 * @param im Imaginary parts, @p n entries.
 * @param n Points, a power of two up to @p tw_n.
 * @param tw_cos Twiddles of zsdr_fft_twiddles() for @p tw_n.
 * @param tw_sin Twiddles of zsdr_fft_twiddles() for @p tw_n.
 * @param tw_n The tables' transform size.
 */
static inline void zsdr_fft(float *re, float *im, uint32_t n, const float *tw_cos,
			       const float *tw_sin, uint32_t tw_n)
{
	for (uint32_t i = 1, j = 0; i < n; i++) {
		uint32_t bit = n >> 1;

		for (; (j & bit) != 0U; bit >>= 1) {
			j ^= bit;
		}
		j ^= bit;
		if (i < j) {
			float t = re[i];

			re[i] = re[j];
			re[j] = t;
			t = im[i];
			im[i] = im[j];
			im[j] = t;
		}
	}
	for (uint32_t len = 2; len <= n; len <<= 1) {
		uint32_t half = len >> 1;
		uint32_t step = tw_n / len;

		for (uint32_t i = 0; i < n; i += len) {
			for (uint32_t k = 0; k < half; k++) {
				float wr = tw_cos[k * step];
				float wi = tw_sin[k * step];
				uint32_t a = i + k;
				uint32_t b = a + half;
				float xr = re[b] * wr - im[b] * wi;
				float xi = re[b] * wi + im[b] * wr;

				re[b] = re[a] - xr;
				im[b] = im[a] - xi;
				re[a] += xr;
				im[a] += xi;
			}
		}
	}
}

/**
 * @brief The period of a seamless tone loop.
 *
 * Searches the lengths from @p n_max down to @p n_min for the one whose whole number of
 * cycles comes closest to @p hz, and stops at the first within 1 Hz.
 *
 * @param hz Tone frequency, Hz, either sign.
 * @param fs Sample rate, Hz.
 * @param n_min Shortest period, at least 1.
 * @param n_max Longest period, at least @p n_min.
 * @param cycles Out: whole cycles in the period (negative for negative @p hz).
 * @return The period length in samples.
 */
static inline size_t zsdr_tone_period(double hz, double fs, size_t n_min, size_t n_max,
					 long *cycles)
{
	double best = INFINITY;
	size_t n = n_max;

	*cycles = 0;
	for (size_t len = n_max; len >= n_min && len > 0U; len--) {
		long c = lround(hz * (double)len / fs);
		double err = fabs((double)c * fs / (double)len - hz);

		if (err < best) {
			best = err;
			n = len;
			*cycles = c;
			if (err < 1.0) {
				break;
			}
		}
	}
	return n;
}

/**
 * @brief Phase of one sample of a tone period.
 *
 * @param cycles Whole cycles in the period, from zsdr_tone_period().
 * @param k Sample index.
 * @param n Period length.
 * @return The phase of sample @p k in radians, 0 to tau, reduced in turns first so that
 *         long periods keep their precision.
 */
static inline double zsdr_tone_phase(long cycles, size_t k, size_t n)
{
	double t = (double)cycles * (double)k / (double)n;

	return ZSDR_TAU * (t - floor(t));
}

/** @} */

#ifdef __cplusplus
}
#endif

#endif /* ZSDR_ZSDR_DSP_H_ */
