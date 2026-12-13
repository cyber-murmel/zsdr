/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of the burst gate, the span classifier and the gate servo (lib/sdrdsp): open and
 * close thresholds, hysteresis, hang, pre-roll at the start of the stream, a floor that freezes
 * while a span is open, the same events whatever the size of the feeds, the length window, the
 * envelope metric of FM, noise and multi tone bursts, overlong spans with the floor re-baselined,
 * and the servo on counts and on a synthetic stream.
 */

#include <math.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/ztest.h>

#include <test_rng.h>

#include <zsdr/sdrdsp_class.h>
#include <zsdr/sdrdsp_gate.h>

#define FS_HZ     2000000U
#define BLOCK     32U
#define SIGMA     100.0 /* per component of the noise */
#define NOISE_P   (2.0 * SIGMA * SIGMA)
#define HANG      400U
#define PREROLL   128U
#define MAX_N     300000U
#define MAX_EVENTS 64U

enum shape {
	SHAPE_FM,        /* constant envelope, phase steps */
	SHAPE_NOISE,     /* Gaussian */
	SHAPE_MULTITONE, /* eight tones of random phase: high peak to average power */
	SHAPE_CARRIER,   /* one tone */
};

static int16_t samples[2U * MAX_N];

struct event_log {
	struct sdrdsp_gate_event event[MAX_EVENTS];
	size_t count;
};

static int16_t clip16(double value)
{
	return (int16_t)(value > 32767.0 ? 32767.0 : (value < -32768.0 ? -32768.0 : value));
}

static void fill_noise(size_t first, size_t count)
{
	for (size_t k = first; k < first + count; k++) {
		samples[2U * k] = clip16(SIGMA * test_rng_gauss());
		samples[2U * k + 1U] = clip16(SIGMA * test_rng_gauss());
	}
}

/* Adds a burst of @p power_ratio times the noise power on the noise already there. */
static void add_burst(size_t first, size_t count, double power_ratio, enum shape shape)
{
	const double amp = sqrt(power_ratio * NOISE_P);
	double phase = 0.0, tone_phase[8], tone_freq[8];

	for (unsigned int t = 0; t < 8U; t++) {
		tone_phase[t] = ZSDR_TAU * test_rng_uniform();
		tone_freq[t] = 0.013 * (t + 1U) + 0.0071;
	}
	for (size_t k = 0; k < count; k++) {
		double re, im;

		switch (shape) {
		case SHAPE_FM:
			phase += ZSDR_TAU * (((k / 16U) & 1U) != 0U ? 0.1 : -0.1);
			re = amp * cos(phase);
			im = amp * sin(phase);
			break;
		case SHAPE_NOISE:
			re = sqrt(power_ratio) * SIGMA * test_rng_gauss();
			im = sqrt(power_ratio) * SIGMA * test_rng_gauss();
			break;
		case SHAPE_MULTITONE:
			re = im = 0.0;
			for (unsigned int t = 0; t < 8U; t++) {
				re += amp / sqrt(8.0) * cos(tone_phase[t] + ZSDR_TAU * tone_freq[t] * k);
				im += amp / sqrt(8.0) * sin(tone_phase[t] + ZSDR_TAU * tone_freq[t] * k);
			}
			break;
		default:
			re = amp * cos(ZSDR_TAU * 0.05 * k);
			im = amp * sin(ZSDR_TAU * 0.05 * k);
			break;
		}
		samples[2U * (first + k)] = clip16(samples[2U * (first + k)] + re);
		samples[2U * (first + k) + 1U] = clip16(samples[2U * (first + k) + 1U] + im);
	}
}

static void on_event(void *ctx, const struct sdrdsp_gate_event *event)
{
	struct event_log *log = ctx;

	zassert_true(log->count < MAX_EVENTS, "too many events");
	log->event[log->count++] = *event;
}

static void gate_setup(struct sdrdsp_gate *gate, uint32_t max_burst, uint32_t rebaseline)
{
	struct sdrdsp_gate_cfg cfg;

	sdrdsp_gate_cfg_default(&cfg, FS_HZ);
	cfg.preroll_samples = PREROLL;
	cfg.max_burst_samples = max_burst;
	cfg.rebaseline_samples = rebaseline;
	zassert_equal(sdrdsp_gate_init(gate, &cfg), 0);
	zassert_equal(cfg.hang_samples, HANG);
}

