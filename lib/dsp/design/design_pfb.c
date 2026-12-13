/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The channelizer's prototype low pass (zdsp_design_pfb_proto() of include/zdsp/design.h). A file of its own:
 * design.cmake builds it with -O2 and multiply-adds fused (-ffp-contract=fast, which -std=c17 alone keeps
 * apart), so that every app and test of a chip gets the same taps bit for bit, as zsdr_pfb.c did.
 */

#include <zdsp/design.h>

void zdsp_design_pfb_proto(float *taps, unsigned int channels, unsigned int taps_per_branch,
		       float stop_db, float gain)
{
	const unsigned int length_taps = channels * taps_per_branch;
	const float beta = zdsp_kaiser_beta(stop_db), i0_beta = zdsp_bessel_i0f(beta);
	const float mid = 0.5f * (float)(length_taps - 1U), span = 2.0f / (float)(length_taps - 1U);
	double sum = 0.0;

	/* One half, mirrored: length_taps is even, so the offset from the centre is never 0. */
	for (unsigned int tap_index = 0; tap_index < length_taps / 2U; tap_index++) {
		float offset = (float)tap_index - mid;
		float arg = (ZSDR_TAU_F / 2.0f) * offset / (float)channels;
		float ratio = offset * span;

		taps[tap_index] = sinf(arg) / arg *
				  zdsp_bessel_i0f(beta * sqrtf(fmaxf(1.0f - ratio * ratio, 0.0f))) /
				  i0_beta;
		taps[length_taps - 1U - tap_index] = taps[tap_index];
		sum += 2.0 * (double)taps[tap_index];
	}
	for (unsigned int tap_index = 0; tap_index < length_taps; tap_index++) {
		taps[tap_index] = (float)((double)taps[tap_index] * (double)gain / sum);
	}
}
