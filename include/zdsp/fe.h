/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Front end (module fe): DC removal, clamp, gain and rotation of raw samples into the history planes, and the
 * halfband decimator. Kernels: lib/dsp/fe/fe_s3pie.S (S3) and fe_p4pie.S (P4 vector unit), C models: fe.c.
 */

#ifndef ZDSP_FE_H_
#define ZDSP_FE_H_

#include <zdsp/zdsp.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The halfband decimator (kernel zdsp_fe_hb, used by lora_phy.c): 23 taps h[0..22], the nonzero ones at the
 * even indices (tab[0..11] = h[0], h[2] .. h[22]) and the centre h[11] (tab[12]). The input samples
 * (complex, I and Q interleaved) of even and of odd index are kept apart: E[p] = x[2 p], O[p] = x[2 p + 1].
 * Output m is the filter over x[2 m - 22 .. 2 m]: tab[k] E[m - 11 + k] (k < 12) and tab[12] O[m - 6]. In
 * the scratch arrays the first new even sample is at index ZDSP_FE_HB_HE and the first new odd one at
 * ZDSP_FE_HB_HO, so with e and o at the scratch index of output j: tab[k] e[j + 1 + k], tab[12] o[j + 2].
 * Each part is the sum floored, shifted by 15 and saturated (no rounding: the DC remover that follows
 * takes the half LSB out). The sum must be exact in 32 bits: the sum of the absolute values of the 13 taps
 * must be at most 65535 (times 32768 is below 2^31; the model adds in int32, the kernels in 40 bits). The
 * halfband's is 51.9 k.
 */
#define ZDSP_FE_HB_TAPS 23U
#define ZDSP_FE_HB_HE   12U
#define ZDSP_FE_HB_HO   8U
static ALWAYS_INLINE void zdsp_fe_hb_one(const int16_t *even, const int16_t *odd, const int16_t *tab, int16_t *out)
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

/* zdsp_fe_run's job. */
struct zdsp_fe_job {
	const int16_t *iq;
	uint32_t blocks;
	int16_t *hbi, *hbq;
	uint32_t flags; /* bit 0: invert Q, bit 1: rotate */
	uint32_t ph, ph_step; /* the first block's phase, the step of a block (8 samples) */
	const int16_t *cos_tab;
	const int16_t *consts; /* XLP, XLN, KI, KQ, G, C8, S8: 8 int16 each, 16 byte aligned; XLN <= XLP (the kernels clamp to the
			* minimum XLP first, then to the maximum XLN, the model alike) */
	uint32_t mirror; /* every block is stored a second time this many samples further (0: in place);
			   0 or a multiple of 8, so the second store stays 16 byte aligned */
};
void zdsp_fe_run(const struct zdsp_fe_job *job);
/*
 * zdsp_fe_hb's job, two steps in one call. 1: nb blocks of 8 input samples (x: interleaved I, Q, any 4
 * byte alignment, reads up to 32 bytes past the last block) are split into the 4 even and the 4 odd
 * samples of the block: the evens to e, the odds to o (16 byte aligned, 16 bytes a block). 2: ng groups
 * of 4 outputs from the scratch arrays ein and oin (16 byte aligned, the window of output 0, see
 * zdsp_fe_hb_one): out (16 byte aligned) gets 4 samples, I and Q interleaved, a group. taps: zdsp_fe_hb_one's
 * table, 16 byte aligned.
 */
struct zdsp_fe_hb_job {
	const int16_t *x;
	uint32_t nb;
	int16_t *e, *o;
	uint32_t ng;
	const int16_t *ein, *oin;
	int16_t *out;
	const int16_t *taps;
};
void zdsp_fe_hb(const struct zdsp_fe_hb_job *job);

/* The C models, bit for bit the kernels (and the public names when the build has no kernel). */
void zdsp_fe_run_c(const struct zdsp_fe_job *job);
void zdsp_fe_hb_c(const struct zdsp_fe_hb_job *job);

#ifdef __cplusplus
}
#endif

#endif /* ZDSP_FE_H_ */
