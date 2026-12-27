/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The choice of the GPIO synchronizer's clock edge in the start of the 80 MS/s mode (zsdr_diag16.c, w4_find()):
 * which edge gets the next window, when the windows stop, which edge wins. Pure functions of the windows' counts,
 * no hardware, so that a native test can check them.
 *
 * Both edges are tested in turn, the preferred one first (index 0 here). A window is clean (the reference found,
 * every bit right and toggling), dirty (a wrong sample) or lost (reference not found, or the burst failed); a
 * window in which no bit toggled is only counted in taken.
 *
 * Both edges are tested on one phase of PARLIO's clock against the pad clock. Where the PARLIO clock came up in a
 * bad phase, both edges are grossly wrong, and no number of trials helps: when no edge qualifies and an edge showed a
 * wrong sample, the search moves to another phase (ops->phase) with the tallies of both edges new, and repeats. At
 * most W4_PHASES phases in all. A phase that only lost its trials (no dirty trial on either edge: nothing found
 * or the bursts failed) is not a bad phase, so it draws no other, and neither does a phase in which an edge
 * qualified at any point and then lost it to a later trial (the search ends with -1). A bad phase ends, as a rule, after
 * one gross trial of each edge: 2 trials. The whole search is capped at W4_WINDOWS_MAX trials (all phases, extra
 * ones included): a clean trial takes about 10 ms, a dirty or lost one about 60 ms, so the cap is 2.4 s at the
 * most. ops->stopped is asked before each trial, and the search then ends with W4_EDGE_STOPPED.
 */
#ifndef ZSDR_DIAG16_EDGE_H
#define ZSDR_DIAG16_EDGE_H

#include <stdbool.h>
#include <stdint.h>

#define W4_WINDOWS 8U /* tests of one edge at the most (before the last window of the chosen edge) */
#define W4_CLEAN   3U /* clean tests that make an edge */
#define W4_DIRTY   2U /* tests with a wrong sample that make an edge unclean */
#define W4_GROSS   64U /* wrong samples (of 2048) in one test that make an edge unclean at once */
#define W4_PHASES  8U /* phases of the clock one search draws at the most */
#define W4_WINDOWS_MAX 40U /* trials of the whole search, all phases and extra ones, at the most */

/* What w4_edge_search() returns when it did not find an edge, besides -1 (none qualified, or W4_WINDOWS_MAX ran out). */
#define W4_EDGE_STOPPED (-2)

/* What the windows of one edge showed. */
struct w4_edge_tally {
	uint8_t taken, clean, dirty, lost;
	/* A dirty window had W4_GROSS or more wrong samples. */
	bool gross;
	/* Wrong samples of the dirty windows, summed. */
	uint32_t bad;
};

/* A dirty window with this many wrong samples (marginal edges had 1 to 17 of 2048, a bad phase hundreds). */
static inline void w4_edge_add_dirty(struct w4_edge_tally *edge, uint32_t wrong)
{
	edge->dirty++;
	edge->bad += wrong;
	edge->gross = edge->gross || wrong >= W4_GROSS;
}

/* At least W4_CLEAN clean windows, fewer than W4_DIRTY dirty ones, and no gross one. */
static inline bool w4_edge_qualifies(const struct w4_edge_tally *edge)
{
	return edge->clean >= W4_CLEAN && edge->dirty < W4_DIRTY && !edge->gross;
}

/* No more window can make it qualify, or it has had its windows. */
static inline bool w4_edge_settled(const struct w4_edge_tally *edge)
{
	return edge->dirty >= W4_DIRTY || edge->gross || edge->taken >= W4_WINDOWS;
}

/* The decision is plain: one edge has W4_CLEAN clean windows and no dirty one, the other has a dirty one. */
static inline bool w4_edge_plain(const struct w4_edge_tally *first, const struct w4_edge_tally *other)
{
	return (first->clean >= W4_CLEAN && first->dirty == 0U && other->dirty > 0U) ||
	       (other->clean >= W4_CLEAN && other->dirty == 0U && first->dirty > 0U);
}

/*
 * The edge that gets the next window: 0 or 1, or -1 when the search ends. The edge with fewer windows taken is
 * next, the preferred one (0) when they are equal, so the two alternate. An edge that is settled gets none, and the
 * other goes on to its own limit: an edge that only loses its windows does not make the other wait for more, and an
 * edge with one wrong sample goes on to its limit whatever the other shows. It ends when both are settled, or the
 * decision is plain.
 *
 * insist (zsdr_diag16_edge_first()): edge 0 alone gets windows until it qualifies (then the search ends at once) or
 * is settled, whatever the other shows, a plain decision for the other included. Then the other is tested as above.
 */
static inline int w4_edge_next(const struct w4_edge_tally *first, const struct w4_edge_tally *other, bool insist)
{
	if (insist && w4_edge_qualifies(first)) {
		return -1;
	}
	if (insist && !w4_edge_settled(first)) {
		return 0;
	}
	if (w4_edge_plain(first, other)) {
		return -1;
	}
	if (w4_edge_settled(first)) {
		return w4_edge_settled(other) ? -1 : 1;
	}
	if (w4_edge_settled(other)) {
		return 0;
	}
	return other->taken < first->taken ? 1 : 0;
}

/*
 * The edge to take: of those that qualify the one with fewer dirty windows, then fewer wrong samples, then the
 * preferred one (0). With insist, edge 0 if it qualifies at all. -1: none qualifies.
 */
