/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The live receiver's burst path, see rx_burst.h.
 *
 * Two readers follow the stage. The scan reader runs ahead and feeds the gate. The copy reader
 * lags it by the pre-roll: when the gate opens a span the copy reader skips to the span's start
 * (the stage still holds those samples) and copies up to its end into the FIFO, a ring of words
 * in PSRAM. A span that the classifier rejects, or that does not fit, is taken back out again
 * (the write index rolls back). The framer reads the accepted spans through a queue of
 * descriptors; the stage position of each span's first sample is kept, so that a frame's
 * position in the stage time base is the span's base plus the frame's sample count after the
 * flush that ended the span before.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/spinlock.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#include <zsdr/sdrdsp_class.h>
#include <zsdr/sdrdsp_gate.h>
#include <zsdr/zsdr_place.h>
#include <zsdr/zsdr_ring_stage.h>
#include <zsdr/zsdr_xtensa.h>

#include "app_shell.h"
#include "modecfg.h"
#include "rx_burst.h"

#define U(x) ((unsigned int)(x))

#define FIFO_WORDS (CONFIG_APP_RX_BURST_KB * 256U)
#define SPAN_Q     64U
#define SPAN_LOG   8U
#define COPY_CHUNK 4096U
#define BITS_CAP   2560U
#define US_PER_S   1000000U
/* The pre-roll covers the configured AGC preamble, the FLRC preamble and sync word (21 + 32),
 * and the framer's warm-up (16 bits); the gate's own latency is at most two blocks. */
#define PREROLL_FIXED_BITS (21U + 32U + 16U)
#define AGC_BITS_DEFAULT   16U /* flrc_phy_cfg.pre_bits 0 */
#define PREROLL_BLOCKS 3U
#define MAX_LAG_SAMPLES (ZSDR_STAGE_WORDS / 4U) /* the trailing reader should not be lapped */
#define FLRC_PRE_BITS  21U
#define FLRC_SYNC_BITS 32U
#define CODE_TAIL_BITS 6U /* the convolutional code's termination, FLRC CR 3/4 and 1/2 */
#define MIN_PAYLOAD_FLRC 6U
#define MAX_PAYLOAD_FLRC 127U
#define MAX_PAYLOAD_GFSK 255U
#define WINDOW_TOL_PCT    10U
#define RAMP_US           60U
#define ENV_MAX_Q8        154U /* 0.6 */
#define ENV_MIN_SAMPLES   64U
#define REBASELINE_US     50000U

enum class_mode {
	CLASS_OFF,
	CLASS_ON,  /* spans the classifier rejects are dropped */
	CLASS_LOG, /* the verdict is recorded, every span is decoded */
};

struct user_cfg {
	bool on, servo;
	uint8_t class_mode;
	uint32_t open_mdb, close_mdb, hang_us, preroll_us;
};

/* A reader of the stage and the gate position it is at. */
struct follower {
	struct zsdr_stage_reader reader;
	uint64_t pos;
};

struct span_desc {
	uint64_t base;
	uint32_t words;
};

struct span_rec {
	uint32_t burst_samples, env_q8;
	uint8_t verdict;
};

ZSDR_BUF_DEFINE(BULK, uint32_t, fifo, [FIFO_WORDS], 4, NONE);
ZSDR_BUF_DEFINE(BULK, uint8_t, probe_bits, [BITS_CAP], 4, NONE);

static struct user_cfg user = {
	.on = true,
	.class_mode = CLASS_LOG,
	.open_mdb = 6000,
	.close_mdb = 3000,
	.hang_us = 200,
};
static struct k_spinlock user_lock; /* the shell writes user, the PHY thread snapshots it */
static atomic_t restart_req;

static struct user_cfg user_load(void)
{
	const k_spinlock_key_t key = k_spin_lock(&user_lock);
	const struct user_cfg copy = user;

	k_spin_unlock(&user_lock, key);
	return copy;
}

static void user_store(const struct user_cfg *next)
{
	const k_spinlock_key_t key = k_spin_lock(&user_lock);

	user = *next;
	k_spin_unlock(&user_lock, key);
}

