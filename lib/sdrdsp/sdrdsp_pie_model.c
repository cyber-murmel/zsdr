/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The vector kernels of sdrdsp_pie.S in C, bit for bit: the same products, the same shifts, the same
 * saturation, in the same order. The host build (SDRDSP_PIE_HOST) runs these in their place, so
 * that the unit tests exercise the arithmetic of the S3; `slora pietest` runs both on the board
 * and requires the same result. Change a kernel and its model together.
 */

#include <zsdr/sdrdsp.h>

#if defined(SDRDSP_PIE_KERN)

static inline int32_t s16(int64_t value)
{
	return value > 32767 ? 32767 : (value < -32768 ? -32768 : (int32_t)value);
}

/* ee.vmul.s16 with SAR = sh: the product shifted down (floor), kept in 16 bits. */
static inline int32_t vmul(int32_t lhs, int32_t rhs, unsigned sh)
{
	return (int16_t)((lhs * rhs) >> sh);
}

void sdr_pie_rs_model(const int16_t *in_i, const int16_t *in_q, const int16_t *taps, uint32_t nvec,
		       int16_t *out_i, int16_t *out_q)
{
	int64_t acc_i = 0, acc_q = 0;

	for (uint32_t tap_index = 0; tap_index < 8U * nvec; tap_index++) {
		acc_i += (int32_t)in_i[tap_index] * taps[tap_index];
		acc_q += (int32_t)in_q[tap_index] * taps[tap_index];
	}
	*out_i = (int16_t)s16(acc_i >> 15);
	*out_q = (int16_t)s16(acc_q >> 15);
}

void sdr_pie_rs_g_model(struct sdr_pie_rsg *job)
{
	/* the kernel works on pos + 2^14: the tap phase (rounded to 1/128) is then bits 15 to 21 */
	uint32_t done_count = 0, pos = job->pos + 0x4000U;

	while (done_count < job->nmax && (int32_t)(pos - job->pmax) <= 0) {
		const uint32_t phase_index = (pos >> 15) & 0x7FU; /* 0..127 */
		const uint32_t ring_index = (pos >> 22) & (SDR_HBUF - 1U);

		sdr_pie_rs_model(job->hbi + ring_index, job->hbq + ring_index, job->taps + (size_t)phase_index * 8U * job->nvec,
				  job->nvec, &job->oi[done_count], &job->oq[done_count]);
		pos += job->step;
		done_count++;
	}
	job->pos = pos - 0x4000U;
	job->n = done_count;
}

void sdr_pie_fe_model(const struct sdr_pie_fe_job *job)
{
	const int16_t *consts = job->consts;
	uint32_t phase = job->ph;

	for (uint32_t block = 0; block < job->blocks; block++) {
		int32_t cos_val = 0, sin_val = 0;

		if ((job->flags & 2U) != 0U) {
			const uint32_t i = ((phase + (1U << 21)) >> 22) & (SDR_COS_N - 1U);

			cos_val = job->cos_tab[i];
			sin_val = job->cos_tab[(i - 256U) & (SDR_COS_N - 1U)];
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

/* Step 1 splits the blocks (sdr_pie_hb's e and o may be the arrays ein and oin: all of it first), step 2 is
 * sdr_hb_one on each output. */
void sdr_pie_hb_model(const struct sdr_pie_hb_job *job)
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
		sdr_hb_one(job->ein + 2U * j, job->oin + 2U * j, job->taps, job->out + 2U * j);
	}
}

void sdr_pie_cp_model(const int16_t *src_i, const int16_t *src_q, int16_t *dst_i, int16_t *dst_q, uint32_t block_count)
{
	for (uint32_t k = 0; k < 8U * block_count; k++) {
		dst_i[k] = dst_i[k + SDR_HBUF] = src_i[k];
		dst_q[k] = dst_q[k + SDR_HBUF] = src_q[k];
	}
}

uint32_t sdr_pie_powsum_model(const int16_t *spectrum, uint32_t bin_count)
{
	uint64_t power_sum = 0;

	for (uint32_t k = 0; k < 2U * bin_count; k++) {
		power_sum += (uint64_t)((int32_t)spectrum[k] * spectrum[k]);
	}
	return power_sum > 0x7FFFFFFFULL ? 0x7FFFFFFFU : (uint32_t)power_sum;
}

#endif /* SDRDSP_PIE_KERN */
