/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The resampler's kernels of rs_s3pie.S in C, bit for bit: the same products, the same shifts, the same
 * saturation, in the same order. Always built: the public names alias these when the build has no
 * kernel, and tests/bench/zdsp_kern compares both on the board. Change a kernel and its model together.
 */

#include <zephyr/sys/__assert.h>
#include <zsdr/zsdr_place.h>
#include <zdsp/rs.h>

#include "../model.h"

ZSDR_CODE(PACED_SAMPLE, zdsp_rs_vec_c)
void zdsp_rs_vec_c(const int16_t *in_i, const int16_t *in_q, const int16_t *taps, uint32_t nvec,
		       int16_t *out_i, int16_t *out_q)
{
	int64_t acc_i = 0, acc_q = 0;

	__ASSERT(nvec <= ZDSP_RS_NVEC_MAX, "nvec %u: the 8 nvec products overflow the kernels' 40 bit accumulator", nvec);

	for (uint32_t tap_index = 0; tap_index < 8U * nvec; tap_index++) {
		acc_i += (int32_t)in_i[tap_index] * taps[tap_index];
		acc_q += (int32_t)in_q[tap_index] * taps[tap_index];
	}
	*out_i = (int16_t)s16(acc_i >> 15);
	*out_q = (int16_t)s16(acc_q >> 15);
}

ZSDR_CODE(PACED_SAMPLE, zdsp_rs_run_c)
void zdsp_rs_run_c(struct zdsp_rs_job *job)
{
	/* the kernel works on pos + 2^14: the tap phase (rounded to 1/128) is then bits 15 to 21 */
	uint32_t done_count = 0, pos = job->pos + 0x4000U;

	__ASSERT_NO_MSG(job->nvec <= ZDSP_RS_NVEC_MAX);

	while (done_count < job->nmax && (int32_t)(pos - job->pmax) <= 0) {
		const uint32_t phase_index = (pos >> 15) & 0x7FU; /* 0..127 */
		const uint32_t ring_index = (pos >> 22) & (ZDSP_RS_HBUF - 1U);

		zdsp_rs_vec_c(job->hbi + ring_index, job->hbq + ring_index, job->taps + (size_t)phase_index * 8U * job->nvec,
				  job->nvec, &job->oi[done_count], &job->oq[done_count]);
		pos += job->step;
		done_count++;
	}
	job->pos = pos - 0x4000U;
	job->n = done_count;
}

#if defined(ZDSP_RS_BACKEND_C)
void zdsp_rs_vec(const int16_t *xi, const int16_t *xq, const int16_t *h, uint32_t nvec, int16_t *oi,
		 int16_t *oq) ZDSP_ALIAS_OF(zdsp_rs_vec_c);
void zdsp_rs_run(struct zdsp_rs_job *job) ZDSP_ALIAS_OF(zdsp_rs_run_c);
#endif