static inline int w4_edge_winner(const struct w4_edge_tally *first, const struct w4_edge_tally *other, bool insist)
{
	if (!w4_edge_qualifies(first)) {
		return w4_edge_qualifies(other) ? 1 : -1;
	}
	if (!w4_edge_qualifies(other) || insist) {
		return 0;
	}
	if (first->dirty != other->dirty) {
		return other->dirty < first->dirty ? 1 : 0;
	}
	return other->bad < first->bad ? 1 : 0;
}

/* What the search needs of the hardware; ctx is the caller's. */
struct w4_edge_ops {
	/*
	 * A window on edge index 0 or 1, counted by the callback into the tally of that edge. true: it was clean and its
	 * pads stay routed; otherwise the callback has released them.
	 */
	bool (*window)(void *ctx, int index);
	/* Release the pads of the window that was clean. */
	void (*release)(void *ctx);
	/* Another phase of the clock (nothing is routed). It may stay on the same one: the search then draws again. */
	void (*phase)(void *ctx);
	/* The caller wants the search to end (checked between windows, before each). */
	bool (*stopped)(void *ctx);
};

/* What w4_edge_search_phase() returns besides an edge or -1: the windows ran out (W4_WINDOWS_MAX). */
#define W4_EDGE_CAPPED (-3)

/* Before the next window: the stop or the cap that ends the search, as the return value, or 0. */
static inline int w4_edge_ended(const struct w4_edge_ops *ops, void *ctx, unsigned int windows)
{
	if (ops->stopped(ctx)) {
		return W4_EDGE_STOPPED;
	}
	return windows >= W4_WINDOWS_MAX ? W4_EDGE_CAPPED : 0;
}

/*
 * The search on one phase: windows until w4_edge_next() ends it, and then, if the winner's last window was not the
 * last one (or not clean), windows of the winner (at most W4_WINDOWS, each counted, the winner chosen again after
 * it) until its clean one is the last: the run uses that window's routing. Returns the winner's index with that
 * window's pads routed, or -1 with nothing routed. The tallies are the callback's, read here.
 *
 * *windows counts the windows of the search (all its phases); before each window the stop and the cap are looked
 * at (w4_edge_ended()), and the return value is then W4_EDGE_STOPPED or W4_EDGE_CAPPED, nothing routed.
 * *qualified is set when an edge qualified in this phase after any window, also if a later one spoilt it.
 * A stop that arrives with the last window of a search that failed gives W4_EDGE_STOPPED too (a found edge stays).
 */
static inline int w4_edge_search_phase(const struct w4_edge_tally *first, const struct w4_edge_tally *other,
				       bool insist, const struct w4_edge_ops *ops, void *ctx,
				       unsigned int *windows, bool *qualified)
{
	bool routed = false;
	int last = -1, next, winner, ended;

	while ((next = w4_edge_next(first, other, insist)) >= 0) {
		if (routed) {
			ops->release(ctx);
			routed = false;
		}
		ended = w4_edge_ended(ops, ctx, *windows);
		if (ended != 0) {
			return ended;
		}
		routed = ops->window(ctx, next);
		(*windows)++;
		last = next;
		*qualified = *qualified || w4_edge_winner(first, other, insist) >= 0;
	}
	for (unsigned int extra = 0U;; extra++) {
		winner = w4_edge_winner(first, other, insist);
		*qualified = *qualified || winner >= 0;
		if (winner >= 0 && routed && last == winner) {
			return winner;
		}
		if (routed) {
			ops->release(ctx);
			routed = false;
		}
		if (winner < 0 || extra >= W4_WINDOWS) {
			/* A stop that came with the last window is a stop, not a failure. */
			return ops->stopped(ctx) ? W4_EDGE_STOPPED : -1;
		}
		ended = w4_edge_ended(ops, ctx, *windows);
		if (ended != 0) {
			return ended;
		}
		routed = ops->window(ctx, winner);
		(*windows)++;
		last = winner;
	}
}

/*
 * The search: w4_edge_search_phase(), and when no edge qualified in it and an edge was unclean (a dirty window),
 * the tallies of both edges are cleared (the new phase starts from nothing), ops->phase() moves the clock, and the
 * search goes again, W4_PHASES phases at the most, W4_WINDOWS_MAX windows in all (no new phase once they are taken,
 * so the tallies stay those of the last phase). An edge that qualified in the
 * phase, at any point, and then lost it to a later window draws no new phase: -1. *phases is the
 * number of phases tried (1 at least). Returns the winner, -1, or W4_EDGE_STOPPED (ops->stopped() was true
 * between two windows). The winner's clean window is the last window of the phase that decided; the tallies are
 * the last phase's.
 */
static inline int w4_edge_search(struct w4_edge_tally *first, struct w4_edge_tally *other, bool insist,
				 const struct w4_edge_ops *ops, void *ctx, unsigned int *phases)
{
	unsigned int windows = 0U;
	bool qualified = false;
	int winner;

	*phases = 1U;
	while ((winner = w4_edge_search_phase(first, other, insist, ops, ctx, &windows, &qualified)) == -1 &&
	       !qualified && *phases < W4_PHASES && windows < W4_WINDOWS_MAX &&
	       (first->dirty > 0U || other->dirty > 0U)) {
		*first = (struct w4_edge_tally){0};
		*other = (struct w4_edge_tally){0};
		ops->phase(ctx);
		(*phases)++;
	}
	return winner == W4_EDGE_CAPPED ? -1 : winner;
}

#endif /* ZSDR_DIAG16_EDGE_H */