static void run_gate(struct sdrdsp_gate *gate, struct event_log *log, size_t count, size_t chunk)
{
	for (size_t off = 0; off < count; off += chunk) {
		const size_t take = MIN(chunk, count - off);

		sdrdsp_gate_feed(gate, &samples[2U * off], (uint32_t)take, on_event, log);
	}
}

static const struct sdrdsp_gate_event *nth(const struct event_log *log,
					   enum sdrdsp_gate_event_kind kind, size_t which)
{
	for (size_t k = 0; k < log->count; k++) {
		if (log->event[k].kind == kind && which-- == 0U) {
			return &log->event[k];
		}
	}
	return NULL;
}

static size_t count_kind(const struct event_log *log, enum sdrdsp_gate_event_kind kind)
{
	size_t found = 0;

	while (nth(log, kind, found) != NULL) {
		found++;
	}
	return found;
}

static void before_each(void *fixture)
{
	ARG_UNUSED(fixture);
	test_rng_seed(0x1234abcdULL);
	memset(samples, 0, sizeof(samples));
}

ZTEST_SUITE(flrc_gate, NULL, NULL, before_each, NULL, NULL);

ZTEST(flrc_gate, test_open_and_close_thresholds)
{
	struct sdrdsp_gate gate;
	struct event_log log = {0};
	const struct sdrdsp_gate_event *open, *close;

	gate_setup(&gate, 0, 0);
	fill_noise(0, 16000);
	add_burst(4000, 3000, 2.0, SHAPE_FM);  /* 3 times the floor: between close and open */
	add_burst(11000, 3000, 7.0, SHAPE_FM); /* 8 times: above open */
	run_gate(&gate, &log, 16000, 4096);

	zassert_equal(count_kind(&log, SDRDSP_GATE_OPEN), 1U, "opens");
	zassert_equal(count_kind(&log, SDRDSP_GATE_CLOSE), 1U, "closes");
	open = nth(&log, SDRDSP_GATE_OPEN, 0);
	close = nth(&log, SDRDSP_GATE_CLOSE, 0);
	zassert_true(open->pos >= 11000U && open->pos <= 11000U + 2U * BLOCK, "open at %llu",
		     (unsigned long long)open->pos);
	zassert_true(close->span.end >= 14000U + HANG - 2U * BLOCK &&
			     close->span.end <= 14000U + HANG + 3U * BLOCK,
		     "close at %llu", (unsigned long long)close->span.end);
	zassert_true(close->span.burst_samples >= 3000U - BLOCK &&
			     close->span.burst_samples <= 3000U + 2U * BLOCK,
		     "burst %u", close->span.burst_samples);
	zassert_equal(gate.stats.opens, 1U);
}

ZTEST(flrc_gate, test_hysteresis_keeps_the_span_between_the_levels)
{
	struct sdrdsp_gate gate;
	struct event_log log = {0};

	gate_setup(&gate, 0, 0);
	fill_noise(0, 16000);
	add_burst(4000, 1000, 19.0, SHAPE_FM);
	add_burst(5000, 2000, 2.0, SHAPE_FM); /* between the levels for 5 hangs */
	add_burst(7000, 1000, 19.0, SHAPE_FM);
	run_gate(&gate, &log, 16000, 4096);

	zassert_equal(count_kind(&log, SDRDSP_GATE_OPEN), 1U, "chatter: opens");
	zassert_equal(count_kind(&log, SDRDSP_GATE_CLOSE), 1U, "chatter: closes");
}

ZTEST(flrc_gate, test_hang_bridges_short_gaps_only)
{
	struct sdrdsp_gate gate;
	struct event_log log = {0};

	gate_setup(&gate, 0, 0);
	fill_noise(0, 20000);
	add_burst(4000, 1000, 19.0, SHAPE_FM);
	add_burst(5000 + HANG / 2U, 1000, 19.0, SHAPE_FM);  /* gap of half a hang: one span */
	add_burst(8000 + HANG * 2U, 1000, 19.0, SHAPE_FM);  /* gap of two hangs: a second */
	run_gate(&gate, &log, 20000, 4096);

	zassert_equal(count_kind(&log, SDRDSP_GATE_CLOSE), 2U, "spans");
	zassert_true(nth(&log, SDRDSP_GATE_CLOSE, 0)->span.end > 6000U + HANG / 2U);
}