/* Per sample or per chunk, so it stays in DRAM: the gate and the FIFO's indexes. */
static struct {
	const struct flrc_phy_cfg *phy_cfg;
	struct zsdr_stage_reader *reader;
	bool active;

	struct sdrdsp_gate gate;
	uint32_t lag_samples; /* the copy reader's distance behind the scan */
	bool servo_on;
	bool class_window;

	uint64_t origin; /* stage position of gate position 0 */
	uint64_t expect_index;
	bool expect_valid;

	struct follower trail; /* always the lag behind the scan: a span's copy starts as its clone */
	struct follower copy; /* the open span's copy reader */
	bool copying, span_bad, fault;
	int error; /* the last start_path result */
	uint64_t span_base; /* gate position of the span's first word */
	uint32_t span_words;

	uint32_t wr_idx, rd_idx, used;
} bs;

/* A span at a time: the descriptor queue, the classifier, the servo and the statistics. */
struct burst_cold {
	struct sdrdsp_class_cfg class_cfg;
	struct sdrdsp_servo servo;
	struct user_cfg live; /* the shell's settings as the path started with them */
	struct span_desc queue[SPAN_Q];
	uint32_t q_wr, q_rd, done_words;
	uint32_t fill_max, overruns, spans_taken, hole_drops, stop_drops, trail_skips;
	uint32_t verdicts[SDRDSP_CLASS_N];
	uint64_t scan_cyc, scan_samples;
	uint32_t log_n;
	struct span_rec log[SPAN_LOG];
	uint32_t env_max_q8;
};

ZSDR_BUF_DEFINE(BULK, struct burst_cold, cold_buf, [1], 8, NONE);
static struct burst_cold *const bx = &cold_buf[0];

static const uint8_t zero_payload[MAX_PAYLOAD_GFSK];

/* ------------------------------------------------------------------ configuration */

static uint32_t us_to_samples(uint32_t fs_hz, uint32_t micros)
{
	return (uint32_t)(((uint64_t)micros * fs_hz + US_PER_S - 1U) / US_PER_S);
}

static int count_air_bits(const struct flrc_phy_cfg *cfg, uint8_t pre_bits, uint8_t len)
{
	struct flrc_phy_cfg probe = *cfg;

	probe.pre_bits = pre_bits;
	return flrc_phy_data_bits(&probe, zero_payload, len, probe_bits, BITS_CAP);
}

/* Bits on air of a frame: the uncoded start (AGC preamble, FLRC preamble, sync word) plus the
 * rest and the code's tail at the coding rate (FLRC CR 3/4 sends 4 bits for 3, CR 1/2 two for
 * one, rounded up). */
static int count_air_bits_coded(const struct flrc_phy_cfg *cfg, uint8_t pre_bits, uint8_t len)
{
	const int data_bits = count_air_bits(cfg, pre_bits, len);
	const uint32_t start_bits = pre_bits + FLRC_PRE_BITS +
				    (cfg->sync[0].len == 4U ? FLRC_SYNC_BITS : 0U);
	uint32_t coded;

	if (data_bits <= 0 || cfg->mode != FLRC_PHY_MODE_FLRC || cfg->cr == FLRC_PHY_CR_1) {
		return data_bits;
	}
	coded = (uint32_t)data_bits - start_bits + CODE_TAIL_BITS;
	coded = cfg->cr == FLRC_PHY_CR_3_4 ? (coded * 4U + 2U) / 3U : coded * 2U;
	return (int)(start_bits + coded);
}

/* The AGC preamble the receiver is set for. */
static uint8_t agc_bits(const struct flrc_phy_cfg *cfg)
{
	return cfg->pre_bits != 0U ? cfg->pre_bits : AGC_BITS_DEFAULT;
}

/* The window of the time on air: shortest frame (shortest payload) to longest (longest payload),
 * both with the configured preamble. */
