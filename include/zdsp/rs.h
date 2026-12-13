/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Resampler (module rs): the input resampler's multiply-accumulate on planar I and Q, the tap table, and
 * the run of outputs from the mirrored history. Kernels: lib/dsp/rs/rs_s3pie.S (S3) and rs_p4pie.S (P4 vector unit), C model: rs.c.
 */

#ifndef ZDSP_RS_H_
#define ZDSP_RS_H_

#include <zdsp/design.h>
#include <zdsp/zdsp.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Tap table: (phases + 1) x nt Q15 taps of the Kaiser (beta 8) windowed sinc, cutoff fc BW
 * (0.5: BW / 2), half width hw chips, for the fractional positions f / phases of the output
 * instant. */
static inline void zdsp_rs_taps_init(int16_t *taps, double samples_per_chip, uint32_t tap_count, uint32_t stride_taps, uint32_t phases,
				  double half_width_chips, double cutoff, double off)
{
	const float beta = 8.0f;
	const double i0b = (double)zdsp_bessel_i0f(beta);

	for (uint32_t phase_index = 0; phase_index <= phases; phase_index++) {
		double fraction = off + (double)phase_index / phases;

		for (uint32_t tap_index = 0; tap_index < tap_count; tap_index++) {
			double tap_offset = (tap_index - fraction) / samples_per_chip;
			double kaiser_arg = 1.0 - (tap_offset / half_width_chips) * (tap_offset / half_width_chips);
			double window_value = 0.0, tap_value;
			long q;

			if (fabs(tap_offset) < half_width_chips) {
				window_value = (double)zdsp_bessel_i0f((float)((double)beta * sqrt(kaiser_arg < 0 ? 0 : kaiser_arg))) / i0b;
			}
			tap_value = 2.0 * cutoff * zdsp_sinc(2.0 * cutoff * tap_offset) * window_value / samples_per_chip;
			q = lrint(tap_value * 32768.0);
			taps[phase_index * stride_taps + tap_index] = (int16_t)(q > 32767 ? 32767 : (q < -32768 ? -32768 : q));
		}
		for (uint32_t tap_index = tap_count; tap_index < stride_taps; tap_index++) {
			taps[phase_index * stride_taps + tap_index] = 0;
		}
	}
}

/*
 * One output: oi, oq = the 8 nvec taps h on the planes xi, xq (the taps zero padded to a vector, h 16 byte
 * aligned). nvec 0 to ZDSP_RS_NVEC_MAX (0 gives 0): the kernels sum in a 40 bit accumulator (S3 ACCX, P4
 * XACC), which holds 8 nvec products of 2^30 up to nvec 63. This holds for zdsp_rs_run's nvec too.
 */
#define ZDSP_RS_NVEC_MAX 63U
void zdsp_rs_vec(const int16_t *xi, const int16_t *xq, const int16_t *h, uint32_t nvec, int16_t *oi,
		 int16_t *oq);
/* The input history's size in samples (the planes are mirrored: 2 ZDSP_RS_HBUF each; zdsp_rs_run
 * takes the index mod 512). */
#define ZDSP_RS_HBUF 512U
/*
 * zdsp_rs_run's job: resampler outputs from position pos in steps of step, until nmax of them
 * are done or pos is past pmax (signed difference, so the span stays below 512 samples). pos and
 * n are results too.
 */
struct zdsp_rs_job {
	uint32_t pos, step; /* index mod 1024 << 22 | 22 bit fraction; in and out (pos) */
	uint32_t pmax, nmax;
	const int16_t *hbi, *hbq, *taps;
	uint32_t nvec;
	int16_t *oi, *oq;
	uint32_t n;
};
void zdsp_rs_run(struct zdsp_rs_job *job);

/* The C models, bit for bit the kernels (and the public names when the build has no kernel). */
void zdsp_rs_vec_c(const int16_t *xi, const int16_t *xq, const int16_t *h, uint32_t nvec,
		       int16_t *oi, int16_t *oq);
void zdsp_rs_run_c(struct zdsp_rs_job *job);

#ifdef __cplusplus
}
#endif

#endif /* ZDSP_RS_H_ */
