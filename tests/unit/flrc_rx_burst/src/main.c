/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of the live receiver's burst path (apps/flrc/src/rx_burst.c): a stage written by the
 * test's sink, the scan and the FIFO behind it, driven into every place where a reader loses its
 * samples. Each case asserts the counters and that the next burst is still caught whole.
 */

#include <math.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/ztest.h>

#include <test_rng.h>

#include <zsdr/flrc_phy.h>
#include <zsdr/zsdr_ring_stage.h>

#include "rx_burst.h"

#define FS_HZ    2000000U
#define RATE_HZ  1300000U
#define SIGMA    100.0
#define NOISE_P  (2.0 * SIGMA * SIGMA)
#define PUT_N    64U     /* samples a sink call writes (the stage takes 128 at most) */
#define SCAN_MAX 4096U
#define HANG     400U    /* the default hang, 200 us */
#define SLACK    256U    /* what a span may hold past burst, pre-roll and hang */
#define BURST    1500U
#define WARM     6000U
#define MAX_GAPS 16U

/* Stage words a reader may trail the sink by before it is lapped (the stage keeps PUT_MAX back). */
#define LAP_MARGIN 128U

unsigned char zsdr_stage_host_bank[65536] __attribute__((aligned(16)));

/* Stand-ins for what the shell and the transmit side of the app provide. */
long flrc_modecfg_milli(const char *text)
{
	ARG_UNUSED(text);
	return -1;
}

int flrc_phy_data_bits(const struct flrc_phy_cfg *cfg, const uint8_t *payload, size_t len,
		       uint8_t *bits, size_t cap)
{
	ARG_UNUSED(cfg);
	ARG_UNUSED(payload);
	ARG_UNUSED(bits);
	ARG_UNUSED(cap);
	return 100 + 8 * (int)len;
}

static struct flrc_phy_cfg phy_cfg = {
	.mode = FLRC_PHY_MODE_FLRC, .fs_hz = FS_HZ, .rate_hz = RATE_HZ, .header = true, .crc = 2,
};
static struct zsdr_stage_reader reader;
static uint64_t sink_index; /* the next sample's ring index */

struct gap_log {
	struct rx_burst_gap gap[MAX_GAPS];
	uint32_t count;
};
static struct gap_log gaps;

/* An injected overwrite: when set, the next advance finds the stage written a lap past it. */
static bool overwrite_next_advance;

static void sink_noise(uint32_t count);

bool test_stage_advance(struct zsdr_stage_reader *rdr, uint32_t count)
{
	if (overwrite_next_advance) {
		overwrite_next_advance = false;
		sink_noise(ZSDR_STAGE_WORDS);
	}
	return zsdr_stage_advance(rdr, count);
}

/* ------------------------------------------------------------------ the stream */

static int16_t clip16(double value)
{
	return (int16_t)(value > 32767.0 ? 32767.0 : (value < -32768.0 ? -32768.0 : value));
}

/* @p count samples into the stage: noise, plus a constant envelope tone of @p ratio times the noise power. */
static void sink_signal(uint32_t count, double ratio)
{
	const double amp = sqrt(ratio * NOISE_P);
	static double phase;

	for (uint32_t done = 0; done < count;) {
		const uint32_t chunk = MIN(count - done, PUT_N);
		int16_t re[PUT_N], im[PUT_N];

		for (uint32_t k = 0; k < chunk; k++) {
			re[k] = clip16(SIGMA * test_rng_gauss());
			im[k] = clip16(SIGMA * test_rng_gauss());
			if (ratio > 0.0) {
				phase += 0.4;
				re[k] = clip16(re[k] + amp * cos(phase));
				im[k] = clip16(im[k] + amp * sin(phase));
			}
		}
		zsdr_stage_sink(NULL, re, im, chunk, sink_index);
		sink_index += chunk;
		done += chunk;
	}
}

static void sink_noise(uint32_t count)
{
	sink_signal(count, 0.0);
}

/* The scan reads until it has caught up with the stage; the holes it meets are logged. */
static uint32_t scan_all(uint32_t max)
{
	uint32_t total = 0;

	for (;;) {
		struct rx_burst_gap gap;
		const uint32_t got = rx_burst_scan(max, &gap);

		if (gap.hit && gaps.count < MAX_GAPS) {
			gaps.gap[gaps.count++] = gap;
		}
		if (got == 0U && !gap.hit) {
			return total;
		}
		total += got;
	}
}

/* Noise in steps the scan keeps up with (no reader falls behind). */
static void run_noise(uint32_t count)
{
	for (uint32_t done = 0; done < count; done += SCAN_MAX) {
		sink_noise(MIN(count - done, SCAN_MAX));
		(void)scan_all(SCAN_MAX);
	}
}