static void derive_window(struct sdrdsp_class_cfg *cls, const struct flrc_phy_cfg *cfg,
			  uint32_t block_samples)
{
	const bool flrc = cfg->mode == FLRC_PHY_MODE_FLRC;
	const uint8_t len_min = cfg->header ? (flrc ? MIN_PAYLOAD_FLRC : 1U) : cfg->length;
	const uint8_t len_max = cfg->header ? (flrc ? MAX_PAYLOAD_FLRC : MAX_PAYLOAD_GFSK) :
					      cfg->length;
	const int bits_min = count_air_bits_coded(cfg, agc_bits(cfg), len_min);
	const int bits_max = count_air_bits_coded(cfg, agc_bits(cfg), len_max);

	bs.class_window = bits_min > 0 && bits_max > 0;
	cls->min_samples = 0;
	cls->max_samples = UINT32_MAX;
	if (bs.class_window) {
		sdrdsp_class_window(cls, cfg->fs_hz, cfg->rate_hz, (uint32_t)bits_min,
				    (uint32_t)bits_max, WINDOW_TOL_PCT,
				    2U * block_samples + us_to_samples(cfg->fs_hz, RAMP_US));
	}
	cls->env_max_q8 = ENV_MAX_Q8;
	cls->env_min_samples = ENV_MIN_SAMPLES;
}

/* The pre-roll in samples: the user's, or the auto value. */
static uint32_t derive_preroll(const struct flrc_phy_cfg *cfg, uint32_t block_samples)
{
	if (bx->live.preroll_us != 0U) {
		return us_to_samples(cfg->fs_hz, bx->live.preroll_us);
	}
	return sdrdsp_class_lead_samples(cfg->fs_hz, cfg->rate_hz,
					 PREROLL_FIXED_BITS + agc_bits(cfg)) +
	       PREROLL_BLOCKS * block_samples;
}

/* The trailing reader's lag stays within a quarter of the stage. */
static bool lag_fits(uint32_t preroll_samples, uint32_t block_samples)
{
	return preroll_samples <= MAX_LAG_SAMPLES - 2U * block_samples;
}

static int derive_gate(struct sdrdsp_gate_cfg *gcfg, const struct flrc_phy_cfg *cfg)
{
	sdrdsp_gate_cfg_default(gcfg, cfg->fs_hz);
	gcfg->open_q8 = sdrdsp_ratio_q8_from_mdb(bx->live.open_mdb);
	gcfg->close_q8 = sdrdsp_ratio_q8_from_mdb(bx->live.close_mdb);
	gcfg->hang_samples = us_to_samples(cfg->fs_hz, bx->live.hang_us);
	gcfg->preroll_samples = derive_preroll(cfg, gcfg->block_samples);
	if (!lag_fits(gcfg->preroll_samples, gcfg->block_samples)) {
		return -EINVAL;
	}
	gcfg->rebaseline_samples = us_to_samples(cfg->fs_hz, REBASELINE_US);
	/* a span the classifier would reject as too long stops being copied at once */
	gcfg->max_burst_samples =
		bx->live.class_mode == CLASS_ON && bs.class_window ? bx->class_cfg.max_samples : 0U;
	return 0;
}

static void reset_follower(struct follower *flw)
{
	flw->reader = *bs.reader;
	flw->pos = 0;
}

/* Starts the stream over at stage position @p origin. After a hole @p keep_floor keeps what the
 * gate learned of the noise; the span it had open is lost. */
static void reset_stream(uint64_t origin, bool keep_floor)
{
	bs.origin = origin;
	bs.expect_valid = false;
	reset_follower(&bs.trail);
	reset_follower(&bs.copy);
	bs.copying = false;
	bs.span_bad = false;
	bs.fault = false;
	bs.span_words = 0;
	if (keep_floor) {
		(void)sdrdsp_gate_resync(&bs.gate);
	} else {
		sdrdsp_gate_reset(&bs.gate);
	}
}

static void reset_fifo(void)
{
	bs.wr_idx = bs.rd_idx = bs.used = 0;
	bx->q_wr = bx->q_rd = bx->done_words = 0;
}

static void apply_servo_levels(void)
{
	sdrdsp_gate_set_levels(&bs.gate, sdrdsp_servo_open_q8(&bx->servo),
			       sdrdsp_servo_close_q8(&bx->servo));
}