ZTEST(flrc_gate, test_preroll_before_the_opening_block)
{
	struct sdrdsp_gate gate;
	struct event_log log = {0};
	const struct sdrdsp_span *span;

	gate_setup(&gate, 0, 0);
	fill_noise(0, 20000);
	add_burst(6000, 1000, 19.0, SHAPE_FM);
	run_gate(&gate, &log, 20000, 1000);
	span = &nth(&log, SDRDSP_GATE_OPEN, 0)->span;
	zassert_true(span->start + PREROLL + BLOCK >= 6000U &&
			     span->start + PREROLL <= 6000U + 2U * BLOCK,
		     "start %llu", (unsigned long long)span->start);
}

ZTEST(flrc_gate, test_preroll_clamped_at_the_stream_start)
{
	struct sdrdsp_gate gate;
	struct event_log log = {0};
	struct sdrdsp_gate_cfg cfg;

	sdrdsp_gate_cfg_default(&cfg, FS_HZ);
	cfg.preroll_samples = 1000;
	cfg.warm_blocks = 2;
	zassert_equal(sdrdsp_gate_init(&gate, &cfg), 0);
	fill_noise(0, 8000);
	add_burst(320, 1000, 19.0, SHAPE_FM); /* after two noise blocks, before the pre-roll's length */
	run_gate(&gate, &log, 8000, 500);
	zassert_equal(count_kind(&log, SDRDSP_GATE_OPEN), 1U);
	zassert_equal(nth(&log, SDRDSP_GATE_OPEN, 0)->span.start, 0U, "clamped at the stream start");
}

ZTEST(flrc_gate, test_floor_freezes_while_open)
{
	struct sdrdsp_gate gate;
	struct event_log log = {0};
	uint64_t floor_before;

	gate_setup(&gate, 0, 0);
	fill_noise(0, 12000);
	add_burst(4000, 6000, 19.0, SHAPE_FM);
	run_gate(&gate, &log, 4000, 4000);
	floor_before = gate.floor_q8;
	zassert_true(floor_before != 0U);
	zassert_equal(count_kind(&log, SDRDSP_GATE_OPEN), 0U);
	sdrdsp_gate_feed(&gate, &samples[2U * 4000U], 5000, on_event, &log);
	zassert_true(gate.open, "span open in the middle of the burst");
	zassert_equal(gate.floor_q8, floor_before, "floor moved while open");
}

static bool same_span(const struct sdrdsp_span *left, const struct sdrdsp_span *right)
{
	return left->start == right->start && left->end == right->end &&
	       left->burst_samples == right->burst_samples &&
	       left->env_samples == right->env_samples && left->sum_p == right->sum_p &&
	       left->sum_p2 == right->sum_p2 && left->overlong == right->overlong;
}

ZTEST(flrc_gate, test_events_do_not_depend_on_the_feed_size)
{
	static const size_t chunks[] = {1, 7, 31, 32, 33, 100, 4096, 40000};
	static struct event_log logs[ARRAY_SIZE(chunks)];

	fill_noise(0, 40000);
	add_burst(3000, 2500, 12.0, SHAPE_FM);
	add_burst(9000, 800, 30.0, SHAPE_NOISE);
	add_burst(12000, 3000, 20.0, SHAPE_MULTITONE);
	add_burst(20000, 9000, 50.0, SHAPE_CARRIER);
	for (size_t c = 0; c < ARRAY_SIZE(chunks); c++) {
		struct sdrdsp_gate gate;

		gate_setup(&gate, 3000, 5000);
		run_gate(&gate, &logs[c], 40000, chunks[c]);
		zassert_true(logs[c].count >= 6U, "events %zu", logs[c].count);
		zassert_equal(logs[c].count, logs[0].count, "event count at chunk %zu", chunks[c]);
		for (size_t k = 0; k < logs[c].count; k++) {
			zassert_equal(logs[c].event[k].kind, logs[0].event[k].kind);
			zassert_equal(logs[c].event[k].pos, logs[0].event[k].pos);
			zassert_true(same_span(&logs[c].event[k].span, &logs[0].event[k].span),
				     "span %zu at chunk %zu", k, chunks[c]);
		}
	}
}

