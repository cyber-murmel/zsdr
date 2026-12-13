/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Third order CIC decimator, the integrator and comb core of one channel (module cic). Per sample and
 * inline: the caller keeps its own input unpacking, the decimation loop, the scaling, the clamp and the
 * count of outputs it drops while the filter fills. No kernel and no C model beyond this code: the sums
 * wrap modulo 2^32 on purpose (only differences matter), in unsigned arithmetic, so that the wrap is
 * defined; the result is exact while the sample's range times R^3 fits in 32 bits.
 *
 * One struct zdsp_cic3 per channel (I and Q are two). The state is resumable: copy it to a local for a
 * run and back after it, so that the compiler keeps it in registers whatever the outputs alias.
 */

#ifndef ZDSP_CIC_H_
#define ZDSP_CIC_H_

#include <stdint.h>

#include <zdsp/zdsp.h>

#ifdef __cplusplus
extern "C" {
#endif

struct zdsp_cic3 {
	/* Integrators, at the input rate. */
	uint32_t integ1, integ2, integ3;
	/* Comb delays, at the output rate. */
	uint32_t delay1, delay2, delay3;
};

/* One input sample (@p sample, any int32 whose sums stay exact for the caller's R) through the three integrators. */
static ALWAYS_INLINE void zdsp_cic3_integrate(struct zdsp_cic3 *state, int32_t sample)
{
	state->integ1 += (uint32_t)sample;
	state->integ2 += state->integ1;
	state->integ3 += state->integ2;
}

/*
 * The output at the end of every R input samples: the last integrator through the three combs (x minus its
 * previous value, three times), unscaled. The combs advance on every call, also on the outputs the caller
 * drops while the filter fills.
 */
static ALWAYS_INLINE int32_t zdsp_cic3_comb(struct zdsp_cic3 *state)
{
	const uint32_t comb1 = state->integ3 - state->delay1;
	const uint32_t comb2 = comb1 - state->delay2;
	const uint32_t comb3 = comb2 - state->delay3;

	state->delay1 = state->integ3;
	state->delay2 = comb1;
	state->delay3 = comb2;
	return (int32_t)comb3;
}

#ifdef __cplusplus
}
#endif

#endif /* ZDSP_CIC_H_ */
