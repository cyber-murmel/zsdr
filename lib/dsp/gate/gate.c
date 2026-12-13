/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Burst gate with hysteresis, see include/zdsp/gate.h. Plain C: the power sum could use
 * the vector unit's kernel later, the block loop here is the model of it.
 */

#include <errno.h>
#include <string.h>

#include <zdsp/gate.h>

#define BLOCK_MAX      256U
#define WARM_DEFAULT   8U
#define FLOOR_SHIFT    4U
/* The envelope sums use p >> 4, so that the square and a block's sum fit 64 bit. */
#define ENV_Q_SHIFT    4U
#define ENV_BLOCK_SHIFT 8U /* a block's sum of squares is added to the span's shifted by this */
#define MDB_PER_DB     1000U
#define DB_TABLE_N     41U

/* 256 * 10^(dB / 10), dB 0 to 40. */
static const uint32_t ratio_q8_table[DB_TABLE_N] = {
	256, 322, 406, 511, 643, 810, 1019, 1283, 1615, 2033, 2560, 3223, 4057, 5108,
	6430, 8095, 10192, 12830, 16153, 20335, 25600, 32228, 40573, 51079, 64304,
	80954, 101915, 128304, 161525, 203348, 256000, 322285, 405733, 510787,
	643043, 809543, 1019154, 1283039, 1615251, 2033480, 2560000};

uint32_t zdsp_ratio_q8_from_mdb(uint32_t mdb)
{
	uint32_t whole_db = mdb / MDB_PER_DB;
	uint32_t frac = mdb % MDB_PER_DB;

	if (whole_db >= DB_TABLE_N - 1U) {
		return ratio_q8_table[DB_TABLE_N - 1U];
	}
	return ratio_q8_table[whole_db] + (uint32_t)(((uint64_t)(ratio_q8_table[whole_db + 1U] -
							      ratio_q8_table[whole_db]) * frac) /
					     MDB_PER_DB);
}

uint32_t zdsp_mdb_from_ratio_q8(uint32_t ratio_q8)
{
	for (uint32_t whole_db = 0; whole_db + 1U < DB_TABLE_N; whole_db++) {
		const uint32_t upper = ratio_q8_table[whole_db + 1U];

		if (ratio_q8 < upper) {
			const uint32_t lower = ratio_q8_table[whole_db];

			if (ratio_q8 <= lower) {
				return whole_db * MDB_PER_DB;
			}
			return whole_db * MDB_PER_DB +
			       (uint32_t)(((uint64_t)(ratio_q8 - lower) * MDB_PER_DB) / (upper - lower));
		}
	}
	return (DB_TABLE_N - 1U) * MDB_PER_DB;
}

void zdsp_gate_cfg_default(struct zdsp_gate_cfg *cfg, uint32_t fs_hz)
{
	*cfg = (struct zdsp_gate_cfg){
		.block_samples = 32,
		.open_q8 = ratio_q8_table[6],  /* about 6 dB: 4 */
		.close_q8 = ratio_q8_table[3], /* about 3 dB: 2 */
		.hang_samples = (uint32_t)(((uint64_t)fs_hz * 200U) / 1000000U),
		.floor_shift = FLOOR_SHIFT,
		.warm_blocks = WARM_DEFAULT,
	};
}

int zdsp_gate_init(struct zdsp_gate *gate, const struct zdsp_gate_cfg *cfg)
{
	if (cfg->block_samples == 0U || cfg->block_samples > BLOCK_MAX ||
	    cfg->close_q8 > cfg->open_q8 || cfg->hang_samples == 0U) {
		return -EINVAL;
	}
	memset(gate, 0, sizeof(*gate));
	gate->cfg = *cfg;
	return 0;
}

void zdsp_gate_reset(struct zdsp_gate *gate)
{
	const struct zdsp_gate_cfg cfg = gate->cfg;
	const struct zdsp_gate_stats stats = gate->stats;

	memset(gate, 0, sizeof(*gate));
	gate->cfg = cfg;
	gate->stats = stats;
}