static int start_path(uint64_t origin)
{
	struct sdrdsp_gate_cfg gcfg;
	struct sdrdsp_servo_cfg scfg;
	int ret;

	sdrdsp_gate_cfg_default(&gcfg, bs.phy_cfg->fs_hz);
	derive_window(&bx->class_cfg, bs.phy_cfg, gcfg.block_samples);
	ret = derive_gate(&gcfg, bs.phy_cfg);
	if (ret == 0) {
		ret = sdrdsp_gate_init(&bs.gate, &gcfg);
	}
	if (ret != 0) {
		return ret;
	}
	bs.lag_samples = gcfg.preroll_samples + 2U * gcfg.block_samples;
	bs.servo_on = bx->live.servo;
	if (bs.servo_on) {
		sdrdsp_servo_cfg_default(&scfg);
		sdrdsp_servo_init(&bx->servo, &scfg, k_uptime_get_32());
		apply_servo_levels();
	}
	reset_fifo();
	reset_stream(origin, false);
	return 0;
}

void rx_burst_attach(const struct flrc_phy_cfg *cfg, struct zsdr_stage_reader *reader)
{
	const uint32_t stop_drops = bx->stop_drops; /* counted at stop, kept over the next start */

	bs.phy_cfg = cfg;
	bs.reader = reader;
	bs.active = false;
	memset(bx, 0, sizeof(*bx));
	bx->stop_drops = stop_drops;
	atomic_set(&restart_req, 1);
}

bool rx_burst_active(void)
{
	return bs.active;
}

uint64_t rx_burst_stage_pos(void)
{
	return bs.origin + sdrdsp_gate_pos(&bs.gate);
}

bool rx_burst_poll(uint64_t stage_pos)
{
	if (!atomic_cas(&restart_req, 1, 0)) {
		return false;
	}
	bx->live = user_load();
	bs.error = bx->live.on ? start_path(stage_pos) : 0;
	bs.active = bx->live.on && bs.error == 0;
	return true;
}

void rx_burst_stop(void)
{
	/* the spans still queued, and the one being copied, are discarded: count them */
	bx->stop_drops += (bx->q_wr - bx->q_rd) + (bs.copying ? 1U : 0U);
	bx->q_rd = bx->q_wr;
	bs.copying = false;
}

/* ------------------------------------------------------------------ FIFO */

static void fifo_put(const uint32_t *words, uint32_t count)
{
	uint32_t first;

	if (bs.span_bad || FIFO_WORDS - bs.used < count) {
		bs.span_bad = true;
		return;
	}
	first = MIN(count, FIFO_WORDS - bs.wr_idx);
	memcpy(&fifo[bs.wr_idx], words, first * sizeof(uint32_t));
	memcpy(&fifo[0], &words[first], (count - first) * sizeof(uint32_t));
	bs.wr_idx = (bs.wr_idx + count) % FIFO_WORDS;
	bs.used += count;
	bs.span_words += count;
	bx->fill_max = MAX(bx->fill_max, bs.used);
}

static void fifo_roll_back(void)
{
	bs.wr_idx = (bs.wr_idx + FIFO_WORDS - bs.span_words) % FIFO_WORDS;
	bs.used -= bs.span_words;
	bs.span_words = 0;
}

/* Reader @p flw to gate position @p target: what it passes goes to the FIFO, or is skipped. */
static void follow_to(struct follower *flw, uint64_t target, bool store)
{
	while (flw->pos < target && !bs.fault) {
		const uint32_t lapped = flw->reader.lapped;
		const uint32_t *words;
		uint64_t index;
		uint32_t got = zsdr_stage_peek(&flw->reader, &words, &index,
					       (uint32_t)MIN(target - flw->pos, COPY_CHUNK));

		if (got == 0U || flw->reader.lapped != lapped) {
			bs.fault = true;
			return;
		}
		if (store) {
			fifo_put(words, got);
		}
		bs.fault = !zsdr_stage_advance(&flw->reader, got);
		flw->pos += got;
	}
}

/* The trailing reader to gate position @p target. A reader the sink lapped moves on to the
 * oldest valid position and counts: the next span gets a shorter pre-roll, nothing is lost. */