static const struct sdrdsp_span *burst_span(struct event_log *log, double ratio, enum shape shape)
{
	struct sdrdsp_gate gate;

	gate_setup(&gate, 0, 0);
	memset(log, 0, sizeof(*log));
	fill_noise(0, 8000);
	add_burst(2000, 4000, ratio, shape);
	run_gate(&gate, log, 8000, 4096);
	zassert_equal(count_kind(log, SDRDSP_GATE_CLOSE), 1U);
	return &nth(log, SDRDSP_GATE_CLOSE, 0)->span;
}

static enum sdrdsp_class_verdict judge_burst(double ratio, enum shape shape, uint32_t *env_q8)
{
	static struct event_log log;
	const struct sdrdsp_class_cfg cfg = {
		.min_samples = 0, .max_samples = 100000, .env_max_q8 = 154, .env_min_samples = 64};

	return sdrdsp_class_judge(&cfg, burst_span(&log, ratio, shape), env_q8);
}

ZTEST(flrc_gate, test_envelope_of_fm_noise_and_multitone)
{
	uint32_t env_fm = 0, env_noise = 0, env_tones = 0;

	zassert_equal(judge_burst(99.0, SHAPE_FM, &env_fm), SDRDSP_CLASS_OK, "FM env %u", env_fm);
	zassert_true(env_fm < 40U, "FM at 20 dB: %u / 256", env_fm);
	zassert_equal(judge_burst(9.0, SHAPE_NOISE, &env_noise), SDRDSP_CLASS_ENVELOPE);
	zassert_true(env_noise > 205U && env_noise < 330U, "noise: %u / 256", env_noise);
	zassert_equal(judge_burst(99.0, SHAPE_MULTITONE, &env_tones), SDRDSP_CLASS_ENVELOPE);
	zassert_true(env_tones > 128U, "multi tone: %u / 256", env_tones);
}

ZTEST(flrc_gate, test_length_window_edges)
{
	struct sdrdsp_class_cfg cfg;
	struct sdrdsp_span span = {.env_samples = 0};

	/* 200 to 1000 bits at 500 kb/s and 2 MS/s: 800 to 4000 samples, 10 percent and 64 */
	sdrdsp_class_window(&cfg, FS_HZ, 500000, 200, 1000, 10, 64);
	zassert_equal(cfg.min_samples, 800U * 90U / 100U - 64U);
	zassert_equal(cfg.max_samples, 4000U * 110U / 100U + 64U);
	cfg.env_max_q8 = 0;
	span.burst_samples = cfg.min_samples - 1U;
	zassert_equal(sdrdsp_class_judge(&cfg, &span, NULL), SDRDSP_CLASS_SHORT);
	span.burst_samples = cfg.min_samples;
	zassert_equal(sdrdsp_class_judge(&cfg, &span, NULL), SDRDSP_CLASS_OK);
	span.burst_samples = 2000;
	zassert_equal(sdrdsp_class_judge(&cfg, &span, NULL), SDRDSP_CLASS_OK);
	span.burst_samples = cfg.max_samples;
	zassert_equal(sdrdsp_class_judge(&cfg, &span, NULL), SDRDSP_CLASS_OK);
	span.burst_samples = cfg.max_samples + 1U;
	zassert_equal(sdrdsp_class_judge(&cfg, &span, NULL), SDRDSP_CLASS_LONG);
	span.burst_samples = 2000;
	span.overlong = true;
	zassert_equal(sdrdsp_class_judge(&cfg, &span, NULL), SDRDSP_CLASS_LONG);
}

ZTEST(flrc_gate, test_overlong_span_is_reported_once_and_the_floor_rebaselined)
{
	struct sdrdsp_gate gate;
	struct event_log log = {0};
	const struct sdrdsp_gate_event *over;

	gate_setup(&gate, 2000, 20000);
	fill_noise(0, 120000);
	add_burst(4000, 116000, 50.0, SHAPE_CARRIER); /* a carrier that never ends */
	run_gate(&gate, &log, 120000, 4096);

	over = nth(&log, SDRDSP_GATE_OVERLONG, 0);
	zassert_not_null(over);
	zassert_equal(count_kind(&log, SDRDSP_GATE_OVERLONG), 1U);
	zassert_true(over->pos >= 4000U + 2000U && over->pos <= 4000U + 2000U + 3U * BLOCK,
		     "overlong at %llu", (unsigned long long)over->pos);
	zassert_equal(gate.stats.rebaselines, 1U);
	zassert_equal(count_kind(&log, SDRDSP_GATE_CLOSE), 1U, "the rebaseline closes the span");
	zassert_true(nth(&log, SDRDSP_GATE_CLOSE, 0)->span.overlong);
	zassert_true(nth(&log, SDRDSP_GATE_CLOSE, 0)->span.end <= 4000U + 20000U + HANG + 4U * BLOCK);
	zassert_equal(count_kind(&log, SDRDSP_GATE_OPEN), 1U, "the carrier does not reopen it");
}

