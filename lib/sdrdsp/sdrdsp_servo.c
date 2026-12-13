/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Servo of the gate's open threshold from the classifier's rejects, see
 * include/zsdr/sdrdsp_class.h. The control variable is the rate of rejected spans, not their share
 * of all spans: with no traffic the share is always 1 and would drive the threshold to its
 * maximum. The rate settles the threshold just above the noise, where a few false opens a
 * second get through and the classifier drops them without a decode. It rises fast and falls
 * slowly. Spans that the length window rejects as too long also raise it when they dominate
 * (a threshold too close to the noise stretches real frames through the hang), whatever the
 * rate.
 */

#include <string.h>

#include <zsdr/sdrdsp_class.h>

#define MS_PER_S 1000U
#define LONG_DOMINATES_MIN 2U /* long rejects a window that can dominate */

void sdrdsp_servo_cfg_default(struct sdrdsp_servo_cfg *cfg)
{
	*cfg = (struct sdrdsp_servo_cfg){
		.target_per_s = 20,
		.min_mdb = 6000,
		.max_mdb = 15000,
		.offset_mdb = 3000,
		.up_mdb = 1000,
		.down_mdb_per_s = 250,
		.window_ms = 1000,
	};
}

void sdrdsp_servo_init(struct sdrdsp_servo *servo, const struct sdrdsp_servo_cfg *cfg,
		       uint32_t now_ms)
{
	memset(servo, 0, sizeof(*servo));
	servo->cfg = *cfg;
	servo->open_mdb = cfg->min_mdb;
	servo->window_start_ms = now_ms;
}

void sdrdsp_servo_note(struct sdrdsp_servo *servo, enum sdrdsp_class_verdict verdict)
{
	if ((unsigned int)verdict < SDRDSP_CLASS_N) {
		servo->window_counts[verdict]++;
		servo->counts[verdict]++;
	}
}

void sdrdsp_servo_note_overrun(struct sdrdsp_servo *servo)
{
	servo->window_overruns++;
	servo->overruns++;
}

static uint32_t window_rejects(const struct sdrdsp_servo *servo)
{
	return servo->window_counts[SDRDSP_CLASS_SHORT] + servo->window_counts[SDRDSP_CLASS_LONG] +
	       servo->window_counts[SDRDSP_CLASS_ENVELOPE] + servo->window_overruns;
}

static bool window_long_dominates(const struct sdrdsp_servo *servo)
{
	uint32_t total = 0;
	const uint32_t longs = servo->window_counts[SDRDSP_CLASS_LONG];

	for (uint32_t k = 0; k < SDRDSP_CLASS_N; k++) {
		total += servo->window_counts[k];
	}
	return longs >= LONG_DOMINATES_MIN && longs * 2U > total;
}

bool sdrdsp_servo_tick(struct sdrdsp_servo *servo, uint32_t now_ms)
{
	const struct sdrdsp_servo_cfg *cfg = &servo->cfg;
	const uint32_t elapsed_ms = now_ms - servo->window_start_ms;
	const uint32_t before = servo->open_mdb;
	const uint32_t rejects = window_rejects(servo);
	uint32_t rate_x10;

	if (elapsed_ms < cfg->window_ms) {
		return false;
	}
	rate_x10 = (uint32_t)(((uint64_t)rejects * 10U * MS_PER_S) / elapsed_ms);
	servo->last_rate_x10 = rate_x10;
	if (rate_x10 > cfg->target_per_s * 10U || window_long_dominates(servo) ||
	    servo->window_overruns != 0U) {
		servo->open_mdb = servo->open_mdb + cfg->up_mdb > cfg->max_mdb ? cfg->max_mdb :
										servo->open_mdb + cfg->up_mdb;
		servo->down_credit = 0;
	} else {
		/* thousandths of an mdb: a window shorter than a second still moves it */
		servo->down_credit += cfg->down_mdb_per_s * elapsed_ms;
		const uint32_t step = servo->down_credit / MS_PER_S;

		servo->down_credit %= MS_PER_S;
		servo->open_mdb = servo->open_mdb < cfg->min_mdb + step ? cfg->min_mdb :
									  servo->open_mdb - step;
	}
	memset(servo->window_counts, 0, sizeof(servo->window_counts));
	servo->window_overruns = 0;
	servo->window_start_ms = now_ms;
	return servo->open_mdb != before;
}

uint32_t sdrdsp_servo_open_q8(const struct sdrdsp_servo *servo)
{
	return sdrdsp_ratio_q8_from_mdb(servo->open_mdb);
}

uint32_t sdrdsp_servo_close_q8(const struct sdrdsp_servo *servo)
{
	const uint32_t offset = servo->cfg.offset_mdb;

	return sdrdsp_ratio_q8_from_mdb(servo->open_mdb > offset ? servo->open_mdb - offset : 0U);
}
