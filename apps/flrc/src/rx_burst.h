/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The live receiver's burst path: a signal gate scans every sample of the stage, copies the spans
 * it opens (pre-roll and hang included) into a FIFO in PSRAM, and the framer decodes from there in
 * its own time. Everything runs in the PHY thread; the shell only sets requests. See rx.c.
 */

#ifndef FLRC_RX_BURST_H_
#define FLRC_RX_BURST_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/shell/shell.h>

#include <zsdr/flrc_phy.h>
#include <zsdr/zsdr_ring_stage.h>

/** A piece of one span in the FIFO, as the framer reads it. */
struct rx_burst_view {
	const uint32_t *words;
	uint32_t count;
	/** Stage position of the first word (the rx.produced time base). */
	uint64_t base;
	/** The piece ends the span: flush the framer after it. */
	bool last;
};

/** What a scan found at a hole in the stream. */
struct rx_burst_gap {
	bool hit;
	bool lapped;
	uint32_t lost;
};

/** The burst path's counters (the `stats:` line of `sflrc rx stats`) and its state, for the tests. */
struct rx_burst_stats {
	uint32_t fill_max, overruns, spans_taken, hole_drops, stop_drops, trail_skips;
	uint32_t queued;      /* spans waiting for the framer */
	uint32_t fifo_used;   /* words in the FIFO */
	uint32_t lag_samples; /* the trailing reader's distance behind the scan */
};

/** The receiver starts: remember its configuration and the stage reader, clear the statistics. */
void rx_burst_attach(const struct flrc_phy_cfg *cfg, struct zsdr_stage_reader *reader);

/**
 * Apply a request of the shell (on, off, new settings). @p stage_pos is the stage position of the
 * reader when the burst path is not active. @return true when the path restarted or changed:
 * the framer must be flushed and starts over at the stage position of the scan.
 */
bool rx_burst_poll(uint64_t stage_pos);

/** The receiver stops: the spans still queued are discarded and counted in the statistics. */
void rx_burst_stop(void);

bool rx_burst_active(void);

/** The stage position of the next sample the scan reads. */
uint64_t rx_burst_stage_pos(void);

/** Scan at most @p max samples of the stage. @return how many; a hole is reported in @p gap. */
uint32_t rx_burst_scan(uint32_t max, struct rx_burst_gap *gap);

void rx_burst_get_stats(struct rx_burst_stats *out);

/** The next piece of the oldest span, at most @p max words; false when the FIFO is empty. */
bool rx_burst_peek(struct rx_burst_view *view, uint32_t max);
void rx_burst_consume(uint32_t count);

/** `sflrc rx gate ...` */
int rx_burst_cmd(const struct shell *sh, size_t argc, char **argv);

/** The `stats:` lines of the burst path. */
void rx_burst_print_stats(const struct shell *sh);

#endif /* FLRC_RX_BURST_H_ */