static void fill_noise_sigma(size_t first, size_t count, double sigma)
{
	for (size_t k = first; k < first + count; k++) {
		samples[2U * k] = clip16(sigma * test_rng_gauss());
		samples[2U * k + 1U] = clip16(sigma * test_rng_gauss());
	}
}

ZTEST(flrc_gate, test_rebaseline_closes_a_fluctuating_loud_signal)
{
	const size_t burst_start = 4000, burst_len = 100000, segment = 64;
	struct sdrdsp_gate gate;
	struct event_log log = {0};
	const struct sdrdsp_gate_event *close;

	gate_setup(&gate, 0, 10000);
	fill_noise(0, 120000);
	for (size_t off = 0; off < burst_len; off += segment) {
		add_burst(burst_start + off, segment, test_rng_uniform() < 0.5 ? 30.0 : 120.0,
			  SHAPE_CARRIER);
	}
	run_gate(&gate, &log, 120000, 4096);

	close = nth(&log, SDRDSP_GATE_CLOSE, 0);
	zassert_not_null(close, "the fluctuating signal held the gate open");
	zassert_true(close->span.end <= burst_start + 10000U + 2U * HANG + 4U * BLOCK,
		     "closed at %llu", (unsigned long long)close->span.end);
	zassert_true(gate.stats.rebaselines >= 1U);
}

ZTEST(flrc_gate, test_full_scale_power_and_a_saturating_envelope_sum)
{
	const size_t burst_start = 1024, burst_len = 270016; /* whole blocks */
	struct sdrdsp_gate gate;
	struct event_log log = {0};
	const struct sdrdsp_gate_event *close;

	gate_setup(&gate, 0, 0);
	fill_noise(0, burst_start + burst_len + 3000U);
	for (size_t k = burst_start; k < burst_start + burst_len; k++) {
		samples[2U * k] = INT16_MIN;
		samples[2U * k + 1U] = INT16_MIN;
	}
	run_gate(&gate, &log, burst_start + burst_len + 3000U, 4096);

	close = nth(&log, SDRDSP_GATE_CLOSE, 0);
	zassert_not_null(close);
	zassert_equal(close->span.sum_p, (uint64_t)close->span.env_samples << 31,
		      "power sum %llu", (unsigned long long)close->span.sum_p);
	zassert_equal(close->span.sum_p2, UINT64_MAX, "the envelope sum wrapped");
}

ZTEST(flrc_gate, test_noise_at_a_low_level_does_not_look_constant)
{
	const double sigmas[] = {10.0, 12.0, 14.0, 20.0, 30.0};

	for (size_t idx = 0; idx < ARRAY_SIZE(sigmas); idx++) {
		struct sdrdsp_gate gate;
		struct event_log log = {0};
		const struct sdrdsp_gate_event *close;

		gate_setup(&gate, 0, 0);
		fill_noise_sigma(0, 20000, 1.0);
		fill_noise_sigma(4000, 8000, sigmas[idx]);
		run_gate(&gate, &log, 20000, 4096);

		close = nth(&log, SDRDSP_GATE_CLOSE, 0);
		zassert_not_null(close, "sigma %d: no span", (int)sigmas[idx]);
		zassert_true(sdrdsp_span_env_q8(&close->span) >= 230U, "sigma %d: metric %u",
			     (int)sigmas[idx], sdrdsp_span_env_q8(&close->span));
	}
}

