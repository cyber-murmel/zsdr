/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Filter design (module design, lib/dsp/design, plain C, no chip kernel): window shapes, sinc, the
 * Kaiser window's I0 and beta, and the tap builders of the receive and transmit filters. The small
 * functions are inline here; the builders are in design.c, the channelizer's two in design_pfb.c and
 * design_chancap.c (their own compile options, see design.cmake).
 *
 * Every builder reproduces the taps of one of the library's callers bit for bit, so the callers pass
 * their own window shape, beta, cutoff and number format. The arithmetic differs between callers on
 * purpose and is not unified (float against double, the sinc written as sinf or as zdsp_sincf, the
 * order of the products, the sum or the peak as the gain, round or truncate): a change to one
 * changes the filter of a receiver, which tests/unit/zdsp_design records. No Zephyr dependency.
 */

#ifndef ZDSP_DESIGN_H_
#define ZDSP_DESIGN_H_

#include <math.h>
#include <stdint.h>

#include <zsdr/zsdr_dsp.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Window shapes, in the order of gnuradio.fft.window's kinds. */
enum zdsp_window {
	/** 0.54 - 0.46 cos. */
	ZDSP_WIN_HAMMING,
	/** 0.5 - 0.5 cos. */
	ZDSP_WIN_HANN,
	/** 0.42 - 0.5 cos + 0.08 cos 2. */
	ZDSP_WIN_BLACKMAN,
	/** All ones. */
	ZDSP_WIN_RECT,
	/** Four-term Blackman-Harris. */
	ZDSP_WIN_BLACKMAN_HARRIS,
};

/**
 * @brief One window coefficient.
 *
 * @param kind Window shape.
 * @param index Index, 0 to @p span.
 * @param span The index of the window's far end: n - 1 for a symmetric window of n
 *        coefficients (filter design), n for a periodic one (spectra).
 * @return The coefficient at @p index.
 */
static inline float zdsp_window(enum zdsp_window kind, uint32_t index, uint32_t span)
{
	float angle_rad = ZSDR_TAU_F * (float)index / (float)span;

	switch (kind) {
	case ZDSP_WIN_HAMMING:
		return 0.54f - 0.46f * cosf(angle_rad);
	case ZDSP_WIN_HANN:
		return 0.5f - 0.5f * cosf(angle_rad);
	case ZDSP_WIN_BLACKMAN:
		return 0.42f - 0.5f * cosf(angle_rad) + 0.08f * cosf(2.0f * angle_rad);
	case ZDSP_WIN_RECT:
		return 1.0f;
	default:
		return 0.35875f - 0.48829f * cosf(angle_rad) + 0.14128f * cosf(2.0f * angle_rad) -
		       0.01168f * cosf(3.0f * angle_rad);
	}
}

/**
 * @brief One window coefficient in double precision (the host simulators and the tests' channels).
 *
 * The same shapes as zdsp_window(), not bit for bit its float values.
 *
 * @param kind Window shape.
 * @param index Index, 0 to @p span.
 * @param span The index of the window's far end.
 * @return The coefficient at @p index.
 */
static inline double zdsp_window_d(enum zdsp_window kind, uint32_t index, uint32_t span)
{
	double angle_rad = ZSDR_TAU * (double)index / (double)span;

	switch (kind) {
	case ZDSP_WIN_HAMMING:
		return 0.54 - 0.46 * cos(angle_rad);
	case ZDSP_WIN_HANN:
		return 0.5 - 0.5 * cos(angle_rad);
	case ZDSP_WIN_BLACKMAN:
		return 0.42 - 0.5 * cos(angle_rad) + 0.08 * cos(2.0 * angle_rad);
	case ZDSP_WIN_RECT:
		return 1.0;
	default:
		return 0.35875 - 0.48829 * cos(angle_rad) + 0.14128 * cos(2.0 * angle_rad) -
		       0.01168 * cos(3.0 * angle_rad);
	}
}

/**
 * @brief Normalized sinc.
 *
 * @param argument Argument.
 * @return sin(pi x) / (pi x), 1 near 0.
 */
static inline float zdsp_sincf(float argument)
{
	float angle_rad = ZSDR_TAU_F / 2.0f * argument;

	return fabsf(argument) < 1e-6f ? 1.0f : sinf(angle_rad) / angle_rad;
}

/**
 * @brief Normalized sinc in double precision (host tools, filter design).
 *
 * @param argument Argument.
 * @return sin(pi x) / (pi x), 1 near 0.
 */
static inline double zdsp_sinc(double argument)
{
	double angle_rad = ZSDR_TAU / 2.0 * argument;

	return fabs(argument) < 1e-9 ? 1.0 : sin(angle_rad) / angle_rad;
}

/**
 * @brief Modified Bessel function of the first kind, order 0, for Kaiser windows.
 *
 * The power series, stopped once a term no longer changes a float sum (the window betas in use
 * need some 20 terms).
 *
 * @param argument Argument.
 * @return I0(@p argument).
 */
static inline float zdsp_bessel_i0f(float argument)
{
	float sum = 1.0f, term = 1.0f;

	for (int k = 1; k < 50; k++) {
		float factor = argument / (2.0f * (float)k);

		term *= factor * factor;
		sum += term;
		if (term < 1e-9f * sum) {
			break;
		}
	}
	return sum;
}

/**
 * @brief Kaiser's beta for a stop band attenuation.
 *
 * A Kaiser window coefficient is I0(beta sqrt(1 - r^2)) / I0(beta), r from -1 to 1 over the
 * window (zdsp_bessel_i0f()).
 *
 * @param stop_db Stop band attenuation, dB.
 * @return beta (0 below 21 dB: a rectangular window).
 */