static void run_burst(uint32_t count, double ratio)
{
	for (uint32_t done = 0; done < count; done += SCAN_MAX) {
		sink_signal(MIN(count - done, SCAN_MAX), ratio);
		(void)scan_all(SCAN_MAX);
	}
}

static struct rx_burst_stats stats(void)
{
	struct rx_burst_stats now;

	rx_burst_get_stats(&now);
	return now;
}

/* Takes the oldest span out of the FIFO. @return its words (0: none queued), @p last_ok that the pieces ended it. */
static uint32_t drain_span(bool *last_ok)
{
	struct rx_burst_view view;
	uint32_t total = 0;

	*last_ok = false;
	while (rx_burst_peek(&view, SCAN_MAX)) {
		total += view.count;
		rx_burst_consume(view.count);
		if (view.last) {
			*last_ok = true;
			break;
		}
	}
	return total;
}

/* A clean burst after the fault: the path takes it whole. */
static void expect_next_burst_caught(void)
{
	const uint32_t spans = stats().spans_taken;
	const uint32_t queued = stats().queued;
	bool ended;
	uint32_t words;

	run_noise(2000);
	run_burst(BURST, 100.0);
	run_noise(2000);
	zassert_equal(stats().spans_taken, spans + 1U, "the next burst is not caught");
	zassert_equal(stats().queued, queued + 1U);
	while (stats().queued > 1U) {
		(void)drain_span(&ended);
	}
	words = drain_span(&ended);
	zassert_true(ended, "the span does not end in a piece marked last");
	zassert_true(words >= BURST && words <= BURST + stats().lag_samples + HANG + SLACK,
		     "span of %u words", words);
	zassert_equal(stats().fifo_used, 0U);
}

/* ------------------------------------------------------------------ fixture */

static void before_each(void *fixture)
{
	ARG_UNUSED(fixture);
	test_rng_seed(7);
	zsdr_stage_init(false);
	zsdr_stage_run_start();
	zsdr_stage_reader_init(&reader);
	sink_index = 0;
	gaps.count = 0;
	overwrite_next_advance = false;
	rx_burst_attach(&phy_cfg, &reader);
	zassert_true(rx_burst_poll(reader.index), "the path does not restart");
	zassert_true(rx_burst_active());
	run_noise(WARM);
	zassert_equal(gaps.count, 0U);
}

ZTEST_SUITE(flrc_rx_burst, NULL, NULL, before_each, NULL, NULL);

/* ------------------------------------------------------------------ cases */

ZTEST(flrc_rx_burst, test_burst_is_queued_whole)
{
	bool ended;
	uint32_t words;

	run_burst(BURST, 100.0);
	run_noise(2000);
	zassert_equal(stats().spans_taken, 1U);
	zassert_equal(stats().hole_drops, 0U);
	zassert_equal(stats().overruns, 0U);
	zassert_equal(stats().trail_skips, 0U);
	words = drain_span(&ended);
	zassert_true(ended);
	zassert_true(words >= BURST && words <= BURST + stats().lag_samples + HANG + SLACK,
		     "span of %u words", words);
	zassert_equal(stats().queued, 0U);
}

/* The sink gets a whole lap ahead of the trailing reader (not of the scan): it skips on, counts it, no span is lost. */
ZTEST(flrc_rx_burst, test_trail_lapped)
{
	const uint32_t lag = stats().lag_samples;
	const uint32_t ahead = ZSDR_STAGE_WORDS - LAP_MARGIN - lag / 2U; /* scan: within a stage; trail: past it */

	zassert_true(lag > 0U && lag < ZSDR_STAGE_WORDS / 4U);
	sink_noise(ahead);
	(void)scan_all(SCAN_MAX);
	zassert_true(stats().trail_skips >= 1U, "the lapped trailing reader is not counted");
	zassert_equal(gaps.count, 0U, "the scan is not lapped: no hole");
	zassert_equal(stats().hole_drops, 0U);
	zassert_equal(stats().spans_taken, 0U);
	expect_next_burst_caught();
	zassert_equal(gaps.count, 0U);
}