ZTEST(flrc_gate, test_lead_in_and_window_follow_the_configured_preamble)
{
	struct sdrdsp_class_cfg short_pre = {0}, long_pre = {0};
	const uint32_t fixed_bits = 21U + 32U + 16U;

	/* 1 Mb/s at 2 MS/s: two samples a bit; the lead-in of 16 and of 32 preamble bits */
	zassert_equal(sdrdsp_class_lead_samples(FS_HZ, 1000000, fixed_bits + 16U), 2U * 85U);
	zassert_equal(sdrdsp_class_lead_samples(FS_HZ, 1000000, fixed_bits + 32U), 2U * 101U);
	zassert_equal(sdrdsp_class_lead_samples(FS_HZ, 300000, 1), 7U, "rounded up");
	/* the same payload behind a 32 bit preamble is 32 samples longer on air */
	sdrdsp_class_window(&short_pre, FS_HZ, 1000000, 400U + 16U, 400U + 16U, 0, 0);
	sdrdsp_class_window(&long_pre, FS_HZ, 1000000, 400U + 32U, 400U + 32U, 0, 0);
	zassert_equal(long_pre.max_samples - short_pre.max_samples, 32U);
	zassert_equal(long_pre.min_samples - short_pre.min_samples, 32U);
}

ZTEST(flrc_gate, test_resync_keeps_the_floor_and_drops_the_open_span)
{
	struct sdrdsp_gate gate;
	struct event_log log = {0};
	uint32_t floor_before;

	gate_setup(&gate, 0, 0);
	fill_noise(0, 8000);
	run_gate(&gate, &log, 4000, 4096);
	floor_before = sdrdsp_gate_floor(&gate);
	zassert_true(floor_before > 0U);
	zassert_false(sdrdsp_gate_resync(&gate), "no span was open");

	add_burst(0, 4000, 50.0, SHAPE_CARRIER);
	run_gate(&gate, &log, 2000, 4096);
	zassert_equal(count_kind(&log, SDRDSP_GATE_OPEN), 1U);
	zassert_true(sdrdsp_gate_resync(&gate), "the span was open");
	zassert_equal(sdrdsp_gate_pos(&gate), 0U);
	zassert_equal(sdrdsp_gate_floor(&gate), floor_before);
	zassert_equal(count_kind(&log, SDRDSP_GATE_CLOSE), 0U);
}

/*
 * The burst path's copy reader starts as a clone of a reader that trails the scan by
 * lag = pre-roll + 2 blocks, taken after the previous chunk: every span must start at or after
 * that position (so that the clone has not passed it), and a span that follows another closely
 * keeps its whole pre-roll even though it starts before the first span's end.
 */
ZTEST(flrc_gate, test_span_starts_stay_within_the_trailing_readers_lag)
{
	const size_t chunk = 1000, frame = 800, gap = HANG + 100U; /* gap: past the hang */
	const uint64_t lag = PREROLL + 2U * BLOCK;
	struct sdrdsp_gate gate;
	struct event_log log = {0};

	gate_setup(&gate, 0, 0);
	fill_noise(0, 20000);
	for (size_t first = 4000; first + frame < 16000; first += frame + gap) {
		add_burst(first, frame, 60.0, SHAPE_FM);
	}
	for (size_t off = 0; off < 20000; off += chunk) {
		const uint64_t before = sdrdsp_gate_pos(&gate);
		const size_t seen = log.count;

		sdrdsp_gate_feed(&gate, &samples[2U * off], (uint32_t)chunk, on_event, &log);
		for (size_t k = seen; k < log.count; k++) {
			if (log.event[k].kind != SDRDSP_GATE_OPEN) {
				continue;
			}
			zassert_true(log.event[k].span.start + lag >= before,
				     "span at %llu, trailing reader at %llu",
				     (unsigned long long)log.event[k].span.start,
				     (unsigned long long)(before - lag));
		}
	}
	zassert_true(count_kind(&log, SDRDSP_GATE_CLOSE) >= 3U);
	zassert_true(nth(&log, SDRDSP_GATE_OPEN, 1)->span.start <
		     nth(&log, SDRDSP_GATE_CLOSE, 0)->span.end, "the pre-roll was cut");
}

/* ------------------------------------------------------------------ servo */

static struct sdrdsp_servo_cfg servo_cfg(void)
{
	struct sdrdsp_servo_cfg cfg;

	sdrdsp_servo_cfg_default(&cfg);
	return cfg;
}

