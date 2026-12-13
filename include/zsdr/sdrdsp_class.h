/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Span classifier (lib/sdrdsp/sdrdsp_class.c). It works on the measurements of a closed span
 * (struct sdrdsp_span of sdrdsp_gate.h), not on samples, so that other receivers can reuse it:
 * a span whose length is outside the time on air of the frames the receiver is set for, or
 * whose envelope varies like noise or OFDM instead of a constant envelope FM burst, cannot be
 * a frame. No Zephyr dependency.
 */

#ifndef ZSDR_SDRDSP_CLASS_H_
#define ZSDR_SDRDSP_CLASS_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zsdr/sdrdsp_gate.h>

#ifdef __cplusplus
extern "C" {
#endif

enum sdrdsp_class_verdict {
	SDRDSP_CLASS_OK,
	SDRDSP_CLASS_SHORT,
	SDRDSP_CLASS_LONG,
	SDRDSP_CLASS_ENVELOPE,
	SDRDSP_CLASS_N,
};

struct sdrdsp_class_cfg {
	/** The span's burst_samples must lie in [min, max]. */
	uint32_t min_samples, max_samples;
	/** Largest var(p) / mean(p)^2, Q8 (256 is 1.0); 0 switches the check off. */
	uint32_t env_max_q8;
	/** Fewest envelope samples the check judges (fewer: it passes). */
	uint32_t env_min_samples;
};

/**
 * The length window of frames of @p bits_min to @p bits_max bits at @p rate_hz seen at
 * @p fs_hz: the time on air widened by @p tol_pct percent and @p tol_samples at both ends.
 */
void sdrdsp_class_window(struct sdrdsp_class_cfg *cfg, uint32_t fs_hz, uint32_t rate_hz,
			 uint32_t bits_min, uint32_t bits_max, uint32_t tol_pct,
			 uint32_t tol_samples);

/** var(p) / mean(p)^2 over the span's envelope samples, Q8 (0 when there are none). */
uint32_t sdrdsp_span_env_q8(const struct sdrdsp_span *span);

/** The verdict on @p span; @p env_q8 (may be NULL) gets the envelope metric. */
enum sdrdsp_class_verdict sdrdsp_class_judge(const struct sdrdsp_class_cfg *cfg,
					     const struct sdrdsp_span *span, uint32_t *env_q8);

#ifdef __cplusplus
}
#endif

#endif /* ZSDR_SDRDSP_CLASS_H_ */
