/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Burst gate with hysteresis on int16 I, Q samples (lib/sdrdsp/sdrdsp_gate.c). The span
 * classifier behind it is sdrdsp_class.h.
 *
 * The gate cuts a stream into spans: a power estimate per block of samples (sum of I^2 + Q^2)
 * is compared with a noise floor that is tracked while the gate is closed. The gate opens when
 * a block is at least open_q8 / 256 times the floor and closes after hang_samples of blocks
 * below close_q8 / 256 times the floor (the hysteresis: power between the two levels keeps the
 * state). A span starts preroll_samples before the opening block (not before the stream's
 * start) and ends where the hang ends. While a span is open the gate adds up the power and its
 * square per block, from the block after the opening one, over the blocks at or above the close
 * level: the constant envelope metric of the classifier. The gate is reentrant: all state is in
 * struct sdrdsp_gate, and the events do not depend on how the samples are split into calls.
 * No Zephyr dependency.
 */

#ifndef ZSDR_SDRDSP_GATE_H_
#define ZSDR_SDRDSP_GATE_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Ratio of 1.0 in the gate's Q8 ratios. */
#define SDRDSP_RATIO_ONE 256U

/** Q8 power ratio of @p mdb thousandths of a dB (0 to 40000). Linear between whole dB. */
uint32_t sdrdsp_ratio_q8_from_mdb(uint32_t mdb);

/** Inverse of sdrdsp_ratio_q8_from_mdb(), thousandths of a dB (rounded to the table's step). */
uint32_t sdrdsp_mdb_from_ratio_q8(uint32_t ratio_q8);

struct sdrdsp_gate_cfg {
	/** Samples per power block (at most 256). */
	uint16_t block_samples;
	/** Open and close levels over the noise floor, Q8 ratios (open at least close). */
	uint32_t open_q8, close_q8;
	/** Time below the close level after which the gate closes, samples (rounded up to blocks). */
	uint32_t hang_samples;
	/** A span starts this many samples before the opening block. */
	uint32_t preroll_samples;
	/** The floor's time constant is 2^floor_shift blocks (the first blocks average). */
	uint8_t floor_shift;
	/** Blocks that only train the floor after init and reset, before the gate may open. */
	uint8_t warm_blocks;
	/** An open span longer than this (from the opening block to the last block at or above the
	 * close level) is reported once as overlong. 0: never. */
	uint32_t max_burst_samples;
	/** Every this many samples of an open span the floor is set to the span's mean power since
	 * the last time (or since the opening block), so that a carrier cannot hold the gate.
	 * 0: never. */
	uint32_t rebaseline_samples;
};

/** Measurements of a closed span. Positions count samples from the start of the stream. */
struct sdrdsp_span {
	/** First sample (the pre-roll included) and one past the last (the hang included). */
	uint64_t start, end;
	/** From the opening block's start to the end of the last block at or above the close level. */
	uint32_t burst_samples;
	/** Samples the envelope sums cover. */
	uint32_t env_samples;
	/** Sums over them of p and of (p >> 4)^2 >> 8, p = I^2 + Q^2. */
	uint64_t sum_p, sum_p2;
	/** The span ran past max_burst_samples. */
	bool overlong;
};

enum sdrdsp_gate_event_kind {
	SDRDSP_GATE_OPEN,     /**< pos: the end of the opening block; span.start is the span's start */
	SDRDSP_GATE_OVERLONG, /**< pos: the end of the block that passed max_burst_samples */
	SDRDSP_GATE_CLOSE,    /**< pos: the span's end; span has the measurements */
};

struct sdrdsp_gate_event {
	enum sdrdsp_gate_event_kind kind;
	uint64_t pos;
	struct sdrdsp_span span;
};

typedef void (*sdrdsp_gate_cb_t)(void *ctx, const struct sdrdsp_gate_event *event);

struct sdrdsp_gate_stats {
	uint32_t opens;
	uint64_t open_samples; /**< samples of the spans that closed, pre-roll and hang included */
	uint32_t rebaselines;
};

struct sdrdsp_gate {
	struct sdrdsp_gate_cfg cfg;
	struct sdrdsp_gate_stats stats;
	uint64_t pos; /* samples fed */
	uint64_t floor_q8; /* mean block power, Q8 */
	uint32_t blocks_seen;
	uint32_t fill; /* samples in the block under way */
	uint32_t quiet_samples; /* samples below the close level since the last block above it */
	uint64_t block_p, block_p2;
	bool open;
	bool long_sent;
	uint64_t window_p, next_rebase; /* power sum since the last re-baseline and its due time */
	uint32_t window_blocks;
	uint64_t burst_start, active_end;
	struct sdrdsp_span span;
};

/** Default for @p fs_hz: 32 sample blocks, open 6 dB, close 3 dB, hang 200 us, no pre-roll. */
void sdrdsp_gate_cfg_default(struct sdrdsp_gate_cfg *cfg, uint32_t fs_hz);

/** @return 0, or -EINVAL for a block of 0 or over 256 samples, close above open, hang 0. */
int sdrdsp_gate_init(struct sdrdsp_gate *gate, const struct sdrdsp_gate_cfg *cfg);

/** Start of a new stream (position 0, floor learned again, open span dropped); statistics stay. */
void sdrdsp_gate_reset(struct sdrdsp_gate *gate);

/**
 * Start over behind a hole in the stream: position 0, the open span (if any) dropped without an
 * event, but the learned floor kept (a hole is no reason to learn the noise again).
 * @return true when a span was open.
 */
bool sdrdsp_gate_resync(struct sdrdsp_gate *gate);

/** New levels, effective from the next block. */
void sdrdsp_gate_set_levels(struct sdrdsp_gate *gate, uint32_t open_q8, uint32_t close_q8);

/** Samples fed since init or reset: the position of the next sample. */
static inline uint64_t sdrdsp_gate_pos(const struct sdrdsp_gate *gate)
{
	return gate->pos;
}

/** Noise floor, mean power a sample. */
uint32_t sdrdsp_gate_floor(const struct sdrdsp_gate *gate);

/** Feed @p count interleaved I, Q samples; @p cb is called from inside, once per event. */
void sdrdsp_gate_feed(struct sdrdsp_gate *gate, const int16_t *iq, uint32_t count,
		      sdrdsp_gate_cb_t cb, void *ctx);

#ifdef __cplusplus
}
#endif

#endif /* ZSDR_SDRDSP_GATE_H_ */
