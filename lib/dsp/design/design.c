/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Filter design, the C model (module design has no chip kernel): the tap builders of include/zdsp/design.h.
 * Each is the arithmetic of the caller it came from, expression by expression (the order of the
 * products and the casts decide the last bits): tests/unit/zdsp_design holds their outputs, recorded
 * from the callers' own code before it moved here. Change a builder and its record together.
 */

#include <stdbool.h>

#include <zdsp/design.h>

/* The window at tap @p index of @p count; a single tap has no span to the far end, its window is 1. */
static double window_of_lowpass(enum zdsp_window kind, uint32_t index, uint32_t count, bool float_window)
{
	if (count == 1U) {
		return 1.0;
	}
	return float_window ? (double)zdsp_window(kind, index, count - 1U)
			    : zdsp_window_d(kind, index, count - 1U);
}

void zdsp_design_lowpass_d(double *taps, uint32_t count, double cutoff_cycles, enum zdsp_window kind,
			   unsigned int flags)
{
	const bool float_window = (flags & ZDSP_LOWPASS_FLOAT_WINDOW) != 0U;

	for (uint32_t k = 0; k < count; k++) {
		double offset = (double)k - (double)(count - 1U) / 2.0;
		double window_value = window_of_lowpass(kind, k, count, float_window);

		if ((flags & ZDSP_LOWPASS_DIRECT_SINC) != 0U) {
			taps[k] = (offset == 0.0 ? 2.0 * cutoff_cycles
						 : sin(ZSDR_TAU * cutoff_cycles * offset) /
							   (ZSDR_TAU / 2.0 * offset)) *
				  window_value;
		} else {
			taps[k] = 2.0 * cutoff_cycles * zdsp_sinc(2.0 * cutoff_cycles * offset) *
				  window_value;
		}
	}
}

float zdsp_design_kaiser_tap(uint32_t index, uint32_t count, float cutoff_cycles, float beta)
{
	float centered = (float)index - 0.5f * (float)(count - 1U);
	float sinc_arg = 2.0f * cutoff_cycles * centered;
	float sinc = zdsp_sincf(sinc_arg);
	float ratio = 2.0f * centered / (float)(count - 1U);

	return 2.0f * cutoff_cycles * sinc *
	       zdsp_bessel_i0f(beta * sqrtf(fmaxf(0.0f, 1.0f - ratio * ratio))) / zdsp_bessel_i0f(beta);
}

void zdsp_design_interp_q15(int16_t *coef, uint32_t stride, uint32_t interp, uint32_t taps_per_phase,
			    enum zdsp_window kind, double *scratch)
{
	uint32_t total_taps = interp * taps_per_phase;
	double sum = 0.0;

	for (uint32_t k = 0; k < total_taps; k++) {
		double sinc_arg = ((double)k - (double)(total_taps - 1U) / 2.0) / (double)interp;

		scratch[k] = zdsp_sinc(sinc_arg) * (double)zdsp_window(kind, k, total_taps - 1U);
		sum += scratch[k];
	}
	for (uint32_t phase = 0; phase < interp; phase++) {
		for (uint32_t k = 0; k < taps_per_phase; k++) {
			coef[phase * stride + k] = (int16_t)lround(scratch[phase + k * interp] *
								   (double)interp / sum * 32767.0);
		}
	}
}