static void follow_trail(uint64_t target)
{
	struct follower *trail = &bs.trail;

	while (trail->pos < target) {
		const uint32_t lapped = trail->reader.lapped;
		const uint32_t *words;
		uint64_t index;
		const uint32_t got = zsdr_stage_peek(&trail->reader, &words, &index,
						     (uint32_t)MIN(target - trail->pos, COPY_CHUNK));

		if (trail->reader.lapped != lapped) {
			trail->pos = trail->reader.index - bs.origin;
			bx->trail_skips++;
			continue;
		}
		if (got == 0U) {
			return;
		}
		(void)zsdr_stage_advance(&trail->reader, got); /* nothing is stored from it */
		trail->pos += got;
	}
}

/* ------------------------------------------------------------------ spans */

static void begin_span(uint64_t start)
{
	bs.copy = bs.trail; /* a clone, so that the next span can start before this one ends */
	follow_to(&bs.copy, start, false);
	bs.copying = true;
	bs.span_bad = false;
	bs.span_base = bs.copy.pos;
	bs.span_words = 0;
}

static void drop_span(void)
{
	fifo_roll_back();
	bs.copying = false;
}

static void queue_span(void)
{
	struct span_desc *desc = &bx->queue[bx->q_wr % SPAN_Q];

	desc->base = bs.origin + bs.span_base;
	desc->words = bs.span_words;
	bx->q_wr++;
	bs.copying = false;
	bx->spans_taken++;
}

static void note_overrun(void)
{
	bx->overruns++;
	if (bs.servo_on) {
		sdrdsp_servo_note_overrun(&bx->servo);
	}
	drop_span();
}

static void log_span(const struct sdrdsp_span *span, uint32_t env_q8,
		     enum sdrdsp_class_verdict verdict)
{
	bx->log[bx->log_n++ % SPAN_LOG] = (struct span_rec){
		.burst_samples = span->burst_samples,
		.env_q8 = env_q8,
		.verdict = (uint8_t)verdict,
	};
	bx->env_max_q8 = MAX(bx->env_max_q8, env_q8);
}

static enum sdrdsp_class_verdict judge_span(const struct sdrdsp_span *span)
{
	enum sdrdsp_class_verdict verdict = SDRDSP_CLASS_OK;
	uint32_t env_q8 = 0;

	if (bx->live.class_mode != CLASS_OFF || bs.servo_on) {
		verdict = sdrdsp_class_judge(&bx->class_cfg, span, &env_q8);
		bx->verdicts[verdict]++;
		log_span(span, env_q8, verdict);
	}
	if (bs.servo_on) {
		sdrdsp_servo_note(&bx->servo, verdict);
	}
	return verdict;
}

static void close_span(const struct sdrdsp_span *span)
{
	enum sdrdsp_class_verdict verdict;

	follow_to(&bs.copy, span->end, true);
	if (bs.fault) {
		/* a reader was lapped: the span's words are not its own, the stream restarts */
		bx->hole_drops++;
		drop_span();
		return;
	}
	verdict = judge_span(span);
	if (bx->live.class_mode == CLASS_ON && verdict != SDRDSP_CLASS_OK) {
		drop_span();
	} else if (bs.span_bad || bx->q_wr - bx->q_rd >= SPAN_Q) {
		note_overrun();
	} else {
		queue_span();
	}
}

/* The gate passed max_burst_samples (class on): the span cannot be a frame. */
static void drop_overlong_span(const struct sdrdsp_span *span)
{
	(void)judge_span(span);
	drop_span();
}

static void handle_event(const struct sdrdsp_gate_event *event)
{
	if (event->kind == SDRDSP_GATE_OPEN) {
		begin_span(MAX(event->span.start, bs.trail.pos));
		return;
	}
	if (!bs.copying) {
		return; /* the rest of a span already dropped as overlong */
	}
	if (event->kind == SDRDSP_GATE_OVERLONG) {
		drop_overlong_span(&event->span);
	} else {
		close_span(&event->span);
	}
}

