/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The channelizer's Kaiser low pass in Q(shift) (zdsp_design_kaiser_lowpass_q() of include/zdsp/design.h).
 * A file of its own: design.cmake builds it with -O3 and multiply-adds fused (-ffp-contract=fast), as
 * zsdr_chancap.c did when the design was inline there, so that the taps keep every bit (the sinc,
 * the window and the sum contract differently without it).
 */

#include <zdsp/design.h>

/* The rounding remainder on the centre tap(s), keeping the taps symmetric within 1. */
static void put_remainder_on_centre(int16_t *taps, uint32_t count, int32_t remainder)
{
	if ((count & 1U) != 0U) {
		taps[count / 2U] = (int16_t)(taps[count / 2U] + remainder);
		return;
	}
	int32_t half = remainder / 2;

	taps[count / 2U - 1U] = (int16_t)(taps[count / 2U - 1U] + half);
	taps[count / 2U] = (int16_t)(taps[count / 2U] + (remainder - half));
}

void zdsp_design_kaiser_lowpass_q(int16_t *taps, float *scratch, uint32_t count, float cutoff_cycles,
				  float beta, uint32_t shift)
{
	const int32_t one = (int32_t)(1U << shift);
	float sum = 0.0f;
	float i0_beta = zdsp_bessel_i0f(beta), mid = ((float)count - 1.0f) / 2.0f;
	int32_t tap_sum = 0;

	for (uint32_t i = 0; i < count; i++) {
		float offset = (float)i - mid, position = 2.0f * offset / ((float)count - 1.0f);
		float sinc = offset == 0.0f ? 2.0f * cutoff_cycles
					    : sinf(ZSDR_TAU_F * cutoff_cycles * offset) /
						      ((ZSDR_TAU_F / 2.0f) * offset);
		float window_value = zdsp_bessel_i0f(beta * sqrtf(1.0f - position * position)) / i0_beta;

		scratch[i] = sinc * window_value;
		sum += scratch[i];
	}
	for (uint32_t i = 0; i < count; i++) {
		taps[i] = (int16_t)lroundf(scratch[i] / sum * (float)one);
		tap_sum += taps[i];
	}
	put_remainder_on_centre(taps, count, one - tap_sum);
}