static void servo_second(struct sdrdsp_servo *servo, uint32_t *now_ms, uint32_t ok,
			 uint32_t shorts, uint32_t longs)
{
	for (uint32_t k = 0; k < ok; k++) {
		sdrdsp_servo_note(servo, SDRDSP_CLASS_OK);
	}
	for (uint32_t k = 0; k < shorts; k++) {
		sdrdsp_servo_note(servo, SDRDSP_CLASS_SHORT);
	}
	for (uint32_t k = 0; k < longs; k++) {
		sdrdsp_servo_note(servo, SDRDSP_CLASS_LONG);
	}
	*now_ms += 1000U;
	(void)sdrdsp_servo_tick(servo, *now_ms);
}

ZTEST(flrc_gate, test_servo_stays_at_the_floor_on_noise_and_sparse_frames)
{
	struct sdrdsp_servo servo;
	const struct sdrdsp_servo_cfg cfg = servo_cfg();
	uint32_t now = 0;

	sdrdsp_servo_init(&servo, &cfg, now);
	for (unsigned int s = 0; s < 60U; s++) {
		servo_second(&servo, &now, 0, 0, 0); /* pure noise: no spans */
	}
	zassert_equal(servo.open_mdb, cfg.min_mdb);
	for (unsigned int s = 0; s < 60U; s++) {
		servo_second(&servo, &now, 3, 0, 0); /* sparse good frames: ratio of rejects 0 */
	}
	zassert_equal(servo.open_mdb, cfg.min_mdb, "ratcheted to %u", servo.open_mdb);
	/* a lone reject now and then is under the target */
	for (unsigned int s = 0; s < 60U; s++) {
		servo_second(&servo, &now, 1, 5, 0);
	}
	zassert_equal(servo.open_mdb, cfg.min_mdb);
}

ZTEST(flrc_gate, test_servo_rises_clamps_and_recovers_slowly)
{
	struct sdrdsp_servo servo;
	const struct sdrdsp_servo_cfg cfg = servo_cfg();
	uint32_t now = 0, previous;

	sdrdsp_servo_init(&servo, &cfg, now);
	for (unsigned int s = 0; s < 4U; s++) {
		previous = servo.open_mdb;
		servo_second(&servo, &now, 0, 200, 0);
		zassert_equal(servo.open_mdb, previous + cfg.up_mdb, "up a window");
	}
	for (unsigned int s = 0; s < 20U; s++) {
		servo_second(&servo, &now, 0, 200, 0);
	}
	zassert_equal(servo.open_mdb, cfg.max_mdb, "clamped at the maximum");
	for (unsigned int s = 0; s < 4U; s++) {
		servo_second(&servo, &now, 0, 0, 0);
	}
	zassert_equal(servo.open_mdb, cfg.max_mdb - 4U * cfg.down_mdb_per_s, "slow fall");
	for (unsigned int s = 0; s < 60U; s++) {
		servo_second(&servo, &now, 0, 0, 0);
	}
	zassert_equal(servo.open_mdb, cfg.min_mdb, "recovered to the minimum");
	zassert_equal(sdrdsp_servo_close_q8(&servo) < sdrdsp_servo_open_q8(&servo), true);
}

ZTEST(flrc_gate, test_servo_raises_on_long_rejects_and_overruns_under_the_target)
{
	struct sdrdsp_servo servo;
	const struct sdrdsp_servo_cfg cfg = servo_cfg();
	uint32_t now = 0;

	sdrdsp_servo_init(&servo, &cfg, now);
	servo_second(&servo, &now, 4, 0, 6); /* 6 rejects a second, long ones dominate */
	zassert_equal(servo.open_mdb, cfg.min_mdb + cfg.up_mdb);
	servo_second(&servo, &now, 6, 0, 4); /* long ones a minority: falls */
	zassert_true(servo.open_mdb < cfg.min_mdb + cfg.up_mdb);
	sdrdsp_servo_note_overrun(&servo);
	now += 1000U;
	zassert_true(sdrdsp_servo_tick(&servo, now));
	zassert_true(servo.open_mdb > cfg.min_mdb + cfg.up_mdb - cfg.down_mdb_per_s);
}