/* From inside the gate's feed: the stage still holds the samples of the chunk being scanned. */
static void on_event(void *ctx, const struct sdrdsp_gate_event *event)
{
	ARG_UNUSED(ctx);
	handle_event(event);
}

/* The copy reader follows the scan while a span is open; the trailing reader always keeps the
 * lag behind it, so that a span that follows another closely still gets its pre-roll. */
static void follow_scan(void)
{
	const uint64_t pos = sdrdsp_gate_pos(&bs.gate);

	if (bs.copying) {
		follow_to(&bs.copy, pos, true);
	}
	if (pos > bs.lag_samples) {
		follow_trail(pos - bs.lag_samples);
	}
}

/* Starts the stream over behind a hole: the span in progress is lost. */
static void restart_after_gap(struct rx_burst_gap *gap, uint32_t lost, bool lapped)
{
	if (bs.copying) {
		bx->hole_drops++; /* the one dropped as long was counted */
		drop_span();
	}
	reset_stream(rx_burst_stage_pos(), true);
	gap->hit = true;
	gap->lost = lost;
	gap->lapped = lapped;
}

static void apply_servo(void)
{
	if (bs.servo_on && sdrdsp_servo_tick(&bx->servo, k_uptime_get_32())) {
		apply_servo_levels();
	}
}

uint32_t rx_burst_scan(uint32_t max, struct rx_burst_gap *gap)
{
	const uint32_t t_start = zsdr_ccount();
	const uint32_t *words;
	uint64_t index;
	uint32_t got;

	*gap = (struct rx_burst_gap){0};
	got = zsdr_stage_peek(bs.reader, &words, &index, max);
	if (got == 0U) {
		return 0;
	}
	if (bs.expect_valid && index != bs.expect_index) {
		const uint32_t lost = (uint32_t)(index - bs.expect_index);

		bs.expect_index = index;
		restart_after_gap(gap, lost, false);
		return 0;
	}
	bs.expect_valid = true;
	bs.expect_index = index + got;
	sdrdsp_gate_feed(&bs.gate, (const int16_t *)(const void *)words, got, on_event, NULL);
	if (!zsdr_stage_advance(bs.reader, got)) {
		restart_after_gap(gap, 0, true);
		return got;
	}
	follow_scan();
	if (bs.fault) {
		restart_after_gap(gap, 0, true);
	}
	apply_servo();
	bx->scan_cyc += zsdr_ccount() - t_start;
	bx->scan_samples += got;
	return got;
}

/* ------------------------------------------------------------------ framer side */

bool rx_burst_peek(struct rx_burst_view *view, uint32_t max)
{
	const struct span_desc *desc;
	uint32_t left, count;

	if (bx->q_rd == bx->q_wr) {
		return false;
	}
	desc = &bx->queue[bx->q_rd % SPAN_Q];
	left = desc->words - bx->done_words;
	count = MIN(MIN(left, max), FIFO_WORDS - bs.rd_idx);
	view->words = &fifo[bs.rd_idx];
	view->count = count;
	view->base = desc->base + bx->done_words;
	view->last = count == left;
	return true;
}

void rx_burst_consume(uint32_t count)
{
	const struct span_desc *desc = &bx->queue[bx->q_rd % SPAN_Q];

	bs.rd_idx = (bs.rd_idx + count) % FIFO_WORDS;
	bs.used -= count;
	bx->done_words += count;
	if (bx->done_words >= desc->words) {
		bx->q_rd++;
		bx->done_words = 0;
	}
}

/* ------------------------------------------------------------------ shell */

static const char *const verdict_name[SDRDSP_CLASS_N] = {"ok", "short", "long", "envelope"};
static const char *const class_name[] = {"off", "on", "log"};

#define GATE_USAGE "usage: sflrc rx gate on|off|show [open_db close_db hang_us preroll_us] | " \
		   "class on|off|log | servo on|off|show   (- keeps a value, preroll_us 0 is auto)"

static void request_restart(void)
{
	atomic_set(&restart_req, 1);
}