bool zdsp_gate_resync(struct zdsp_gate *gate)
{
	const struct zdsp_gate_cfg cfg = gate->cfg;
	const struct zdsp_gate_stats stats = gate->stats;
	const uint64_t floor_q8 = gate->floor_q8;
	const uint32_t blocks_seen = gate->blocks_seen;
	const bool was_open = gate->open;

	memset(gate, 0, sizeof(*gate));
	gate->cfg = cfg;
	gate->stats = stats;
	gate->floor_q8 = floor_q8;
	gate->blocks_seen = blocks_seen;
	return was_open;
}

void zdsp_gate_set_levels(struct zdsp_gate *gate, uint32_t open_q8, uint32_t close_q8)
{
	gate->cfg.open_q8 = open_q8;
	gate->cfg.close_q8 = close_q8 < open_q8 ? close_q8 : open_q8;
}

/* Block power of the floor (at least one a sample, so that silence does not open the gate). */
static uint64_t floor_block_power(const struct zdsp_gate *gate)
{
	const uint64_t floor_blk = gate->floor_q8 >> 8;

	return floor_blk > gate->cfg.block_samples ? floor_blk : gate->cfg.block_samples;
}

uint32_t zdsp_gate_floor(const struct zdsp_gate *gate)
{
	/* A gate that start_path has not configured yet has no block size. */
	if (gate->cfg.block_samples == 0U) {
		return 0;
	}
	return (uint32_t)(floor_block_power(gate) / gate->cfg.block_samples);
}

/* True when the block's power is at least @p ratio_q8 times the floor's. */
static bool block_reaches(const struct zdsp_gate *gate, uint64_t power, uint32_t ratio_q8)
{
	return power * ZDSP_RATIO_ONE >= floor_block_power(gate) * ratio_q8;
}

static void floor_update(struct zdsp_gate *gate, uint64_t power)
{
	const int64_t diff = (int64_t)(power << 8) - (int64_t)gate->floor_q8;
	const uint32_t full = 1U << gate->cfg.floor_shift;

	if (gate->blocks_seen == 0U) {
		gate->floor_q8 = power << 8;
	} else if (gate->blocks_seen < full) {
		gate->floor_q8 = (uint64_t)((int64_t)gate->floor_q8 +
					     diff / (int64_t)(gate->blocks_seen + 1U));
	} else {
		gate->floor_q8 = (uint64_t)((int64_t)gate->floor_q8 +
					     diff / (int64_t)full);
	}
	if (gate->blocks_seen < UINT32_MAX) {
		gate->blocks_seen++;
	}
}

static void emit(const struct zdsp_gate *gate, enum zdsp_gate_event_kind kind, uint64_t pos,
		 zdsp_gate_cb_t callback, void *ctx)
{
	const struct zdsp_gate_event event = {.kind = kind, .pos = pos, .span = gate->span};

	callback(ctx, &event);
}

static void open_span(struct zdsp_gate *gate, uint64_t blk_start, uint64_t blk_end,
		      zdsp_gate_cb_t callback, void *ctx)
{
	const uint64_t preroll = gate->cfg.preroll_samples;

	gate->open = true;
	gate->long_sent = false;
	gate->window_p = 0;
	gate->window_blocks = 0;
	gate->next_rebase = blk_start + gate->cfg.rebaseline_samples;
	gate->quiet_samples = 0;
	gate->burst_start = blk_start;
	gate->active_end = blk_end;
	gate->span = (struct zdsp_span){.start = blk_start >= preroll ? blk_start - preroll : 0};
	gate->stats.opens++;
	emit(gate, ZDSP_GATE_OPEN, blk_end, callback, ctx);
}

static void close_span(struct zdsp_gate *gate, uint64_t blk_end, zdsp_gate_cb_t callback, void *ctx)
{
	gate->open = false;
	gate->span.end = blk_end;
	gate->span.burst_samples = (uint32_t)(gate->active_end - gate->burst_start);
	gate->stats.open_samples += gate->span.end - gate->span.start;
	emit(gate, ZDSP_GATE_CLOSE, blk_end, callback, ctx);
}

/* Saturating add: a long full-scale span must not wrap the envelope sum. */
static uint64_t add_saturated(uint64_t sum, uint64_t term)
{
	return term > UINT64_MAX - sum ? UINT64_MAX : sum + term;
}

/*
 * Every rebaseline_samples of an open span the floor becomes the mean power of those samples, so
 * that a carrier, or a loud signal that fluctuates, cannot hold the gate open for good: the
 * blocks are then measured against their own mean and fall below the close level.
 */