/* A hole in the stream between two samples (lost input): the scan restarts, the open span is lost. */
ZTEST(flrc_rx_burst, test_hole_in_stream)
{
	const uint32_t lost = 777U;
	bool ended;

	run_burst(600, 100.0); /* a span is open, not closed */
	zassert_equal(stats().spans_taken, 0U);
	sink_index += lost;
	sink_noise(PUT_N);
	(void)scan_all(SCAN_MAX);
	zassert_equal(gaps.count, 1U);
	zassert_true(gaps.gap[0].hit);
	zassert_equal(gaps.gap[0].lost, lost);
	zassert_false(gaps.gap[0].lapped);
	zassert_equal(stats().hole_drops, 1U, "the span in progress is counted lost");
	zassert_equal(stats().spans_taken, 0U);
	zassert_equal(stats().fifo_used, 0U, "its words are rolled back");
	expect_next_burst_caught();
	zassert_equal(gaps.count, 1U);
	(void)ended;
}

/* A hole while no span is open costs nothing but the restart. */
ZTEST(flrc_rx_burst, test_hole_without_span)
{
	sink_index += 50U;
	run_noise(PUT_N);
	zassert_equal(gaps.count, 1U);
	zassert_equal(gaps.gap[0].lost, 50U);
	zassert_equal(stats().hole_drops, 0U);
	expect_next_burst_caught();
}

/* The sink overwrote the samples the scan was reading: the chunk is reported as lapped, the stream restarts. */
ZTEST(flrc_rx_burst, test_scan_chunk_overwritten)
{
	sink_noise(1000);
	overwrite_next_advance = true;
	(void)scan_all(SCAN_MAX);
	zassert_true(gaps.count >= 1U);
	zassert_true(gaps.gap[0].hit);
	zassert_true(gaps.gap[0].lapped);
	zassert_equal(gaps.gap[0].lost, 0U);
	zassert_equal(stats().spans_taken, 0U);
	(void)scan_all(SCAN_MAX); /* the lap's words are a hole to the next peek */
	expect_next_burst_caught();
}

/* The open span's copy reader is lapped before the span closes: the span is dropped, counted, the stream restarts. */
ZTEST(flrc_rx_burst, test_copy_reader_lapped)
{
	const uint32_t lag = stats().lag_samples;
	const uint32_t ahead = ZSDR_STAGE_WORDS - LAP_MARGIN - lag / 2U;
	const uint32_t quiet = 2000U;

	zassert_true(quiet + BURST + HANG < ahead);
	sink_noise(quiet);
	sink_signal(BURST, 100.0);
	sink_noise(ahead - quiet - BURST);
	(void)scan_all(ZSDR_STAGE_WORDS);
	zassert_equal(stats().spans_taken, 0U, "a span that lost its words is queued");
	zassert_true(stats().hole_drops >= 1U, "the lapped copy is not counted");
	zassert_equal(stats().fifo_used, 0U);
	zassert_true(gaps.count >= 1U && gaps.gap[0].lapped && gaps.gap[0].lost == 0U);
	expect_next_burst_caught();
}

/* A span larger than the FIFO's room: dropped and counted as an overrun, the FIFO untouched. */
ZTEST(flrc_rx_burst, test_fifo_full)
{
	const uint32_t fifo_words = CONFIG_APP_RX_BURST_KB * 256U;

	run_burst(fifo_words + 4096U, 100.0);
	run_noise(2000);
	zassert_equal(stats().overruns, 1U);
	zassert_equal(stats().spans_taken, 0U);
	zassert_equal(stats().fifo_used, 0U);
	zassert_true(stats().fill_max <= fifo_words);
	expect_next_burst_caught();
}

/* More spans waiting than the queue holds: the next one is dropped and counted, the queued ones read in order. */
ZTEST(flrc_rx_burst, test_span_queue_full)
{
	const uint32_t queue = 64U;
	bool ended;

	for (uint32_t k = 0; k < queue + 2U; k++) {
		run_noise(1500);
		run_burst(100, 100.0);
	}
	run_noise(1500);
	zassert_equal(stats().queued, queue);
	zassert_equal(stats().spans_taken, queue);
	zassert_equal(stats().overruns, 2U);
	for (uint32_t k = 0; k < queue; k++) {
		zassert_true(drain_span(&ended) > 0U);
		zassert_true(ended);
	}
	zassert_equal(stats().fifo_used, 0U);
	expect_next_burst_caught();
}

/* Stop: the queued spans and the one being copied are counted, nothing is left to the framer. */
ZTEST(flrc_rx_burst, test_stop_counts_dropped_spans)
{
	const uint32_t before = stats().stop_drops;

	run_burst(300, 100.0);
	run_noise(1500);
	run_burst(300, 100.0);
	run_noise(1500);
	run_burst(200, 100.0); /* open */
	zassert_equal(stats().queued, 2U);
	rx_burst_stop();
	zassert_equal(stats().stop_drops, before + 3U);
	zassert_equal(stats().queued, 0U);
	zassert_false(rx_burst_peek(&(struct rx_burst_view){0}, SCAN_MAX));
}