/* The pre-roll's lag must fit the stage (once the rate is known). */
static int check_preroll(const struct shell *sh, const struct user_cfg *cfg)
{
	const uint32_t fs_hz = bs.phy_cfg != NULL ? bs.phy_cfg->fs_hz : 0U;
	struct sdrdsp_gate_cfg defaults;

	sdrdsp_gate_cfg_default(&defaults, fs_hz);
	if (fs_hz != 0U && cfg->preroll_us != 0U &&
	    !lag_fits(us_to_samples(fs_hz, cfg->preroll_us), defaults.block_samples)) {
		shell_error(sh, "preroll_us: the stage holds a quarter of it at most (%u samples)",
			    U(MAX_LAG_SAMPLES));
		return -EINVAL;
	}
	return 0;
}

/* argv[first..]: open_db close_db hang_us preroll_us into @p cfg; "-" keeps a value. */
static int parse_levels(const struct shell *sh, size_t argc, char **argv, size_t first,
			struct user_cfg *cfg)
{
	long open_mdb = (long)cfg->open_mdb, close_mdb = (long)cfg->close_mdb;
	const long mdb_max = 40000;

	if (argc > first && strcmp(argv[first], "-") != 0) {
		open_mdb = flrc_modecfg_milli(argv[first]);
	}
	if (argc > first + 1U && strcmp(argv[first + 1U], "-") != 0) {
		close_mdb = flrc_modecfg_milli(argv[first + 1U]);
	}
	if (open_mdb < 0 || close_mdb < 0 || open_mdb > mdb_max || close_mdb > open_mdb) {
		shell_error(sh, "open_db and close_db: 0 to 40 dB over the floor, close up to open");
		return -EINVAL;
	}
	cfg->open_mdb = (uint32_t)open_mdb;
	cfg->close_mdb = (uint32_t)close_mdb;
	for (size_t idx = first + 2U; idx < MIN(argc, first + 4U); idx++) {
		uint32_t *field = idx == first + 2U ? &cfg->hang_us : &cfg->preroll_us;

		if (strcmp(argv[idx], "-") != 0 && app_shell_u32(sh, argv[idx], 100000U, field) != 0) {
			return -EINVAL;
		}
	}
	if (cfg->hang_us == 0U) {
		shell_error(sh, "hang_us: at least 1");
		return -EINVAL;
	}
	return 0;
}

static void print_gate(const struct shell *sh)
{
	const struct sdrdsp_class_cfg *cls = &bx->class_cfg;
	const uint32_t shown = MIN(bx->log_n, SPAN_LOG);
	const struct user_cfg set = user_load();

	shell_print(sh, "gate: on=%u active=%u err=%d class=%s servo=%u open_mdb=%u close_mdb=%u "
			"hang_us=%u preroll_us=%u lag_samples=%u floor=%u",
		    set.on, bs.active, bs.error, class_name[set.class_mode], set.servo,
		    U(set.open_mdb), U(set.close_mdb), U(set.hang_us), U(set.preroll_us),
		    U(bs.lag_samples), U(sdrdsp_gate_floor(&bs.gate)));
	shell_print(sh, "gate: window=%u min_samples=%u max_samples=%u env_max_q8=%u fifo_words=%u",
		    bs.class_window, U(cls->min_samples), U(cls->max_samples), U(cls->env_max_q8),
		    U(FIFO_WORDS));
	for (uint32_t idx = 0; idx < shown; idx++) {
		const struct span_rec *rec = &bx->log[(bx->log_n - shown + idx) % SPAN_LOG];

		shell_print(sh, "gate: span burst_samples=%u env_q8=%u verdict=%s",
			    U(rec->burst_samples), U(rec->env_q8), verdict_name[rec->verdict]);
	}
}

static int cmd_gate_set(const struct shell *sh, size_t argc, char **argv)
{
	struct user_cfg next = user_load();
	const bool show = strcmp(argv[1], "show") == 0;

	if (parse_levels(sh, argc, argv, 2, &next) != 0) {
		return -EINVAL;
	}
	if (!show) {
		next.on = strcmp(argv[1], "on") == 0;
	}
	/* only turning it on starts a path the pre-roll must fit; off and show always go through */
	if (next.on && !show && check_preroll(sh, &next) != 0) {
		return -EINVAL;
	}
	user_store(&next);
	if (!show || argc > 2) {
		request_restart();
	}
	print_gate(sh);
	return 0;
}

