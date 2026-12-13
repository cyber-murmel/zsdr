/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The front end's kernels of fe_s3pie.S in C, bit for bit (see rs.c).
 */

#include <zdsp/fe.h>
#include <zsdr/zsdr_place.h>

#include "../model.h"

ZSDR_CODE(PACED_SAMPLE, zdsp_fe_run_c)
void zdsp_fe_run_c(const struct zdsp_fe_job *job)
{
	const int16_t *consts = job->consts;
	uint32_t phase = job->ph;

	for (uint32_t block = 0; block < job->blocks; block++) {
		int32_t cos_val = 0, sin_val = 0;

		if ((job->flags & 2U) != 0U) {
			const uint32_t i = ((phase + (1U << 21)) >> 22) & (ZDSP_COS_N - 1U);

			cos_val = job->cos_tab[i];
			sin_val = job->cos_tab[(i - 256U) & (ZDSP_COS_N - 1U)];
		}
		for (uint32_t k = 0; k < 8U; k++) {
			int32_t i = job->iq[2U * (8U * block + k)], q = job->iq[2U * (8U * block + k) + 1U];

			i = s16(i - consts[16U + k]);
			q = s16(q - consts[24U + k]);
			i = i > consts[k] ? consts[k] : (i < consts[8U + k] ? consts[8U + k] : i);
			q = q > consts[k] ? consts[k] : (q < consts[8U + k] ? consts[8U + k] : q);
			i = s16(vmul(i, consts[32U + k], 8));
			q = s16(vmul(q, consts[32U + k], 8));
			if ((job->flags & 2U) != 0U) {
				const int32_t cos8 = consts[40U + k], sin8 = consts[48U + k];
				const int32_t rot_re = s16(vmul(i, cos8, 15) + vmul(q, sin8, 15));
				const int32_t rot_im = s16(vmul(q, cos8, 15) - vmul(i, sin8, 15));

				i = s16(vmul(rot_re, cos_val, 15) + vmul(rot_im, sin_val, 15));
				q = s16(vmul(rot_im, cos_val, 15) - vmul(rot_re, sin_val, 15));
			}
			if ((job->flags & 1U) != 0U) {
				q = s16(-q);
			}
			job->hbi[8U * block + k] = job->hbi[8U * block + k + job->mirror] = (int16_t)i;
			job->hbq[8U * block + k] = job->hbq[8U * block + k + job->mirror] = (int16_t)q;
		}
		if ((job->flags & 2U) != 0U) {
			phase += job->ph_step;
		}
	}
}

/* Step 1 splits the blocks (zdsp_fe_hb's e and o may be the arrays ein and oin: all of it first), step 2 is
 * zdsp_fe_hb_one on each output. */
ZSDR_CODE(PACED_SAMPLE, zdsp_fe_hb_c)
void zdsp_fe_hb_c(const struct zdsp_fe_hb_job *job)
{
	for (uint32_t block = 0; block < job->nb; block++) {
		for (uint32_t i = 0; i < 4U; i++) {
			job->e[8U * block + 2U * i] = job->x[16U * block + 4U * i];
			job->e[8U * block + 2U * i + 1U] = job->x[16U * block + 4U * i + 1U];
			job->o[8U * block + 2U * i] = job->x[16U * block + 4U * i + 2U];
			job->o[8U * block + 2U * i + 1U] = job->x[16U * block + 4U * i + 3U];
		}
	}
	for (uint32_t j = 0; j < 4U * job->ng; j++) {
		zdsp_fe_hb_one(job->ein + 2U * j, job->oin + 2U * j, job->taps, job->out + 2U * j);
	}
}

#if defined(ZDSP_FE_BACKEND_C)
void zdsp_fe_run(const struct zdsp_fe_job *job) ZDSP_ALIAS_OF(zdsp_fe_run_c);
void zdsp_fe_hb(const struct zdsp_fe_hb_job *job) ZDSP_ALIAS_OF(zdsp_fe_hb_c);
#endif
