/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The live receiver: `sflrc rx start|stop|stats|frames|trace|gate`.
 *
 * CPU 1 runs zsdr_ring_run() (thread flrc_ring, cooperative): 16 MS/s box 4 filtered to 4 MS/s,
 * halved to 2 MS/s for the slow FLRC rates, the band mixed to 0 Hz (the LO sits 4 MHz below the
 * centre), written into SRAM bank 2 by zsdr_stage_sink(). That stage holds 16240 samples (8 ms at
 * 2 MS/s): CPU 0 (thread flrc_phy, below the shell) feeds what it holds straight to the framer,
 * flrc_phy_feed(), at every turn, with no copy through a ring of its own. The framer's cost a
 * sample is below the sample period on average, and its longest call (a burst's sync search) is
 * far below 8 ms. A hole in the stage's stream ends the frame in progress (flrc_phy_flush()). Frames go
 * through a queue to `frames`; the carrier offset of every frame
 * with a good CRC goes to the crystal calibration (app_cal_feed()).
 *
 * `gate` (on by default) puts the burst path in front of that: a signal gate (rx_burst.c) scans
 * every sample, copies the spans it opens into a FIFO in PSRAM, and the framer reads those spans
 * from there, with a flush after each, so that it neither runs on noise nor has to keep up with
 * the stage during a long burst. `gate off` is the path above, for comparison.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/util.h>

#include <zsdr/flrc_fec.h>
#include <zsdr/flrc_phy.h>
#include <zsdr/zsdr.h>
#include <zsdr/zsdr_place.h>
#include <zsdr/zsdr_ring.h>
#include <zsdr/zsdr_ring_stage.h>
#include <zsdr/zsdr_xtensa.h>

#include "app_cal.h"
#include "app_rx.h"
#include "app_shell.h"
#include "modecfg.h"
#include "rx.h"
#include "rx_burst.h"
#include "s3tx.h"

#define U(x) ((unsigned int)(x))

/* The AGC preamble `rx start pre=` accepts, bits. */
#define PRE_BITS_MIN_FLRC 8U
#define PRE_BITS_MIN_GFSK 4U
#define PRE_BITS_MAX      32U

#if defined(CONFIG_SCHED_CPU_MASK)
#define PIN_CPU(t, c) (void)k_thread_cpu_pin((t), (c))
#else
#define PIN_CPU(t, c) ((void)0)
#endif

/* The ring's unit (zsdr_ring_cfg::unit_pairs): the stage's bank 2 needs at most about 3000. */
#define RING_UNIT_PAIRS 2048U
#define RING_RESTARTS   16U
/* Samples one turn of the receive loop feeds the framer at most (the stage holds 16240). */
#define FEED_MAX 512U
/* Pieces of FEED_MAX samples the gate scans before the framer gets a turn. */
#define SCAN_TURNS 16U
#define WORK_BYTES 6144U
#define FRAME_HEAD 16U
#define TRACE_N    128U
#define BURST_TRACE_CYC 150000U /* a burst shorter than this is a false start: not traced */

/* Static data in PSRAM plus its heap must fit the PSRAM (2 MiB quad, 8 MiB octal), with room for
 * the library's own. */
#define TX_PSRAM_KB                                                                                \
	COND_CODE_1(CONFIG_APP_FLRC_TX,                                                            \
		    (CONFIG_ZSDR_TX_DAC_RING_SAMPLES / 256 + CONFIG_APP_FLRC_TX_PRERENDER_KB), (0))
BUILD_ASSERT(CONFIG_APP_CAP_KB + TX_PSRAM_KB + CONFIG_APP_RX_BURST_KB + 32 +
		     CONFIG_ESP_SPIRAM_HEAP_SIZE / 1024 <= CONFIG_ESP_SPIRAM_SIZE / 1024 - 16,
	     "capture buffer, transmitter, burst FIFO and PSRAM heap do not fit the PSRAM");

enum rx_state {
	RX_IDLE = 0,
	RX_STARTING,
	RX_RUNNING,
};

enum trace_ev {
	EV_FRAME = 1,
	EV_GAP,
	EV_FULL,
	EV_FLUSH,
	EV_BURST, /* a long burst ended: a is the cycles it took */
	EV_FPOS,  /* a frame's place in the stage: see frame_cb() */
	EV_SYNC,  /* a frame's sync errors: a, b are the low and high word of the mask */
};

/* A frame as `frames` prints it. */
struct rx_frame {
	uint32_t n, chk;
	int32_t rssi_cdb, cfo_hz, ppm;
	uint16_t len;
	uint8_t crc; /* 0 bad, 1 ok, 2 none */
	uint8_t slot, serr;
	uint64_t smask;
	uint8_t head[FRAME_HEAD];
};

struct trace_rec {
	uint64_t pos;
	int32_t a, b;
	uint8_t ev;
};

struct trace_buf {
	uint32_t wr;
	bool on;
	struct trace_rec rec[TRACE_N];
};

ZSDR_STACK_DEFINE(ring_stack, 2048);
ZSDR_STACK_DEFINE(phy_stack, 4096);
static struct k_thread ring_thread, phy_thread;

/* Frame queue, the PHY's ring and the trace live in PSRAM; the framer's symbol buffer is hot. */
ZSDR_BUF_DEFINE(BULK, struct rx_frame, frame_q_buf, [CONFIG_APP_RX_FRAMES], 4, NONE);
ZSDR_BUF_DEFINE(BULK, struct trace_buf, trace_buf, [1], 8, NONE);
/* The Viterbi memory of the coding rates 1/2 and 3/4 (flrc_phy_fec_bytes(): 11.8 KB). */
#define FEC_BYTES 12288U
ZSDR_BUF_DEFINE(BULK, uint8_t, fec_mem, [FEC_BYTES], 16, NONE);
static uint8_t hot_mem[WORK_BYTES] __aligned(16);
static struct k_msgq frame_q;

static struct flrc_phy phy;
static struct flrc_phy_cfg phy_cfg;
static bool phy_valid, phy_half;

static K_SEM_DEFINE(ring_go, 0, 1);
static K_SEM_DEFINE(ring_done, 0, 1);
static K_SEM_DEFINE(phy_go, 0, 1);
static K_SEM_DEFINE(phy_done, 0, 1);
static K_SEM_DEFINE(phy_ready, 0, 1);
static atomic_t ring_stop_req, rx_stop_req;
static volatile enum rx_state rx_state;
static volatile bool phy_run_flag;

/* What the ring thread's runs add up to. */
static struct {
	int ret;
	uint32_t runs, units, abandoned, lost_pairs, late_max, stalls;
	uint64_t idle_cycles, elapsed_us;
} ring_tot;

/* The receive loop's counters (PHY thread writes, the shell reads). */
static struct {
	struct zsdr_stage_reader rd;
	uint64_t expect, produced;
	/* Stage position of the framer's sample 0 (its last flush), and of the end of the chunk it
	 * is fed now: the framer's sample counts become stage positions, the base of rx.produced. */
	uint64_t pos_base, feed_end;
	bool span_open; /* burst path: the framer is inside a span */
	bool first, gap_pending;
	uint32_t gaps, lost, lapped, full, fill_max;
	uint32_t frames, ok, crc_bad, q_drop, q_drop_read, seq, ring_ended;
	uint32_t t_start_ms, t_end_ms; /* uptime at the start of the loop, and at its end (0: running) */
	uint64_t work_cyc, drain_cyc;
	uint64_t burst_cyc, burst_samples, burst_mark;
	bool in_burst; /* feeds that began or ended inside a burst */
	uint64_t samples;
	uint32_t work_max;
	int32_t cfo_hz, rssi_cdb;
	int err;
} rx;

/* The last frame's whole payload (`rx last`): the frames queue keeps FRAME_HEAD bytes only. For the
 * coded FLRC analysis (receive CR 1/2 or 3/4 frames with the uncoded demodulator, hdr=fixed crc=0,
 * and read the hard bits that followed the sync word). */
static struct {
	struct k_spinlock lock;
	uint32_t n;
	uint8_t len;
	uint8_t data[FLRC_PHY_MAX_PAYLOAD];
} last_frame;

/* ------------------------------------------------------------------ trace */

static void trace_add(enum trace_ev kind, uint64_t pos, int32_t first, int32_t second)
{
	struct trace_buf *trc = &trace_buf[0];
	struct trace_rec *rec;

	if (!trc->on) {
		return;
	}
	rec = &trc->rec[trc->wr % TRACE_N];
	rec->pos = pos;
	rec->a = first;
	rec->b = second;
	rec->ev = (uint8_t)kind;
	trc->wr = trc->wr + 1U;
}

/* ------------------------------------------------------------------ ring thread (CPU 1) */

static void ring_fn(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	for (;;) {
		k_sem_take(&ring_go, K_FOREVER);
		memset(&ring_tot, 0, sizeof(ring_tot));
		while (!atomic_get(&ring_stop_req)) {
			struct zsdr_ring_stats ring_stats = {0};
			struct zsdr_ring_cfg cfg = {
				.decim = ZSDR_RING_DECIM_BOX4,
				.shift_fs4 = true,
				.sink = zsdr_stage_sink,
				.subsample = !IS_ENABLED(CONFIG_APP_RING_SUMS),
				.unit_pairs = RING_UNIT_PAIRS,
				.spare_bank_app = true,
				/* the S3 only listens: the re-force is a hole every second */
				.no_gain_refresh = true,
			};
			int ret;

			zsdr_stage_run_start();
			ret = zsdr_ring_run(&cfg, &ring_stats);
			ring_tot.ret = ret;
			ring_tot.runs++;
			ring_tot.units += ring_stats.units;
			ring_tot.abandoned += ring_stats.abandoned;
			ring_tot.lost_pairs += ring_stats.lost_pairs;
			ring_tot.late_max = MAX(ring_tot.late_max, ring_stats.late_max);
			ring_tot.stalls += ring_stats.stalls;
			ring_tot.idle_cycles += ring_stats.idle_cycles;
			ring_tot.elapsed_us += ring_stats.elapsed_us;
			/* -EIO is a late bank switch: start over (a hole the receiver handles). */
			if (ret != -EIO) {
				break;
			}
			k_busy_wait(1000);
		}
		k_sem_give(&ring_done);
	}
}

static void ring_stop_wait(void)
{
	int tries = 0;

	atomic_set(&ring_stop_req, 1);
	do {
		zsdr_ring_stop();
	} while (k_sem_take(&ring_done, K_MSEC(2)) != 0 && ++tries < 1000);
}

/* ------------------------------------------------------------------ PHY thread (CPU 0) */

static void frame_cb(const struct flrc_phy_frame *frame, void *user)
{
	/* Static: the PHY thread is the only caller, and its stack is tight. */
	static struct rx_frame rec;

	ARG_UNUSED(user);
	rec = (struct rx_frame){
		.n = rx.seq,
		.chk = crc32_ieee(frame->payload, frame->len),
		.rssi_cdb = frame->power_cdb,
		.cfo_hz = frame->cfo_hz,
		.ppm = frame->clock_ppm,
		.len = frame->len,
		.crc = !frame->crc_present ? 2U : (frame->crc_ok ? 1U : 0U),
		.slot = frame->sync_slot,
		.serr = frame->sync_err,
		.smask = frame->sync_mask,
	};
	memcpy(rec.head, frame->payload, MIN((size_t)frame->len, (size_t)FRAME_HEAD));
	K_SPINLOCK(&last_frame.lock) {
		last_frame.n = rx.seq;
		last_frame.len = frame->len;
		memcpy(last_frame.data, frame->payload, frame->len);
	}
	rx.seq++;
	rx.frames++;
	rx.cfo_hz = frame->cfo_hz;
	rx.rssi_cdb = frame->power_cdb;
	if (frame->crc_present && !frame->crc_ok) {
		rx.crc_bad++;
	} else {
		rx.ok++;
	}
	if (frame->crc_present && frame->crc_ok) {
		app_cal_feed((float)frame->cfo_hz);
	}
	trace_add(EV_FRAME, rx.pos_base + frame->sync_sample,
		  (int32_t)(frame->len | (uint32_t)rec.crc << 16), frame->cfo_hz);
	trace_add(EV_FPOS, rx.pos_base + frame->sync_sample,
		  (int32_t)(rx.feed_end - (rx.pos_base + frame->end_sample)),
		  (int32_t)(frame->end_sample - frame->sync_sample));
	trace_add(EV_SYNC, rx.pos_base + frame->sync_sample, (int32_t)(uint32_t)frame->sync_mask,
		  (int32_t)(uint32_t)(frame->sync_mask >> 32));
	if (k_msgq_put(&frame_q, &rec, K_NO_WAIT) != 0) {
		static struct rx_frame old;

		(void)k_msgq_get(&frame_q, &old, K_NO_WAIT);
		(void)k_msgq_put(&frame_q, &rec, K_NO_WAIT);
		rx.q_drop++;
	}
}

/* @p got samples ending at stage position @p end_pos through the framer, with the cycle and burst
 * accounting. Returns the cycles the framer took. */
static uint32_t run_phy(const uint32_t *words, uint32_t got, uint64_t end_pos)
{
	const uint32_t t_feed = zsdr_ccount();
	const bool burst_in = flrc_phy_in_burst(&phy);
	uint32_t t_done;

	rx.feed_end = end_pos;
	flrc_phy_feed(&phy, (const int16_t *)(const void *)words, got);
	t_done = zsdr_ccount();
	if (burst_in || flrc_phy_in_burst(&phy)) {
		rx.burst_cyc += t_done - t_feed;
		rx.burst_samples += got;
	}
	const bool burst_out = flrc_phy_in_burst(&phy);

	if (burst_out != rx.in_burst) {
		const uint32_t cyc = (uint32_t)(rx.burst_cyc - rx.burst_mark);

		if (!burst_out && cyc >= BURST_TRACE_CYC) {
			trace_add(EV_BURST, end_pos, (int32_t)cyc, 0);
		}
		rx.burst_mark = rx.burst_cyc;
		rx.in_burst = burst_out;
	}
	rx.work_cyc += t_done - t_feed;
	rx.work_max = MAX(rx.work_max, t_done - t_feed);
	rx.samples += got;
	return t_done - t_feed;
}

/* What the stage holds, at most FEED_MAX samples, through the framer. A hole in the stream (or a
 * reader the sink lapped) is noted; the main loop then flushes. Returns the samples fed. */
static uint32_t feed(void)
{
	const uint32_t *words;
	uint64_t index;
	uint32_t got, framer_cyc;
	const uint32_t t_start = zsdr_ccount();

	got = zsdr_stage_peek(&rx.rd, &words, &index, FEED_MAX);
	if (got == 0U) {
		return 0;
	}
	if (!rx.first && index != rx.expect) {
		const uint32_t lost = (uint32_t)(index - rx.expect);

		rx.gaps++;
		rx.lost += lost;
		rx.lapped = rx.rd.lapped;
		rx.gap_pending = true;
		rx.expect = index;
		trace_add(EV_GAP, rx.produced, (int32_t)lost, 0);
		return 0;
	}
	rx.first = false;
	rx.fill_max = MAX(rx.fill_max, zsdr_stage_written() - rx.rd.pos); /* the backlog, samples */
	framer_cyc = run_phy(words, got, rx.produced + got);
	rx.produced += got;
	rx.expect = index + got;
	if (!zsdr_stage_advance(&rx.rd, got)) {
		rx.gaps++;
		rx.lapped = rx.rd.lapped;
		rx.gap_pending = true;
		trace_add(EV_GAP, rx.produced, 0, 1);
	}
	/* the bookkeeping around the framer: the stats' drain cost */
	rx.drain_cyc += (zsdr_ccount() - t_start) - framer_cyc;
	return got;
}

/* The burst path's samples through the framer: one piece of the oldest span in the FIFO. */
static uint32_t feed_fifo(void)
{
	struct rx_burst_view view;

	if (!rx_burst_peek(&view, FEED_MAX)) {
		return 0;
	}
	if (!rx.span_open) {
		rx.pos_base = view.base;
		rx.span_open = true;
	}
	(void)run_phy(view.words, view.count, view.base + view.count);
	rx.produced = view.base + view.count;
	rx_burst_consume(view.count);
	if (view.last) {
		flrc_phy_flush(&phy);
		rx.span_open = false;
	}
	return view.count;
}

/* The burst path's gate over what the stage holds, at most SCAN_TURNS pieces. */
static uint32_t scan_stage(void)
{
	uint32_t scanned = 0;

	rx.fill_max = MAX(rx.fill_max, zsdr_stage_written() - rx.rd.pos);
	for (uint32_t turn = 0; turn < SCAN_TURNS; turn++) {
		struct rx_burst_gap gap;
		const uint32_t got = rx_burst_scan(FEED_MAX, &gap);

		if (gap.hit) {
			rx.gaps++;
			rx.lost += gap.lost;
			rx.lapped = rx.rd.lapped;
			trace_add(EV_GAP, rx_burst_stage_pos(), (int32_t)gap.lost, gap.lapped);
		} else if (got == 0U) {
			break;
		}
		scanned += got;
	}
	return scanned;
}

/* The burst path went on, off or started over: the framer starts over at the stage position of the
 * reader (what it held is lost, as at a hole). */
static void switch_path(uint64_t stage_pos)
{
	flrc_phy_flush(&phy);
	trace_add(EV_FLUSH, stage_pos, 0, 1);
	rx.produced = stage_pos;
	rx.pos_base = stage_pos;
	rx.span_open = false;
	rx.gap_pending = false;
	rx.first = true;
}

static void poll_burst_path(void)
{
	const uint64_t stage_pos = rx_burst_active() ? rx_burst_stage_pos() : rx.produced;

	if (rx_burst_poll(stage_pos)) {
		switch_path(stage_pos);
	}
}

static bool feed_once(void)
{
	if (rx_burst_active()) {
		const uint32_t scanned = scan_stage();

		return (scanned | feed_fifo()) != 0U;
	}
	if (rx.gap_pending) {
		/* the frames before the hole, then the receiver starts over */
		flrc_phy_flush(&phy);
		rx.pos_base = rx.produced;
		trace_add(EV_FLUSH, rx.produced, 0, 0);
		rx.gap_pending = false;
		return true;
	}
	return feed() != 0U;
}

static void rx_loop(void)
{
	while (!atomic_get(&rx_stop_req)) {
		if (k_sem_count_get(&ring_done) != 0U) {
			rx.ring_ended = 1;
			rx.err = ring_tot.ret;
			break;
		}
		poll_burst_path();
		if (!feed_once()) {
			k_usleep(100);
		}
	}
}

/* Mismatches of the vector Viterbi kernel against its C twin at the last receiver start. */
#ifdef CONFIG_ZSDR_FLRC_PIE
static unsigned int fec_pie_bad;
#endif

/* Brings the framer and the ring up, reports through phy_ready, receives until stopped. */
static void phy_run(void)
{
	int ret;

	memset(&rx, 0, sizeof(rx));
	rx.first = true;
	k_msgq_purge(&frame_q);
	ret = flrc_phy_init_split(&phy, &phy_cfg, hot_mem, sizeof(hot_mem), NULL, 0, frame_cb,
				  NULL);
	if (ret == 0) {
		ret = flrc_phy_fec_attach(&phy, fec_mem, sizeof(fec_mem));
	}
#ifdef CONFIG_ZSDR_FLRC_PIE
	fec_pie_bad = flrc_fec_pie_check(); /* a vector kernel that differs from its twin is dropped */
#endif
	phy_valid = ret == 0;
	if (ret == 0) {
		zsdr_stage_init(phy_half);
		zsdr_stage_reader_init(&rx.rd);
		rx_burst_attach(&phy_cfg, &rx.rd);
		atomic_set(&ring_stop_req, 0);
		k_sem_reset(&ring_done);
		k_sem_give(&ring_go);
		for (int64_t t_start = k_uptime_get(); zsdr_stage_written() == 0U;) {
			if (k_sem_count_get(&ring_done) != 0U || k_uptime_get() - t_start > 1000) {
				ret = ring_tot.ret != 0 ? ring_tot.ret : -ETIMEDOUT;
				break;
			}
			k_usleep(200);
		}
	}
	rx.err = ret;
	if (ret == 0) {
		trace_buf[0].wr = 0;
		rx_state = RX_RUNNING;
		rx.t_start_ms = k_uptime_get_32();
		k_sem_give(&phy_ready);
		rx_loop();
		rx.t_end_ms = k_uptime_get_32();
		rx_burst_stop();
	}
	ring_stop_wait();
	if (ret != 0) {
		k_sem_give(&phy_ready);
	}
	rx_state = RX_IDLE;
}

static void phy_fn(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	for (;;) {
		k_sem_take(&phy_go, K_FOREVER);
		phy_run();
		k_sem_give(&phy_done);
	}
}

void flrc_rx_init(void)
{
	k_msgq_init(&frame_q, (char *)frame_q_buf, sizeof(struct rx_frame), CONFIG_APP_RX_FRAMES);
	trace_buf[0].on = true;
	k_thread_create(&ring_thread, ring_stack, K_KERNEL_STACK_SIZEOF(ring_stack), ring_fn, NULL,
			NULL, NULL, K_PRIO_COOP(2), 0, K_FOREVER);
	k_thread_name_set(&ring_thread, "flrc_ring");
	PIN_CPU(&ring_thread, 1);
	k_thread_start(&ring_thread);
	k_thread_create(&phy_thread, phy_stack, K_KERNEL_STACK_SIZEOF(phy_stack), phy_fn, NULL,
			NULL, NULL, K_LOWEST_APPLICATION_THREAD_PRIO - 1, 0, K_FOREVER);
	k_thread_name_set(&phy_thread, "flrc_phy");
	PIN_CPU(&phy_thread, 0);
	k_thread_start(&phy_thread);
}

bool flrc_rx_running(void)
{
	return rx_state != RX_IDLE;
}

uint32_t flrc_rx_lo_khz(void)
{
	return app_rx.centre_khz - APP_RX_LO_BELOW_KHZ;
}

/* ------------------------------------------------------------------ shell */

/* The receiver's own options behind the framing ones of modecfg.c. */
static int parse_options(const struct shell *sh, size_t argc, char **argv, size_t first,
			 struct flrc_phy_cfg *cfg, long *fs_msps)
{
	const bool gfsk = cfg->mode == FLRC_PHY_MODE_GFSK;

	for (size_t idx = first; idx < argc; idx++) {
		char *val = strchr(argv[idx], '=');
		long num;
		int ret;

		if (val != NULL) {
			*val++ = '\0';
		}
		ret = flrc_modecfg_option(sh, argv[idx], val, cfg);
		if (ret == 0) {
			continue;
		}
		if (ret != -ENOENT) {
			return ret;
		}
		if (app_shell_long(sh, val, 0, 255, &num) != 0) {
			shell_error(sh, "for %s", argv[idx]);
			return -EINVAL;
		}
		if (strcmp(argv[idx], "pre") == 0) {
			if (num < (gfsk ? PRE_BITS_MIN_GFSK : PRE_BITS_MIN_FLRC) || num > PRE_BITS_MAX) {
				shell_error(sh, "pre: AGC preamble bits, %u to %u", gfsk ?
					    PRE_BITS_MIN_GFSK : PRE_BITS_MIN_FLRC, PRE_BITS_MAX);
				return -EINVAL;
			}
			cfg->pre_bits = (uint8_t)num;
		} else if (strcmp(argv[idx], "tol") == 0) {
			cfg->sync_tol = (uint8_t)num;
		} else if (strcmp(argv[idx], "fs") == 0) {
			*fs_msps = num;
		} else if (strcmp(argv[idx], "inv") == 0) {
			cfg->invert = num != 0;
		} else if (strcmp(argv[idx], "trig") == 0) {
			cfg->trig_db = (uint8_t)num;
		} else {
			shell_error(sh, "unknown option: %s (sync nosync tol crc len hdr cr fs inv trig pre"
					"%s)", argv[idx], gfsk ? " white" : "");
			return -EINVAL;
		}
	}
	return 0;
}

/* The receive filter's BT of `rx start`: auto (0) or 0.1 to 4. */
static int parse_bt(const struct shell *sh, const char *text, struct flrc_phy_cfg *cfg)
{
	long milli;

	if (strcmp(text, "auto") == 0) {
		cfg->bt_q8 = 0;
		return 0;
	}
	milli = flrc_modecfg_milli(text);
	if (milli < 100 || milli > 4000) {
		shell_error(sh, "bt: auto or 0.1 to 4 (the receive filter, not the sender's)");
		return -EINVAL;
	}
	cfg->bt_q8 = (uint16_t)((milli * 256 + 500) / 1000);
	return 0;
}

/* The ring's rates: 2 MS/s up to 0.65 Mb/s, else 4. 8 MS/s (GFSK 1.6 and 2 Mb/s) it lacks. */
static int pick_fs(const struct shell *sh, bool gfsk, long rate_kbps, long *fs_msps)
{
	if (*fs_msps == 0) {
		*fs_msps = rate_kbps <= 650 ? 2 : 4;
		if (gfsk && rate_kbps > 1000) {
			shell_error(sh, "gfsk %ld kb/s needs 8 MS/s: the ring offers 2 and 4 MS/s "
					"(fs=4 tries 4)", rate_kbps);
			return -ENOTSUP;
		}
	}
	if (*fs_msps != 2 && *fs_msps != 4) {
		shell_error(sh, "fs=2|4 (MS/s)");
		return -EINVAL;
	}
	return 0;
}

#define START_USAGE \
	"usage: sflrc rx start flrc <kb/s> <bt|auto> [opt..] | gfsk <kb/s> <h> <bt|auto> [white] [opt..]"

static void print_started(const struct shell *sh, const struct flrc_phy_cfg *cfg, size_t hot,
			  size_t ring)
{
	shell_print(sh, "rx: running mode=%s rate_hz=%u fs=%u h_q12=%u bt_q8=%u hdr=%u len=%u crc=%u cr=%u "
			"white=%u inv=%u pre=%u ring=%u hot=%u ringmem=%u",
		    cfg->mode == FLRC_PHY_MODE_GFSK ? "gfsk" : "flrc", U(cfg->rate_hz), U(cfg->fs_hz),
		    U(cfg->h_q12), U(cfg->bt_q8),
		    cfg->header, U(cfg->length), U(cfg->crc), U(cfg->cr), cfg->whiten, cfg->invert,
		    U(cfg->pre_bits), U(cfg->ring_samples), U(hot), U(ring));
}

/*
 * sflrc rx start flrc <kb/s 260|325|520|650|1040|1300> <bt auto|0.3..> [options]
 * sflrc rx start gfsk <kb/s 125..2000> <h 0.35..> <bt auto|..> [white] [options]
 */
static int cmd_start(const struct shell *sh, size_t argc, char **argv)
{
	struct flrc_phy_cfg cfg;
	long fs_msps = 0;
	size_t bt_idx;
	size_t hot, ring;
	int ret = flrc_modecfg_head(sh, argc - 1U, &argv[1], START_USAGE, &cfg, &bt_idx);

	if (ret != 0) {
		return ret;
	}
	const bool gfsk = cfg.mode == FLRC_PHY_MODE_GFSK;
	const long rate_kbps = (long)(cfg.rate_hz / 1000U);

	(void)k_sem_take(&phy_done, K_NO_WAIT);
	if (flrc_rx_running()) {
		shell_error(sh, "the receiver runs: sflrc rx stop");
		return -EBUSY;
	}
	if (flrc_s3tx_busy()) {
		shell_error(sh, "the transmitter runs: wait for sflrc tx to end");
		return -EBUSY;
	}
	ret = parse_bt(sh, argv[bt_idx + 1U], &cfg);
	if (ret == 0) {
		ret = parse_options(sh, argc, argv, bt_idx + 2U, &cfg, &fs_msps);
	}
	if (ret != 0) {
		return ret;
	}
	if (!cfg.header && cfg.length == 0U) {
		shell_error(sh, "hdr=fixed needs len=<bytes>");
		return -EINVAL;
	}
	ret = pick_fs(sh, gfsk, rate_kbps, &fs_msps);
	if (ret != 0) {
		return ret;
	}
	cfg.fs_hz = (uint32_t)fs_msps * 1000000U;
	cfg.ring_samples = 0; /* the framer reads the stage's samples as they come: no own ring */
	ret = flrc_phy_cfg_check(&cfg);
	if (ret != 0 || flrc_phy_mem_split(&cfg, &hot, &ring) != 0) {
		shell_error(sh, "configuration refused (%d): rate/fs/h/sync/crc/len out of range", ret);
		return ret != 0 ? ret : -EINVAL;
	}
	if (flrc_phy_fec_bytes(&cfg) > sizeof(fec_mem)) {
		shell_error(sh, "the Viterbi memory needs %u bytes, there are %u", U(flrc_phy_fec_bytes(&cfg)),
			    U(sizeof(fec_mem)));
		return -ENOMEM;
	}
	if (hot > sizeof(hot_mem)) {
		shell_error(sh, "the receiver needs %u bytes, there are %u", U(hot),
			    U(sizeof(hot_mem)));
		return -ENOMEM;
	}
	ret = app_rx_up(sh);
	if (ret != 0) {
		return ret;
	}
	phy_cfg = cfg;
	phy_half = fs_msps == 2;
	atomic_set(&rx_stop_req, 0);
	rx_state = RX_STARTING;
	k_sem_reset(&phy_ready);
	k_sem_give(&phy_go);
	if (k_sem_take(&phy_ready, K_MSEC(3000)) != 0 || rx.err != 0) {
		int err = rx.err != 0 ? rx.err : -ETIMEDOUT;

		shell_error(sh, "rx failed to start: %d (no samples, or the receiver refused)", err);
		atomic_set(&rx_stop_req, 1);
		(void)k_sem_take(&phy_done, K_MSEC(3000));
		return err;
	}
	print_started(sh, &cfg, hot, ring);
	return 0;
}

int flrc_rx_stop(const struct shell *sh)
{
	if (k_sem_take(&phy_done, K_NO_WAIT) == 0) {
		shell_print(sh, "rx: stopped (had ended: err=%d ring_ended=%u)", rx.err,
			    U(rx.ring_ended));
		return 0;
	}
	if (rx_state == RX_IDLE) {
		shell_print(sh, "rx: not running");
		return 0;
	}
	atomic_set(&rx_stop_req, 1);
	if (k_sem_take(&phy_done, K_MSEC(3000)) != 0) {
		shell_error(sh, "rx: the receiver thread does not stop");
		return -ETIMEDOUT;
	}
	shell_print(sh, "rx: stopped");
	return 0;
}

/* In the PSRAM, like the receiver's own decoder memory: internal RAM has no room for them. */
ZSDR_BUF_DEFINE(BULK, uint8_t, fec_bits, [FLRC_FEC_MAX_CODED], 16, NOINIT);
ZSDR_BUF_DEFINE(BULK, uint8_t, fec_info, [FLRC_FEC_MAX_INFO], 16, NOINIT);
ZSDR_BUF_DEFINE(BULK, uint64_t, fec_surv, [FLRC_FEC_SCRATCH_WORDS], 16, NOINIT);

/* sflrc rx fec: the vector trellis kernel against its C twin, and the cycles of a 117 B frame. */
static int cmd_fec(const struct shell *sh, size_t argc, char **argv)
{
	const unsigned int n_info = 16U + 8U * 117U + 16U;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
#ifdef CONFIG_ZSDR_FLRC_PIE
	shell_print(sh, "fec: pie selftest mismatches=%u of 200", flrc_fec_pie_selftest(200U));
#endif
	for (unsigned int rate = 0; rate < 2U; rate++) {
		size_t coded;
		uint32_t start, cycles;
		unsigned int metric;

		for (unsigned int i = 0; i < n_info; i++) {
			fec_bits[i] = (uint8_t)((i * 2654435761U) >> 31);
		}
		coded = flrc_fec_encode(fec_bits, n_info, FLRC_FEC_MAX_CODED, (enum flrc_fec_rate)rate);
		fec_bits[3] ^= 1U;
		start = k_cycle_get_32();
		metric = flrc_fec_decode(fec_bits, coded, n_info, (enum flrc_fec_rate)rate,
					 fec_surv, fec_info);
		cycles = k_cycle_get_32() - start;
		shell_print(sh, "fec: rate=%s n_info=%u decode_cycles=%u metric=%u",
			    rate == 0U ? "1/2" : "3/4", n_info, (unsigned int)cycles, metric);
	}
	return 0;
}

static int cmd_stop(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	return flrc_rx_stop(sh);
}

/* The trigger's counters, and the false starts a second over the time the loop has run. */
static void print_d2_stats(const struct shell *sh, bool valid)
{
	struct gfsk_d2_stats trigger = {0};
	const uint32_t end_ms = rx.t_end_ms != 0U ? rx.t_end_ms : k_uptime_get_32();
	const uint32_t run_ms = rx.t_start_ms != 0U ? end_ms - rx.t_start_ms : 0U;

	if (valid) {
		gfsk_d2_get_stats(&phy.d2, &trigger);
	}
	shell_print(sh, "stats: d2_bursts=%u d2_false_starts=%u d2_false_samples=%u "
			"d2_frame_ends=%u d2_tail_samples=%u d2_false_per_s_x100=%u",
		    U(trigger.bursts), U(trigger.false_starts), U(trigger.false_samples),
		    U(trigger.frame_ends), U(trigger.tail_samples),
		    U(run_ms != 0U ? (uint32_t)((uint64_t)trigger.false_starts * 100000U / run_ms) : 0U));
}

/*
 * stats: lines of key=value pairs, the numbers in decimal.
 *  stats: running= mode= rate_hz= fs= pre= ring= hot=
 *  stats: d2_bursts= d2_false_starts= d2_false_samples= d2_frame_ends= d2_tail_samples=
 *         d2_false_per_s_x100= (the trigger, see gfsk_d2_get_stats())
 *  stats: frames= ok= crc_bad= syncs= aborted= overrun= dropped_syms= q_drop= sync_rejected=
 *  stats: gaps= lost= lapped= ring_full= fill_max= ring_runs= ring_abandoned= ring_lost_pairs=
 *         ring_late_max= ring_stalls= ring_ended= err=
 *  stats: samples= cyc_per_sample_x100= drain_cyc_per_sample_x100= rt_pct_x10= work_max=
 *         cfo_hz= rssi_cdb=
 *  stats: idle_cyc_per_sample_x100= burst_cyc_per_sample_x100= burst_samples= (feeds that began or
 *         ended inside a burst count as burst)
 *  stats: fec_pie= selftest_bad= (S3: the Viterbi on the vector kernel or the C twin; mismatches at start)
 *  stats: ring_idle_pct_x10= (the ring CPU's spare time in the runs that ended: after rx stop)
 *  stats: gate= class= opens= open_samples= fifo_fill_max= (samples) fifo_overruns= spans=
 *         rebaselines=; rej_short= rej_long= rej_envelope= rej_fifo_full= class_ok=
 *         env_max_q8= scan_cyc_per_sample_x100= (the burst path, see `gate`)
 */
static int cmd_stats(const struct shell *sh, size_t argc, char **argv)
{
	const struct flrc_phy_stats *phy_st = flrc_phy_stats(&phy);
	struct flrc_phy_stats zero = {0};
	uint64_t cps_x100 = 0, dps_x100 = 0, rt_x10 = 0;
	const uint64_t samples = rx.samples, work = rx.work_cyc, drain_cyc = rx.drain_cyc;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	if (!phy_valid) {
		phy_st = &zero;
	}
	if (samples != 0U) {
		/* the framer's cycles (the yield's drains taken out) and the drains', a sample each */
		cps_x100 = work * 100U / samples;
		dps_x100 = drain_cyc * 100U / samples;
		rt_x10 = (cps_x100 + dps_x100) * phy_cfg.fs_hz * 10U / sys_clock_hw_cycles_per_sec();
	}
	shell_print(sh, "stats: running=%u mode=%s rate_hz=%u fs=%u pre=%u ring=%u hot=%u",
		    rx_state == RX_RUNNING, phy_cfg.mode == FLRC_PHY_MODE_GFSK ? "gfsk" : "flrc",
		    U(phy_cfg.rate_hz), U(phy_cfg.fs_hz), U(phy_cfg.pre_bits),
		    U(phy_cfg.ring_samples), U(sizeof(hot_mem)));
	print_d2_stats(sh, phy_valid);
	shell_print(sh,
		    "stats: frames=%u ok=%u crc_bad=%u syncs=%u aborted=%u overrun=%u "
		    "dropped_syms=%u q_drop=%u sync_rejected=%u",
		    U(phy_st->frames), U(rx.ok), U(rx.crc_bad), U(phy_st->syncs),
		    U(phy_st->aborted), U(phy_st->overrun), U(phy_st->dropped_syms), U(rx.q_drop),
		    U(phy_st->sync_rejected));
	shell_print(sh, "stats: gaps=%u lost=%u lapped=%u ring_full=%u fill_max=%u ring_runs=%u "
			"ring_abandoned=%u ring_lost_pairs=%u ring_late_max=%u ring_stalls=%u "
			"ring_ended=%u err=%d",
		    U(rx.gaps), U(rx.lost), U(rx.lapped), U(rx.full), U(rx.fill_max),
		    U(ring_tot.runs), U(ring_tot.abandoned), U(ring_tot.lost_pairs),
		    U(ring_tot.late_max), U(ring_tot.stalls), U(rx.ring_ended), rx.err);
	shell_print(sh, "stats: samples=%u cyc_per_sample_x100=%u drain_cyc_per_sample_x100=%u "
			"rt_pct_x10=%u work_max=%u cfo_hz=%d rssi_cdb=%d",
		    U((uint32_t)samples), U((uint32_t)cps_x100), U((uint32_t)dps_x100),
		    U((uint32_t)rt_x10), U(rx.work_max), (int)rx.cfo_hz, (int)rx.rssi_cdb);
	shell_print(sh, "stats: idle_cyc_per_sample_x100=%u burst_cyc_per_sample_x100=%u burst_samples=%u",
		    U(samples > rx.burst_samples ? (uint32_t)((work - rx.burst_cyc) * 100U / (samples - rx.burst_samples)) : 0U),
		    U(rx.burst_samples != 0U ? (uint32_t)(rx.burst_cyc * 100U / rx.burst_samples) : 0U),
		    U((uint32_t)rx.burst_samples));
	rx_burst_print_stats(sh);
#ifdef CONFIG_ZSDR_FLRC_PIE
	shell_print(sh, "stats: fec_pie=%s selftest_bad=%u", flrc_fec_pie_active() ? "pie" : "c_twin",
		    U(fec_pie_bad));
#endif
	shell_print(sh, "stats: ring_idle_pct_x10=%u",
		    U(ring_tot.elapsed_us == 0U ? 0U : (uint32_t)(ring_tot.idle_cycles * 10U * 100U /
			(ring_tot.elapsed_us * (sys_clock_hw_cycles_per_sec() / 1000000U)))));
	return 0;
}

/*
 * frames [clear]: the queued frames, oldest first, one line each, then a summary.
 *  FRAME n=<seq> len=<bytes> crc=<ok|bad|none> rssi_cdb=<int> cfo_hz=<int> ppm=<int> slot=<u>
 *        serr=<u> chk=<crc32 of the whole payload, 8 hex> data=<first 16 bytes, hex> smask=<hex>
 *  (smask: the sync pattern bits that were wrong, bit i of the pattern's i-th sent bit)
 *  frames: printed=<n> q_drop=<n> dropped=<n> (dropped: since the last frames)
 */
static int cmd_frames(const struct shell *sh, size_t argc, char **argv)
{
	static const char *const crc_name[] = {"bad", "ok", "none"};
	struct rx_frame rec;
	uint32_t printed = 0;

	if (argc > 1 && strcmp(argv[1], "clear") == 0) {
		k_msgq_purge(&frame_q);
		shell_print(sh, "frames: cleared");
		return 0;
	}
	while (k_msgq_get(&frame_q, &rec, K_NO_WAIT) == 0) {
		char hex[2U * FRAME_HEAD + 1U];

		(void)bin2hex(rec.head, MIN((size_t)rec.len, (size_t)FRAME_HEAD), hex, sizeof(hex));
		shell_print(sh,
			    "FRAME n=%u len=%u crc=%s rssi_cdb=%d cfo_hz=%d ppm=%d slot=%u "
			    "serr=%u chk=%08x data=%s smask=%llx",
			    U(rec.n), U(rec.len), crc_name[rec.crc], (int)rec.rssi_cdb,
			    (int)rec.cfo_hz, (int)rec.ppm, U(rec.slot), U(rec.serr), U(rec.chk),
			    hex, (unsigned long long)rec.smask);
		printed++;
	}
	shell_print(sh, "frames: printed=%u q_drop=%u dropped=%u", U(printed), U(rx.q_drop),
		    U(rx.q_drop - rx.q_drop_read));
	rx.q_drop_read = rx.q_drop;
	return 0;
}

/* last: the whole payload of the newest frame, `LAST n=<seq> len=<bytes> data=<hex>` (n=none before
 * any). */
static int cmd_last(const struct shell *sh, size_t argc, char **argv)
{
	static char hex[2U * FLRC_PHY_MAX_PAYLOAD + 1U];
	uint8_t copy[FLRC_PHY_MAX_PAYLOAD];
	uint32_t seq;
	uint8_t len;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	K_SPINLOCK(&last_frame.lock) {
		seq = last_frame.n;
		len = last_frame.len;
		memcpy(copy, last_frame.data, len);
	}
	if (rx.seq == 0U) {
		shell_print(sh, "LAST n=none len=0 data=");
		return 0;
	}
	(void)bin2hex(copy, len, hex, sizeof(hex));
	shell_print(sh, "LAST n=%u len=%u data=%s", U(seq), U(len), hex);
	return 0;
}

/*
 * trace [on|off|clear|<n>]: the last n events (default 32), oldest first.
 *  trace: i=<index> ev=<FRAME|GAP|FULL|FLUSH|BURST|FPOS|SYNC> pos=<stage sample> a=<int> b=<int>
 * FRAME: pos the sync word's end, a = len | crc << 16 (0 bad, 1 ok, 2 none), b the carrier
 * offset; GAP: a samples lost; FULL: a samples the PHY's ring had no room for; FLUSH: the receiver
 * started over after a gap (b=1: the burst path went on or off);
 * FPOS: a frame's place in the stage's time base (the one of FLUSH and GAP), pos the sync word's
 * end, a the samples the framer had been fed past the frame's end when it came out, b the frame's
 * length in samples (sync end to frame end). SYNC: a and b the low and high word of the frame's
 * sync error mask.
 */
static int cmd_trace(const struct shell *sh, size_t argc, char **argv)
{
	static const char *const ev_name[] = {"?",     "FRAME", "GAP",  "FULL",
					      "FLUSH", "BURST", "FPOS", "SYNC"};
	struct trace_buf *trc = &trace_buf[0];
	uint32_t count = 32, written = trc->wr, first;

	if (argc > 1) {
		if (strcmp(argv[1], "on") == 0 || strcmp(argv[1], "off") == 0) {
			trc->on = argv[1][1] == 'n';
			shell_print(sh, "trace: %s", trc->on ? "on" : "off");
			return 0;
		}
		if (strcmp(argv[1], "clear") == 0) {
			trc->wr = 0;
			shell_print(sh, "trace: cleared");
			return 0;
		}
		if (app_shell_u32(sh, argv[1], TRACE_N, &count) != 0) {
			return -EINVAL;
		}
	}
	count = MIN(count, MIN(written, TRACE_N));
	first = written - count;
	for (uint32_t idx = first; idx < written; idx++) {
		const struct trace_rec *rec = &trc->rec[idx % TRACE_N];

		shell_print(sh, "trace: i=%u ev=%s pos=%llu a=%d b=%d", U(idx),
			    ev_name[rec->ev < ARRAY_SIZE(ev_name) ? rec->ev : 0U],
			    (unsigned long long)rec->pos, (int)rec->a, (int)rec->b);
	}
	shell_print(sh, "trace: written=%u on=%u", U(written), trc->on);
	return 0;
}

static const struct shell_static_entry rx_entries[] = {
	SHELL_CMD_ARG(start, NULL,
		      "flrc <kb/s> <bt|auto> | gfsk <kb/s> <h> <bt|auto> [white] [sync=hex] [nosync] "
		      "[tol=n] [crc=n] [hdr=var|fixed] [len=n] [fs=2|4] [inv=0|1] [trig=dB] [pre=bits]",
		      cmd_start, 4, 13),
	SHELL_CMD(stop, NULL, "Stop the receiver", cmd_stop),
	SHELL_CMD(stats, NULL, "PHY, ring and CPU statistics", cmd_stats),
	SHELL_CMD(fec, NULL, "Viterbi: vector kernel against its C twin, cycles of one frame", cmd_fec),
	SHELL_CMD_ARG(frames, NULL, "[clear]: the queued frames, one line each", cmd_frames, 1, 1),
	SHELL_CMD(last, NULL, "The whole payload of the newest frame", cmd_last),
	SHELL_CMD_ARG(trace, NULL, "[on|off|clear|<n>]: event trace", cmd_trace, 1, 1),
	SHELL_CMD_ARG(gate, NULL,
		      "on|off|show [open_db close_db hang_us preroll_us] | class on|off|log | "
		      "servo on|off|show: the burst gate and its FIFO",
		      rx_burst_cmd, 2, 5),
#ifdef CONFIG_ZSDR_FLRC_PROF
	SHELL_CMD_ARG(prof, NULL, "[reset]: cycles per receiver stage", flrc_rx_prof_cmd, 1, 1),
#endif
	SHELL_SUBCMD_SET_END};

const union shell_cmd_entry flrc_rx_cmds = {.entry = rx_entries};