static int cmd_gate_class(const struct shell *sh, size_t argc, char **argv)
{
	for (uint8_t mode = CLASS_OFF; argc > 2 && mode <= CLASS_LOG; mode++) {
		if (strcmp(argv[2], class_name[mode]) == 0) {
			struct user_cfg next = user_load();

			next.class_mode = mode;
			user_store(&next);
			request_restart();
			print_gate(sh);
			return 0;
		}
	}
	shell_error(sh, GATE_USAGE);
	return -EINVAL;
}

static void print_servo(const struct shell *sh)
{
	const struct sdrdsp_servo *servo = &bx->servo;

	shell_print(sh, "servo: on=%u active=%u open_mdb=%u close_mdb=%u rate_x10=%u ok=%u "
			"short=%u long=%u envelope=%u overruns=%u",
		    user_load().servo, bs.servo_on, U(servo->open_mdb),
		    U(servo->open_mdb - servo->cfg.offset_mdb), U(servo->last_rate_x10),
		    U(servo->counts[SDRDSP_CLASS_OK]), U(servo->counts[SDRDSP_CLASS_SHORT]),
		    U(servo->counts[SDRDSP_CLASS_LONG]), U(servo->counts[SDRDSP_CLASS_ENVELOPE]),
		    U(servo->overruns));
}

static int cmd_gate_servo(const struct shell *sh, size_t argc, char **argv)
{
	if (argc < 3 || (strcmp(argv[2], "on") != 0 && strcmp(argv[2], "off") != 0 &&
			 strcmp(argv[2], "show") != 0)) {
		shell_error(sh, GATE_USAGE);
		return -EINVAL;
	}
	if (strcmp(argv[2], "show") != 0) {
		struct user_cfg next = user_load();

		next.servo = strcmp(argv[2], "on") == 0;
		user_store(&next);
		request_restart();
	}
	print_servo(sh);
	return 0;
}

int rx_burst_cmd(const struct shell *sh, size_t argc, char **argv)
{
	if (strcmp(argv[1], "class") == 0) {
		return cmd_gate_class(sh, argc, argv);
	}
	if (strcmp(argv[1], "servo") == 0) {
		return cmd_gate_servo(sh, argc, argv);
	}
	if (strcmp(argv[1], "on") == 0 || strcmp(argv[1], "off") == 0 ||
	    strcmp(argv[1], "show") == 0) {
		return cmd_gate_set(sh, argc, argv);
	}
	shell_error(sh, GATE_USAGE);
	return -EINVAL;
}

void rx_burst_print_stats(const struct shell *sh)
{
	const uint64_t scanned = bx->scan_samples;

	shell_print(sh, "stats: gate=%u class=%s opens=%u open_samples=%llu fifo_fill_max=%u "
			"fifo_overruns=%u spans=%u rebaselines=%u hole_drops=%u stop_drops=%u "
			"trail_skips=%u",
		    bs.active, class_name[bx->live.class_mode], U(bs.gate.stats.opens),
		    (unsigned long long)bs.gate.stats.open_samples, U(bx->fill_max), U(bx->overruns),
		    U(bx->spans_taken), U(bs.gate.stats.rebaselines), U(bx->hole_drops),
		    U(bx->stop_drops), U(bx->trail_skips));
	shell_print(sh, "stats: rej_short=%u rej_long=%u rej_envelope=%u rej_fifo_full=%u "
			"class_ok=%u env_max_q8=%u scan_cyc_per_sample_x100=%u",
		    U(bx->verdicts[SDRDSP_CLASS_SHORT]), U(bx->verdicts[SDRDSP_CLASS_LONG]),
		    U(bx->verdicts[SDRDSP_CLASS_ENVELOPE]), U(bx->overruns),
		    U(bx->verdicts[SDRDSP_CLASS_OK]), U(bx->env_max_q8),
		    U(scanned != 0U ? (uint32_t)(bx->scan_cyc * 100U / scanned) : 0U));
}
