/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Span classifier, see include/zsdr/sdrdsp_class.h.
 */

#include <zsdr/sdrdsp_class.h>

#include <zephyr/sys/util.h>

/* Mean power below this: the shifted sums truncate to 0 and noise would look constant. */
#define ENV_MEAN_MIN    256U
#define ENV_UNKNOWN_Q8  0xFFFFFFU
#define ENV_SQ_SHIFT    16U /* sum_p2 holds p^2 / 2^16 (see struct sdrdsp_span) */

void sdrdsp_class_window(struct sdrdsp_class_cfg *cfg, uint32_t fs_hz, uint32_t rate_hz,
			 uint32_t bits_min, uint32_t bits_max, uint32_t tol_pct,
			 uint32_t tol_samples)
{
	const uint64_t toa_min = ((uint64_t)bits_min * fs_hz + rate_hz / 2U) / rate_hz;
	const uint64_t toa_max = ((uint64_t)bits_max * fs_hz + rate_hz / 2U) / rate_hz;
	const uint64_t low = toa_min * (100U - (tol_pct < 100U ? tol_pct : 100U)) / 100U;
	const uint64_t high = toa_max * (100U + tol_pct) / 100U + tol_samples;

	cfg->min_samples = low > tol_samples ? (uint32_t)(low - tol_samples) : 0U;
	cfg->max_samples = (uint32_t)high;
}

uint32_t sdrdsp_class_lead_samples(uint32_t fs_hz, uint32_t rate_hz, uint32_t bits)
{
	return (uint32_t)(((uint64_t)bits * fs_hz + rate_hz - 1U) / rate_hz);
}

/* Mean of the squares in the units of mean_sq: scaled before it is divided, so that a small
 * mean keeps its fraction. A sum too large to scale (a saturated one) is divided first. */
static uint64_t mean_of_squares_scaled(uint64_t sum_p2, uint32_t samples)
{
	if (sum_p2 > UINT64_MAX >> ENV_SQ_SHIFT) {
		return MIN(sum_p2 / samples, UINT64_MAX >> ENV_SQ_SHIFT) << ENV_SQ_SHIFT;
	}
	return (sum_p2 << ENV_SQ_SHIFT) / samples;
}

uint32_t sdrdsp_span_env_q8(const struct sdrdsp_span *span)
{
	uint64_t mean, mean_sq, ratio_q8;

	if (span->env_samples == 0U) {
		return 0;
	}
	mean = span->sum_p / span->env_samples;
	if (mean < ENV_MEAN_MIN) {
		return ENV_UNKNOWN_Q8;
	}
	mean_sq = (mean * mean) >> 8;
	ratio_q8 = mean_of_squares_scaled(span->sum_p2, span->env_samples) / mean_sq;
	if (ratio_q8 <= SDRDSP_RATIO_ONE) {
		return 0;
	}
	return ratio_q8 - SDRDSP_RATIO_ONE > ENV_UNKNOWN_Q8 ? ENV_UNKNOWN_Q8 :
							       (uint32_t)(ratio_q8 - SDRDSP_RATIO_ONE);
}

enum sdrdsp_class_verdict sdrdsp_class_judge(const struct sdrdsp_class_cfg *cfg,
					     const struct sdrdsp_span *span, uint32_t *env_q8)
{
	const uint32_t env = sdrdsp_span_env_q8(span);

	if (env_q8 != NULL) {
		*env_q8 = env;
	}
	if (span->overlong || span->burst_samples > cfg->max_samples) {
		return SDRDSP_CLASS_LONG;
	}
	if (span->burst_samples < cfg->min_samples) {
		return SDRDSP_CLASS_SHORT;
	}
	if (cfg->env_max_q8 != 0U && span->env_samples >= cfg->env_min_samples &&
	    env > cfg->env_max_q8) {
		return SDRDSP_CLASS_ENVELOPE;
	}
	return SDRDSP_CLASS_OK;
}