static void synth_chunk(int16_t *out, uint64_t pos, uint32_t count, bool interference)
{
	const double amp = sqrt(7.0 * NOISE_P);

	for (uint32_t k = 0; k < count; k++) {
		const uint64_t at = pos + k;
		double re = SIGMA * test_rng_gauss(), im = SIGMA * test_rng_gauss();

		if (interference && at % 5000U < 200U) {
			re += amp * cos(ZSDR_TAU * 0.1 * (double)(at % 5000U));
			im += amp * sin(ZSDR_TAU * 0.1 * (double)(at % 5000U));
		}
		out[2U * k] = clip16(re);
		out[2U * k + 1U] = clip16(im);
	}
}

struct servo_run {
	struct sdrdsp_class_cfg class_cfg;
	struct sdrdsp_servo servo;
	uint32_t verdicts[SDRDSP_CLASS_N];
};

static void on_span(void *ctx, const struct sdrdsp_gate_event *event)
{
	struct servo_run *run = ctx;
	enum sdrdsp_class_verdict verdict;

	if (event->kind != SDRDSP_GATE_CLOSE) {
		return;
	}
	verdict = sdrdsp_class_judge(&run->class_cfg, &event->span, NULL);
	run->verdicts[verdict]++;
	sdrdsp_servo_note(&run->servo, verdict);
}

/* Runs @p seconds of the synthetic stream through gate, classifier and servo. */
static void run_stream(struct sdrdsp_gate *gate, struct servo_run *run, uint64_t *pos,
		       uint32_t seconds, bool interference)
{
	static int16_t chunk[2U * 4096U];
	const uint64_t end = *pos + (uint64_t)seconds * FS_HZ;

	while (*pos < end) {
		const uint32_t ms = (uint32_t)(*pos / (FS_HZ / 1000U));

		synth_chunk(chunk, *pos, 4096, interference);
		sdrdsp_gate_feed(gate, chunk, 4096, on_span, run);
		*pos += 4096U;
		if (sdrdsp_servo_tick(&run->servo, ms)) {
			sdrdsp_gate_set_levels(gate, sdrdsp_servo_open_q8(&run->servo),
					       sdrdsp_servo_close_q8(&run->servo));
		}
	}
}

ZTEST(flrc_gate, test_servo_on_a_stream_with_interference)
{
	struct sdrdsp_gate gate;
	struct servo_run run = {0};
	struct sdrdsp_servo_cfg cfg = servo_cfg();
	uint64_t pos = 0;
	uint32_t shorts_before;

	/* frames of 200 to 1000 bits at 500 kb/s: pulses of 200 samples are too short */
	sdrdsp_class_window(&run.class_cfg, FS_HZ, 500000, 200, 1000, 10, 2U * BLOCK);
	cfg.window_ms = 100;
	sdrdsp_servo_init(&run.servo, &cfg, 0);
	gate_setup(&gate, 0, 0);
	sdrdsp_gate_set_levels(&gate, sdrdsp_servo_open_q8(&run.servo),
			       sdrdsp_servo_close_q8(&run.servo));

	run_stream(&gate, &run, &pos, 1, false); /* noise alone: nothing opens */
	zassert_equal(run.verdicts[SDRDSP_CLASS_SHORT], 0U, "noise opened the gate");
	zassert_equal(run.servo.open_mdb, cfg.min_mdb);

	run_stream(&gate, &run, &pos, 1, true); /* 400 pulses a second at 9 dB */
	zassert_true(run.verdicts[SDRDSP_CLASS_SHORT] > 20U, "pulses were not rejected");
	zassert_true(run.servo.open_mdb > 9000U && run.servo.open_mdb <= cfg.max_mdb,
		     "threshold at %u mdB", run.servo.open_mdb);
	shorts_before = run.verdicts[SDRDSP_CLASS_SHORT];

	run_stream(&gate, &run, &pos, 1, true); /* settled: few get through */
	zassert_true(run.verdicts[SDRDSP_CLASS_SHORT] - shorts_before < 120U,
		     "still %u rejects", run.verdicts[SDRDSP_CLASS_SHORT] - shorts_before);
	zassert_true(run.servo.open_mdb <= cfg.max_mdb);
}

ZTEST(flrc_gate, test_floor_of_an_unconfigured_gate_is_zero)
{
	struct sdrdsp_gate gate;

	memset(&gate, 0, sizeof(gate));
	zassert_equal(sdrdsp_gate_floor(&gate), 0U);
}