static inline float zdsp_kaiser_beta(float stop_db)
{
	if (stop_db > 50.0f) {
		return 0.1102f * (stop_db - 8.7f);
	}
	if (stop_db >= 21.0f) {
		return 0.5842f * powf(stop_db - 21.0f, 0.4f) + 0.07886f * (stop_db - 21.0f);
	}
	return 0.0f;
}

/** Flags of zdsp_design_lowpass_d(). */
enum zdsp_lowpass_flags {
	/**
	 * The sinc as sin(tau fc x) / (pi x), 2 fc at the centre, in place of 2 fc zdsp_sinc(2 fc x)
	 * (the host OFDM simulator wrote it so; the two differ in the last bits).
	 */
	ZDSP_LOWPASS_DIRECT_SINC = 1U,
	/** The window from the float zdsp_window(), cast to double, in place of zdsp_window_d(). */
	ZDSP_LOWPASS_FLOAT_WINDOW = 2U,
};

/**
 * @brief Windowed sinc low pass in double precision, not normalized.
 *
 * Tap k is 2 fc sinc(2 fc (k - (count - 1) / 2)) times the window at k of count - 1 (see the flags
 * for the sinc's other form and the float window). The caller normalizes (sum or peak) and quantizes.
 * A single tap (count 1) has no far end to span: its window is 1 (zdsp_window_d() of span 0 is NaN).
 *
 * @param taps Out: @p count taps, symmetric about the centre.
 * @param count Number of taps, at least 1.
 * @param cutoff_cycles Cutoff fc, cycles per sample (0.5: Nyquist).
 * @param kind Window shape.
 * @param flags Bits of enum zdsp_lowpass_flags.
 */
void zdsp_design_lowpass_d(double *taps, uint32_t count, double cutoff_cycles, enum zdsp_window kind,
			   unsigned int flags);

/**
 * @brief One tap of the Kaiser windowed sinc of the ring's decimators, in float.
 *
 * 2 fc zdsp_sincf(2 fc c) I0(beta sqrt(1 - r^2)) / I0(beta), c the offset from the centre, r = 2 c /
 * (count - 1). The sum or the peak and the Q15 rounding are the caller's.
 *
 * @param index Tap index, 0 to @p count - 1.
 * @param count Number of taps.
 * @param cutoff_cycles Cutoff fc, cycles per sample.
 * @param beta Kaiser beta.
 * @return The unnormalized tap.
 */
float zdsp_design_kaiser_tap(uint32_t index, uint32_t count, float cutoff_cycles, float beta);

/**
 * @brief Kaiser windowed sinc low pass in Q(@p shift), exact DC gain, in float.
 *
 * The taps sinf(tau fc c) / (pi c) (2 fc at the centre) times I0(beta sqrt(1 - r^2)) / I0(beta) are
 * scaled to a sum of 1 << @p shift as int16, each rounded (lroundf), and the rounding remainder goes
 * on the centre tap (an even count: halved on the two middle taps), keeping the taps symmetric
 * within 1.
 *
 * @param taps Out: @p count taps.
 * @param scratch @p count floats.
 * @param count Number of taps.
 * @param cutoff_cycles Cutoff fc, cycles per sample (0.5: Nyquist).
 * @param beta Kaiser beta (zdsp_kaiser_beta()).
 * @param shift Q format: the DC gain is 1 << shift.
 */
void zdsp_design_kaiser_lowpass_q(int16_t *taps, float *scratch, uint32_t count, float cutoff_cycles,
				  float beta, uint32_t shift);

/**
 * @brief The polyphase taps of a windowed sinc interpolator at the input's Nyquist frequency, Q15.
 *
 * One low pass of interp * taps_per_phase taps in double (zdsp_sinc((k - (total - 1) / 2) / interp)
 * times the float window), scaled to a sum of interp (DC gain 1 per phase) times 32767 and rounded
 * with lround, then split into @p interp phases: tap k of phase p is low pass tap p + k interp.
 *
 * @param coef Out: phase p, tap k at coef[p * stride + k].
 * @param stride Taps between the phases in @p coef.
 * @param interp Interpolation factor, the number of phases.
 * @param taps_per_phase Taps of a phase.
 * @param kind Window shape.
 * @param scratch interp * taps_per_phase doubles.
 */
void zdsp_design_interp_q15(int16_t *coef, uint32_t stride, uint32_t interp, uint32_t taps_per_phase,
			    enum zdsp_window kind, double *scratch);

/**
 * @brief The channelizer's prototype low pass in float (lib/dsp/design/design_pfb.c).
 *
 * @p channels * @p taps_per_branch taps to @p taps in natural order: the Kaiser windowed sinc of
 * cutoff fs / (2 channels), beta for @p stop_db, scaled to a DC gain of @p gain. The file builds
 * with contracted multiply-adds (-ffp-contract=fast, see design.cmake) as the bank always did, so
 * every build of a chip gets the same taps; the length must be even.
 *
 * @param taps Out: the prototype.
 * @param channels Channels M of the bank.
 * @param taps_per_branch Taps a polyphase branch.
 * @param stop_db Stop band attenuation, dB.
 * @param gain DC gain.
 */
void zdsp_design_pfb_proto(float *taps, unsigned int channels, unsigned int taps_per_branch,
		       float stop_db, float gain);

#ifdef __cplusplus
}
#endif

#endif /* ZDSP_DESIGN_H_ */
