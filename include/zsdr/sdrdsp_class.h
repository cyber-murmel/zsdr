/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Span classifier (lib/sdrdsp/sdrdsp_class.c) and the servo that steers the gate's open
 * threshold from its outcome (lib/sdrdsp/sdrdsp_servo.c). The classifier works on the
 * measurements of a closed span (struct sdrdsp_span of sdrdsp_gate.h), not on samples, so that
 * other receivers can reuse it: a span whose length is outside the time on air of the frames the
 * receiver is set for, or whose envelope varies like noise or OFDM instead of a constant
 * envelope FM burst, cannot be a frame. No Zephyr dependency.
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

/** Samples @p bits take at @p rate_hz seen at @p fs_hz, rounded up (the lead-in a span needs). */
uint32_t sdrdsp_class_lead_samples(uint32_t fs_hz, uint32_t rate_hz, uint32_t bits);

/** var(p) / mean(p)^2 over the span's envelope samples, Q8 (0 when there are none). */
uint32_t sdrdsp_span_env_q8(const struct sdrdsp_span *span);

/** The verdict on @p span; @p env_q8 (may be NULL) gets the envelope metric. */
enum sdrdsp_class_verdict sdrdsp_class_judge(const struct sdrdsp_class_cfg *cfg,
					     const struct sdrdsp_span *span, uint32_t *env_q8);

/* ------------------------------------------------------------------ servo */

struct sdrdsp_servo_cfg {
	/** Rejected spans a second the threshold settles at. */
	uint32_t target_per_s;
	/** Limits of the open threshold over the floor, thousandths of a dB. */
	uint32_t min_mdb, max_mdb;
	/** Open minus close level, thousandths of a dB (the hysteresis stays this wide). */
	uint32_t offset_mdb;
	/** Step up a window that is over the target, and the slow step down a second. */
	uint32_t up_mdb, down_mdb_per_s;
	/** Length of a window, milliseconds. */
	uint32_t window_ms;
};

struct sdrdsp_servo {
	struct sdrdsp_servo_cfg cfg;
	uint32_t open_mdb;
	uint32_t window_start_ms;
	uint32_t window_counts[SDRDSP_CLASS_N];
	uint32_t window_overruns;
	uint32_t down_credit; /* mdb times 1000 a second, carried between windows */
	uint32_t last_rate_x10; /* rejects a second of the last window, times 10 */
	uint32_t counts[SDRDSP_CLASS_N];
	uint32_t overruns;
};

void sdrdsp_servo_cfg_default(struct sdrdsp_servo_cfg *cfg);

/** The threshold starts at the minimum. */
void sdrdsp_servo_init(struct sdrdsp_servo *servo, const struct sdrdsp_servo_cfg *cfg,
		       uint32_t now_ms);

/** Count a span's verdict. */
void sdrdsp_servo_note(struct sdrdsp_servo *servo, enum sdrdsp_class_verdict verdict);

/** Count a span lost to a full FIFO (the decoder is behind: raises like a reject). */
void sdrdsp_servo_note_overrun(struct sdrdsp_servo *servo);

/** Close the window when it is over; @return true when the threshold changed. */
bool sdrdsp_servo_tick(struct sdrdsp_servo *servo, uint32_t now_ms);

/** The open and close levels the servo asks for, Q8. */
uint32_t sdrdsp_servo_open_q8(const struct sdrdsp_servo *servo);
uint32_t sdrdsp_servo_close_q8(const struct sdrdsp_servo *servo);

#ifdef __cplusplus
}
#endif

#endif /* ZSDR_SDRDSP_CLASS_H_ */