static void rebaseline_block(struct zdsp_gate *gate, uint64_t blk_end)
{
	const struct zdsp_gate_cfg *cfg = &gate->cfg;

	gate->window_p += gate->block_p;
	gate->window_blocks++;
	if (cfg->rebaseline_samples == 0U || blk_end < gate->next_rebase) {
		return;
	}
	gate->floor_q8 = (gate->window_p << 8) / gate->window_blocks;
	gate->window_p = 0;
	gate->window_blocks = 0;
	gate->next_rebase = blk_end + cfg->rebaseline_samples;
	gate->stats.rebaselines++;
}

/* A block of an open span: the envelope sums, the hang, the length limits. */
static void open_block(struct zdsp_gate *gate, uint64_t blk_end, zdsp_gate_cb_t callback, void *ctx)
{
	const struct zdsp_gate_cfg *cfg = &gate->cfg;
	const bool above = block_reaches(gate, gate->block_p, cfg->close_q8);

	if (above) {
		gate->quiet_samples = 0;
		gate->active_end = blk_end;
		gate->span.env_samples += cfg->block_samples;
		gate->span.sum_p += gate->block_p;
		gate->span.sum_p2 = add_saturated(gate->span.sum_p2,
						  gate->block_p2 >> ENV_BLOCK_SHIFT);
	} else {
		gate->quiet_samples += cfg->block_samples;
	}
	if (cfg->max_burst_samples != 0U && !gate->long_sent &&
	    gate->active_end - gate->burst_start > cfg->max_burst_samples) {
		gate->long_sent = true;
		gate->span.overlong = true;
		emit(gate, ZDSP_GATE_OVERLONG, blk_end, callback, ctx);
	}
	if (gate->quiet_samples >= cfg->hang_samples) {
		close_span(gate, blk_end, callback, ctx);
		return;
	}
	rebaseline_block(gate, blk_end);
}

static void block_done(struct zdsp_gate *gate, zdsp_gate_cb_t callback, void *ctx)
{
	const uint64_t blk_end = gate->pos;
	const uint64_t blk_start = blk_end - gate->cfg.block_samples;

	if (gate->open) {
		open_block(gate, blk_end, callback, ctx);
	} else if (gate->blocks_seen >= gate->cfg.warm_blocks &&
		   block_reaches(gate, gate->block_p, gate->cfg.open_q8)) {
		open_span(gate, blk_start, blk_end, callback, ctx);
	} else {
		floor_update(gate, gate->block_p);
	}
	gate->block_p = 0;
	gate->block_p2 = 0;
	gate->fill = 0;
}

/* The power sum of @p count samples; the envelope sums too while a span is open. */
static void accumulate(struct zdsp_gate *gate, const int16_t *samples_iq, uint32_t count)
{
	uint64_t sum_p = 0, sum_p2 = 0;

	if (!gate->open) {
		for (uint32_t k = 0; k < count; k++) {
			const int32_t i_val = samples_iq[2U * k], q_val = samples_iq[2U * k + 1U];

			sum_p += (uint32_t)(i_val * i_val) + (uint32_t)(q_val * q_val);
		}
	} else {
		for (uint32_t k = 0; k < count; k++) {
			const int32_t i_val = samples_iq[2U * k], q_val = samples_iq[2U * k + 1U];
			const uint32_t power = (uint32_t)(i_val * i_val) + (uint32_t)(q_val * q_val);
			const uint64_t power_q = power >> ENV_Q_SHIFT;

			sum_p += power;
			sum_p2 += power_q * power_q;
		}
	}
	gate->block_p += sum_p;
	gate->block_p2 += sum_p2;
}

void zdsp_gate_feed(struct zdsp_gate *gate, const int16_t *samples_iq, uint32_t count,
		      zdsp_gate_cb_t callback, void *ctx)
{
	while (count != 0U) {
		const uint32_t room = gate->cfg.block_samples - gate->fill;
		const uint32_t take = count < room ? count : room;

		accumulate(gate, samples_iq, take);
		gate->fill += take;
		gate->pos += take;
		samples_iq += 2U * take;
		count -= take;
		if (gate->fill == gate->cfg.block_samples) {
			block_done(gate, callback, ctx);
		}
	}
}
