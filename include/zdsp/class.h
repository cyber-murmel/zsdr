/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Span classifier (lib/dsp/gate/class.c) and the servo that steers the gate's open
 * threshold from its outcome (lib/dsp/gate/servo.c). The classifier works on the
 * measurements of a closed span (struct zdsp_span of zdsp_gate.h), not on samples, so that
 * other receivers can reuse it: a span whose length is outside the time on air of the frames the
 * receiver is set for, or whose envelope varies like noise or OFDM instead of a constant
 * envelope FM burst, cannot be a frame. No Zephyr dependency.
 */

#ifndef ZDSP_CLASS_H_
#define ZDSP_CLASS_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zdsp/gate.h>

#ifdef __cplusplus
extern "C" {
#endif

enum zdsp_class_verdict {
	ZDSP_CLASS_OK,
	ZDSP_CLASS_SHORT,
	ZDSP_CLASS_LONG,
	ZDSP_CLASS_ENVELOPE,
	ZDSP_CLASS_N,
};

struct zdsp_class_cfg {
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
void zdsp_class_window(struct zdsp_class_cfg *cfg, uint32_t fs_hz, uint32_t rate_hz,
			 uint32_t bits_min, uint32_t bits_max, uint32_t tol_pct,
			 uint32_t tol_samples);

/** Samples @p bits take at @p rate_hz seen at @p fs_hz, rounded up (the lead-in a span needs). */
uint32_t zdsp_class_lead_samples(uint32_t fs_hz, uint32_t rate_hz, uint32_t bits);

/** var(p) / mean(p)^2 over the span's envelope samples, Q8 (0 when there are none). */
uint32_t zdsp_span_env_q8(const struct zdsp_span *span);

/** The verdict on @p span; @p env_q8 (may be NULL) gets the envelope metric. */
enum zdsp_class_verdict zdsp_class_judge(const struct zdsp_class_cfg *cfg,
					     const struct zdsp_span *span, uint32_t *env_q8);

/* ------------------------------------------------------------------ servo */

struct zdsp_servo_cfg {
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

struct zdsp_servo {
	struct zdsp_servo_cfg cfg;
	uint32_t open_mdb;
	uint32_t window_start_ms;
	uint32_t window_counts[ZDSP_CLASS_N];
	uint32_t window_overruns;
	uint32_t down_credit; /* mdb times 1000 a second, carried between windows */
	uint32_t last_rate_x10; /* rejects a second of the last window, times 10 */
	uint32_t counts[ZDSP_CLASS_N];
	uint32_t overruns;
};

void zdsp_servo_cfg_default(struct zdsp_servo_cfg *cfg);

/** The threshold starts at the minimum. */
void zdsp_servo_init(struct zdsp_servo *servo, const struct zdsp_servo_cfg *cfg,
		       uint32_t now_ms);

/** Count a span's verdict. */
void zdsp_servo_note(struct zdsp_servo *servo, enum zdsp_class_verdict verdict);

/** Count a span lost to a full FIFO (the decoder is behind: raises like a reject). */
void zdsp_servo_note_overrun(struct zdsp_servo *servo);

/** Close the window when it is over; @return true when the threshold changed. */
bool zdsp_servo_tick(struct zdsp_servo *servo, uint32_t now_ms);

/** The open and close levels the servo asks for, Q8. */
uint32_t zdsp_servo_open_q8(const struct zdsp_servo *servo);
uint32_t zdsp_servo_close_q8(const struct zdsp_servo *servo);

#ifdef __cplusplus
}
#endif

#endif /* ZDSP_CLASS_H_ */
