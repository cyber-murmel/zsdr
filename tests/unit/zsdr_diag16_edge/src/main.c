/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The choice of the synchronizer edge (zsdr_diag16_edge.h): which edge gets the next window, when the windows
 * stop, which edge wins, and the search over a scripted fake. A script gives each edge's windows in turn: 'c' clean,
 * 'd' dirty (the wrong samples are in bad[]), 'g' dirty and gross, 'l' lost, 'n' no bit toggled. The fake has a
 * script per phase of the clock and edge; ops->phase() goes to the next one for an 'm' of the moves, stays for an 's'.
 */

#include <string.h>
#include <zephyr/ztest.h>

#include "zsdr_diag16_edge.h"

#define GROSS_WRONG 300U

struct fake {
	struct w4_edge_tally tally[2];
	const char *script[W4_PHASES][2];
	size_t used[W4_PHASES][2];
	uint32_t bad[2];
	const char *moves;
	unsigned int cur, phase_calls, last_phase, phases;
	unsigned int windows, routed, released;
	/* The stop request comes after this many windows (when stops is set). */
	bool stops;
	unsigned int stop_after;
	int last;
	bool last_clean;
};

static bool fake_window(void *ctx, int index)
{
	struct fake *fake = ctx;
	struct w4_edge_tally *edge = &fake->tally[index];
	char kind = fake->script[fake->cur][index][fake->used[fake->cur][index]];

	zassert_not_equal(kind, '\0', "the script of edge %d in phase %u ended", index, fake->cur);
	zassert_equal(fake->routed, 0U, "a window began with the pads routed");
	fake->used[fake->cur][index]++;
	fake->windows++;
	edge->taken++;
	fake->last = index;
	fake->last_phase = fake->cur;
	fake->last_clean = kind == 'c';
	if (kind == 'c') {
		edge->clean++;
		fake->routed = 1U;
		return true;
	}
	if (kind == 'd' || kind == 'g') {
		w4_edge_add_dirty(edge, kind == 'g' ? GROSS_WRONG : fake->bad[index]);
	} else if (kind == 'l') {
		edge->lost++;
	}
	fake->released++;
	return false;
}

static void fake_release(void *ctx)
{
	struct fake *fake = ctx;

	zassert_equal(fake->routed, 1U, "released with nothing routed");
	fake->routed = 0U;
	fake->released++;
}

static void fake_phase(void *ctx)
{
	struct fake *fake = ctx;
	char move = fake->moves[fake->phase_calls];

	zassert_equal(fake->routed, 0U, "a phase began with the pads routed");
	zassert_not_equal(move, '\0', "phase() called %u times, the moves have fewer", fake->phase_calls + 1U);
	zassert_equal(fake->tally[0].taken + fake->tally[1].taken, 0U, "the tallies were not cleared");
	fake->phase_calls++;
	fake->cur += move == 'm' ? 1U : 0U;
}

static bool fake_stopped(void *ctx)
{
	const struct fake *fake = ctx;

	return fake->stops && fake->windows >= fake->stop_after;
}

static const struct w4_edge_ops fake_ops = {
	.window = fake_window, .release = fake_release, .phase = fake_phase, .stopped = fake_stopped};

static int search(struct fake *fake, bool insist)
{
	return w4_edge_search(&fake->tally[0], &fake->tally[1], insist, &fake_ops, fake, &fake->phases);
}

/* The same script of each edge in every phase, and a move to the next after each: one phase decides, or all 8 run. */
static int run(struct fake *fake, const char *script_a, const char *script_b, uint32_t bad_a, uint32_t bad_b,
	       bool insist)
{
	memset(fake, 0, sizeof(*fake));
	for (unsigned int phase = 0; phase < W4_PHASES; phase++) {
		fake->script[phase][0] = script_a;
		fake->script[phase][1] = script_b;
	}
	fake->moves = "mmmmmmm";
	fake->bad[0] = bad_a;
	fake->bad[1] = bad_b;
	return search(fake, insist);
}

/* A fake with empty scripts (the test sets those of the phases it uses) and the moves of its slips. */
static void fake_init(struct fake *fake, const char *moves)
{
	memset(fake, 0, sizeof(*fake));
	for (unsigned int phase = 0; phase < W4_PHASES; phase++) {
		fake->script[phase][0] = "";
		fake->script[phase][1] = "";
	}
	fake->moves = moves;
}

/* A search that succeeded ends on the winner's clean window, routed; every other window was released once. */
static void check_success(const struct fake *fake, int winner)
{
	zassert_equal(fake->last, winner);
	zassert_true(fake->last_clean);
	zassert_equal(fake->last_phase, fake->cur, "the winner's clean window is of the phase that decided");
	zassert_equal(fake->routed, 1U);
	zassert_equal(fake->released, fake->windows - 1U, "each other window released exactly once");
}

static void check_failure(const struct fake *fake)
{
	zassert_equal(fake->routed, 0U, "nothing stays routed");
	zassert_equal(fake->released, fake->windows);
}

ZTEST(diag16_edge, test_marginal_in_first_window)
{
	struct fake fake;

	/* The preferred edge is dirty at once, the other clean: it ends when the other has 3 clean windows. */
	zassert_equal(run(&fake, "dcccccccc", "cccccccc", 5U, 0U, false), 1);
	zassert_equal(fake.tally[1].clean, W4_CLEAN);
	zassert_equal(fake.tally[0].taken, 3U);
	zassert_equal(fake.windows, 6U);
	check_success(&fake, 1);
}

ZTEST(diag16_edge, test_marginal_only_in_eighth)
{
	struct fake fake;

	/* The windows go on to the limit: the dirty window of edge 1 comes last. Edge 0 wins, and its last window was
	 * not the last one: one more of it. */
	zassert_equal(run(&fake, "cccccccccc", "ccccccc" "d", 0U, 3U, false), 0);
	zassert_equal(fake.tally[1].dirty, 1U);
	zassert_equal(fake.tally[0].taken, W4_WINDOWS + 1U, "the last of the 8 windows of edge 1 came after edge 0's");
	check_success(&fake, 0);
}

ZTEST(diag16_edge, test_preferred_is_the_marginal_one)
{
	struct fake fake;

	zassert_equal(run(&fake, "ccccccdc", "cccccccccc", 3U, 0U, false), 1);
	check_success(&fake, 1);
}

ZTEST(diag16_edge, test_both_clean)
{
	struct fake fake;

	zassert_equal(run(&fake, "cccccccccc", "cccccccccc", 0U, 0U, false), 0);
	zassert_equal(fake.tally[0].taken, W4_WINDOWS + 1U, "8 and the extra one");
	zassert_equal(fake.tally[1].taken, W4_WINDOWS);
	zassert_equal(fake.windows, 2U * W4_WINDOWS + 1U, "the last window was the other's: one more of the winner");
	check_success(&fake, 0);
}

ZTEST(diag16_edge, test_both_dirty)
{
	struct fake fake;

	/* Marginal (not gross) on both: every phase is tried, each with W4_DIRTY windows of each edge. */
	zassert_equal(run(&fake, "dddd", "dddd", 4U, 9U, false), -1);
	zassert_equal(fake.tally[0].dirty, W4_DIRTY);
	zassert_equal(fake.tally[1].dirty, W4_DIRTY);
	zassert_equal(fake.phases, W4_PHASES);
	zassert_equal(fake.windows, W4_PHASES * 2U * W4_DIRTY);
	check_failure(&fake);
}

ZTEST(diag16_edge, test_one_edge_lost_only)
{
	struct fake fake;

	/* The preferred edge only loses its windows: the good one is not asked for more than its own limit. */
	zassert_equal(run(&fake, "llllllll", "cccccccc", 0U, 0U, false), 1);
	zassert_equal(fake.tally[0].taken, W4_WINDOWS);
	zassert_equal(fake.tally[1].taken, W4_WINDOWS);
	check_success(&fake, 1);
	zassert_equal(run(&fake, "cccccccccc", "llllllll", 0U, 0U, false), 0);
	zassert_equal(fake.windows, 2U * W4_WINDOWS + 1U);
	check_success(&fake, 0);
}

ZTEST(diag16_edge, test_all_lost)
{
	struct fake fake;

	zassert_equal(run(&fake, "llllllll", "llllllll", 0U, 0U, false), -1);
	zassert_equal(fake.windows, 2U * W4_WINDOWS);
	check_failure(&fake);
}

ZTEST(diag16_edge, test_one_dirty_each)
{
	struct w4_edge_tally first = {.taken = 8, .clean = 7, .dirty = 1, .bad = 7};
	struct w4_edge_tally other = {.taken = 8, .clean = 7, .dirty = 1, .bad = 2};

	/* Both qualify with one dirty window each: the one with fewer wrong samples wins, whichever is preferred. */
	zassert_equal(w4_edge_next(&first, &other, false), -1);
	zassert_equal(w4_edge_winner(&first, &other, false), 1);
	zassert_equal(w4_edge_winner(&other, &first, false), 0);
	/* The same count: the preferred edge. */
	other.bad = 7;
	zassert_equal(w4_edge_winner(&first, &other, false), 0);
	zassert_equal(w4_edge_winner(&other, &first, false), 0);
}

ZTEST(diag16_edge, test_fewer_dirty_before_fewer_wrong)
{
	struct w4_edge_tally first = {.taken = 8, .clean = 6, .dirty = 1, .bad = 1};
	struct w4_edge_tally other = {.taken = 8, .clean = 8, .dirty = 0, .bad = 0};

	zassert_equal(w4_edge_winner(&first, &other, false), 1);
	other = (struct w4_edge_tally){.taken = 8, .clean = 6, .dirty = 1, .bad = 0};
	first.dirty = 0;
	first.bad = 100;
	zassert_equal(w4_edge_winner(&first, &other, false), 0, "fewer dirty windows count before wrong samples");
}

ZTEST(diag16_edge, test_plain_decision_stops_early)
{
	struct fake fake;

	/* Edge 0 clean so far, edge 1 has a dirty window: the search ends when edge 0 has 3 clean ones. */
	zassert_equal(run(&fake, "cccccccc", "dcccccccc", 0U, 5U, false), 0);
	zassert_equal(fake.tally[0].clean, W4_CLEAN);
	zassert_equal(fake.windows, 2U * W4_CLEAN - 1U);
	check_success(&fake, 0);
}

ZTEST(diag16_edge, test_one_dirty_goes_on_when_the_other_is_unclean)
{
	struct fake fake;

	/* The preferred edge has a dirty first window, the other is unclean: no early end, 8 windows of edge 0. */
	zassert_equal(run(&fake, "dcccccccc", "dd", 4U, 9U, false), 0);
	zassert_equal(fake.tally[0].taken, W4_WINDOWS);
	zassert_equal(fake.tally[0].dirty, 1U);
	check_success(&fake, 0);
	/* A second dirty window of it later: none qualifies. */
	zassert_equal(run(&fake, "dccccccdc", "dd", 4U, 9U, false), -1);
	zassert_equal(fake.tally[0].dirty, W4_DIRTY);
	zassert_equal(fake.phases, 1U, "edge 0 qualified before its last window: no new phase");
	zassert_equal(fake.phase_calls, 0U);
	check_failure(&fake);
}

ZTEST(diag16_edge, test_edge_that_qualified_in_the_main_loop_draws_no_phase)
{
	struct fake fake;

	/* Edge 0 qualifies after its 7th window, and its 8th (the last of the main loop) is dirty: it had qualified. */
	zassert_equal(run(&fake, "dccccccd", "dd", 4U, 9U, false), -1);
	zassert_equal(fake.phases, 1U);
	zassert_equal(fake.phase_calls, 0U);
	check_failure(&fake);
}

ZTEST(diag16_edge, test_extra_window_is_dirty_and_the_choice_is_made_again)
{
	struct fake fake;

	/* Both edges to the limit; edge 0 wins with its 8 clean ones, but edge 1's window was the last: an extra window
	 * of edge 0 is dirty (1 dirty, 3 wrong samples) and edge 1 (clean) now wins, with an extra window of its own. */
	zassert_equal(run(&fake, "ccccccccdc", "cccccccccc", 3U, 0U, false), 1);
	zassert_equal(fake.tally[0].dirty, 1U);
	zassert_equal(fake.tally[1].taken, W4_WINDOWS + 1U);
	check_success(&fake, 1);
}

ZTEST(diag16_edge, test_extra_windows_are_bounded)
{
	struct fake fake;

	/* Edge 0 wins, but its window was not the last one and every extra window of it is lost: after W4_WINDOWS of
	 * them, -1 with nothing routed. */
	zassert_equal(run(&fake, "ccccccccllllllllll", "cccccccc", 0U, 0U, false), -1);
	zassert_equal(fake.windows, 2U * W4_WINDOWS + W4_WINDOWS);
	zassert_equal(fake.tally[0].lost, W4_WINDOWS);
	check_failure(&fake);
	/* The same with windows in which no bit toggled. */
	zassert_equal(run(&fake, "ccccccccnnnnnnnnnn", "cccccccc", 0U, 0U, false), -1);
	zassert_equal(fake.windows, 2U * W4_WINDOWS + W4_WINDOWS);
	check_failure(&fake);
	/* A lost extra window is repeated within the bound and a clean one ends it. */
	zassert_equal(run(&fake, "ccccccccllc", "cccccccc", 0U, 0U, false), 0);
	zassert_equal(fake.windows, 2U * W4_WINDOWS + 3U);
	check_success(&fake, 0);
}

ZTEST(diag16_edge, test_no_toggling_windows_are_counted_only)
{
	struct fake fake;

	zassert_equal(run(&fake, "nncccccccc", "cccccccc", 0U, 0U, false), 0);
	zassert_equal(fake.tally[0].taken, W4_WINDOWS + 1U);
	zassert_equal(fake.tally[0].lost, 0U);
	zassert_equal(fake.tally[0].dirty, 0U);
	check_success(&fake, 0);
	/* An edge whose windows never toggle does not qualify, and does not hold the other beyond its limit. */
	zassert_equal(run(&fake, "nnnnnnnn", "cccccccc", 0U, 0U, false), 1);
	zassert_equal(fake.tally[0].taken, W4_WINDOWS);
	check_success(&fake, 1);
}

ZTEST(diag16_edge, test_insist_takes_the_edge_when_it_qualifies)
{
	struct fake fake;

	/* Edge 0 has 3 clean windows and 1 dirty one while edge 1 is clean throughout: the insisted edge is taken at
	 * once with its third clean window; edge 1 got no window at all. */
	zassert_equal(run(&fake, "dccc", "cccccccc", 4U, 0U, true), 0);
	zassert_equal(fake.tally[1].taken, 0U);
	zassert_equal(fake.windows, 4U);
	check_success(&fake, 0);
	/* Not insisted, the same windows go to the other edge. */
	zassert_equal(run(&fake, "dccccccc", "cccccccc", 4U, 0U, false), 1);
}

ZTEST(diag16_edge, test_insist_plain_decision_does_not_cut_it_short)
{
	struct fake fake;

	/* Edge 1 would be plain (3 clean) against edge 0's dirty window, but the insisted edge has its windows. */
	zassert_equal(run(&fake, "dcccc", "cccccccc", 4U, 0U, true), 0);
	zassert_equal(fake.tally[1].taken, 0U);
	zassert_equal(fake.tally[0].dirty, 1U);
	check_success(&fake, 0);
}

ZTEST(diag16_edge, test_insist_edge_unclean_falls_to_the_other)
{
	struct fake fake;

	zassert_equal(run(&fake, "dcdcc", "cccccccc", 4U, 0U, true), 1);
	zassert_equal(fake.tally[0].dirty, W4_DIRTY);
	zassert_equal(fake.tally[1].clean, W4_CLEAN);
	check_success(&fake, 1);
	/* Its windows all lost: the limit, then the other edge. */
	zassert_equal(run(&fake, "llllllll", "cccccccc", 0U, 0U, true), 1);
	zassert_equal(fake.tally[0].taken, W4_WINDOWS);
	check_success(&fake, 1);
	/* Both unusable: none. */
	zassert_equal(run(&fake, "dd", "dd", 1U, 1U, true), -1);
	check_failure(&fake);
}

ZTEST(diag16_edge, test_insist_wins_over_fewer_dirty_of_the_other)
{
	struct w4_edge_tally first = {.taken = 8, .clean = 7, .dirty = 1, .bad = 9};
	struct w4_edge_tally other = {.taken = 8, .clean = 8, .dirty = 0, .bad = 0};

	zassert_equal(w4_edge_winner(&first, &other, true), 0);
	zassert_equal(w4_edge_winner(&first, &other, false), 1);
}

ZTEST(diag16_edge, test_alternates_from_preferred)
{
	struct w4_edge_tally first = {0}, other = {0};

	zassert_equal(w4_edge_next(&first, &other, false), 0);
	first.taken = 1;
	zassert_equal(w4_edge_next(&first, &other, false), 1);
	other.taken = 1;
	zassert_equal(w4_edge_next(&first, &other, false), 0);
}

ZTEST(diag16_edge, test_gross_boot_then_good_phase)
{
	struct fake fake;

	/* Phase 0: both edges gross, a window each. Phase 1: edge 0 gross, edge 1 clean: edge 1 wins on its third. */
	fake_init(&fake, "m");
	fake.script[0][0] = "gcccccccc";
	fake.script[0][1] = "gcccccccc";
	fake.script[1][0] = "gcccccccc";
	fake.script[1][1] = "cccccccc";
	zassert_equal(search(&fake, false), 1);
	zassert_equal(fake.phases, 2U);
	zassert_equal(fake.phase_calls, 1U);
	zassert_equal(fake.windows, 2U + 1U + W4_CLEAN, "2 gross windows, then 1 gross and 3 clean");
	zassert_equal(fake.tally[1].clean, W4_CLEAN);
	check_success(&fake, 1);
	zassert_equal(fake.cur, 1U);
}

ZTEST(diag16_edge, test_gross_window_settles_its_edge_at_once)
{
	struct w4_edge_tally edge = {0}, clean = {.taken = 3, .clean = 3};

	w4_edge_add_dirty(&edge, W4_GROSS);
	edge.taken = 1;
	zassert_true(edge.gross);
	zassert_true(w4_edge_settled(&edge));
	/* Not even 8 clean windows after it make the edge. */
	edge.clean = 8;
	edge.taken = 9;
	zassert_false(w4_edge_qualifies(&edge));
	/* The other edge goes on alone to its own end; the plain decision does too. */
	edge = (struct w4_edge_tally){.taken = 1};
	w4_edge_add_dirty(&edge, GROSS_WRONG);
	zassert_equal(w4_edge_next(&edge, &(struct w4_edge_tally){.taken = 1}, false), 1);
	zassert_equal(w4_edge_next(&edge, &clean, false), -1, "plain: the other has 3 clean, this a dirty one");
}

ZTEST(diag16_edge, test_marginal_window_does_not_settle_its_edge)
{
	struct w4_edge_tally edge = {.taken = 1};

	w4_edge_add_dirty(&edge, W4_GROSS - 1U);
	zassert_false(edge.gross);
	zassert_false(w4_edge_settled(&edge));
	edge.clean = W4_CLEAN;
	zassert_true(w4_edge_qualifies(&edge));
	/* Marginal ones add up to a second dirty window, not to a gross one. */
	w4_edge_add_dirty(&edge, W4_GROSS - 1U);
	zassert_false(edge.gross);
	zassert_true(w4_edge_settled(&edge));
}

ZTEST(diag16_edge, test_gross_costs_two_windows)
{
	struct fake fake;

	fake_init(&fake, "m");
	fake.script[0][0] = "gggg";
	fake.script[0][1] = "gggg";
	fake.script[1][0] = "cccccccc";
	fake.script[1][1] = "gggg";
	zassert_equal(search(&fake, false), 0);
	zassert_equal(fake.windows, 2U + W4_CLEAN + 1U, "a bad phase: 2 windows; then edge 1's gross one and 3 clean");
	zassert_equal(fake.phases, 2U);
	check_success(&fake, 0);
}

ZTEST(diag16_edge, test_phase_limit)
{
	struct fake fake;

	/* Every phase is bad: W4_PHASES of them, W4_PHASES - 1 moves, 2 windows each, then -1. */
	fake_init(&fake, "mmmmmmm");
	for (unsigned int phase = 0; phase < W4_PHASES; phase++) {
		fake.script[phase][0] = "gg";
		fake.script[phase][1] = "gg";
	}
	zassert_equal(search(&fake, false), -1);
	zassert_equal(fake.phases, W4_PHASES);
	zassert_equal(fake.phase_calls, W4_PHASES - 1U);
	zassert_equal(fake.windows, 2U * W4_PHASES);
	check_failure(&fake);
	zassert_equal(fake.tally[0].taken, 1U, "the tallies are the last phase's");
}

ZTEST(diag16_edge, test_lost_windows_draw_no_phase)
{
	struct fake fake;

	/* Nothing found, or no bit toggling: not a bad phase. */
	zassert_equal(run(&fake, "llllllll", "llllllll", 0U, 0U, false), -1);
	zassert_equal(fake.phases, 1U);
	zassert_equal(fake.phase_calls, 0U);
	zassert_equal(run(&fake, "nnnnnnnn", "llllllll", 0U, 0U, false), -1);
	zassert_equal(fake.phase_calls, 0U);
	/* One edge clean in a few windows and lost in the rest: still no dirty window, no phase. */
	zassert_equal(run(&fake, "ccllllll", "lllllllll", 0U, 0U, false), -1);
	zassert_equal(fake.phase_calls, 0U);
	/* A dirty window on either edge makes a bad phase of it. */
	zassert_equal(run(&fake, "llllllll", "dlllllll", 0U, 3U, false), -1);
	zassert_true(fake.phases > 1U, "a dirty window draws another phase");
}

ZTEST(diag16_edge, test_windows_are_capped)
{
	struct fake fake;

	/* One dirty trial on edge 1 and the rest lost: every phase takes 16 windows, the cap ends the search. */
	zassert_equal(run(&fake, "llllllll", "dlllllll", 0U, 3U, false), -1);
	zassert_equal(fake.windows, W4_WINDOWS_MAX);
	zassert_true(fake.phases < W4_PHASES, "the cap, not the phase limit, ended it");
	check_failure(&fake);
}

/* Three bad phases of 10, 10 and (e0 'dd', e1 'dd') 4 or 3 windows, then a phase of 17: e0 clean, e1 all lost. */
static void cap_fake(struct fake *fake, const char *third_a, const char *third_b)
{
	fake_init(fake, "mmm");
	fake->script[0][0] = "llllllll";
	fake->script[0][1] = "dd";
	fake->script[1][0] = "llllllll";
	fake->script[1][1] = "dd";
	fake->script[2][0] = third_a;
	fake->script[2][1] = third_b;
	fake->script[3][0] = "cccccccccc";
	fake->script[3][1] = "llllllll";
	fake->bad[1] = 3U;
	fake->bad[0] = 3U;
}

ZTEST(diag16_edge, test_cap_does_not_cut_a_clean_last_window)
{
	struct fake fake;

	/* 10 + 10 + 3 windows of bad phases, then 17 (8 + 8 and the extra one of edge 0): the 40th window is the
	 * last one the cap allows, and it is the winner's clean one. */
	cap_fake(&fake, "dd", "g");
	zassert_equal(search(&fake, false), 0);
	zassert_equal(fake.windows, W4_WINDOWS_MAX);
	zassert_equal(fake.phases, 4U);
	check_success(&fake, 0);
}

ZTEST(diag16_edge, test_cap_while_an_edge_qualifies_fails)
{
	struct fake fake;

	/* One more window in the bad phases: edge 0 qualifies in the fourth, its extra window would be the 41st. */
	cap_fake(&fake, "dd", "dd");
	zassert_equal(search(&fake, false), -1);
	zassert_equal(fake.windows, W4_WINDOWS_MAX);
	zassert_equal(fake.phases, 4U);
	check_failure(&fake);
}

ZTEST(diag16_edge, test_stop_in_the_last_window_of_a_failing_search)
{
	struct fake fake;

	/* Nothing found in 16 windows, and the stop comes with the last: stopped, not failed. */
	fake_init(&fake, "m");
	fake.script[0][0] = "llllllll";
	fake.script[0][1] = "llllllll";
	fake.stops = true;
	fake.stop_after = 2U * W4_WINDOWS;
	zassert_equal(search(&fake, false), W4_EDGE_STOPPED);
	zassert_equal(fake.windows, 2U * W4_WINDOWS);
	check_failure(&fake);
}

ZTEST(diag16_edge, test_stop_in_the_last_window_does_not_undo_a_found_edge)
{
	struct fake fake;

	/* Edge 0 is plainly the winner on its clean window, and the stop comes with that window: it stays found. */
	fake_init(&fake, "m");
	fake.script[0][0] = "ccc";
	fake.script[0][1] = "dd";
	fake.bad[1] = 3U;
	fake.stops = true;
	fake.stop_after = 5U;
	zassert_equal(search(&fake, false), 0);
	zassert_equal(fake.windows, 5U);
	check_success(&fake, 0);
}

ZTEST(diag16_edge, test_stop_between_windows)
{
	struct fake fake;

	fake_init(&fake, "m");
	fake.script[0][0] = "cccccccccc";
	fake.script[0][1] = "cccccccccc";
	fake.stops = true;
	fake.stop_after = 3U;
	zassert_equal(search(&fake, false), W4_EDGE_STOPPED);
	zassert_equal(fake.windows, 3U);
	zassert_equal(fake.phase_calls, 0U);
	zassert_equal(fake.routed, 0U, "the clean window's pads are released");
	zassert_equal(fake.released, fake.windows);
}

ZTEST(diag16_edge, test_stop_before_the_first_window)
{
	struct fake fake;

	fake_init(&fake, "m");
	fake.stops = true;
	zassert_equal(search(&fake, false), W4_EDGE_STOPPED);
	zassert_equal(fake.windows, 0U);
}

ZTEST(diag16_edge, test_stop_in_the_extra_windows)
{
	struct fake fake;

	/* Edge 0 wins on a tie, the last of the 16 windows is edge 1's: the extra window of edge 0 does not come. */
	fake_init(&fake, "m");
	fake.script[0][0] = "cccccccccc";
	fake.script[0][1] = "cccccccccc";
	fake.stops = true;
	fake.stop_after = 2U * W4_WINDOWS;
	zassert_equal(search(&fake, false), W4_EDGE_STOPPED);
	zassert_equal(fake.windows, 2U * W4_WINDOWS);
	check_failure(&fake);
}

ZTEST(diag16_edge, test_edge_that_qualified_draws_no_phase_when_its_extras_are_dirty)
{
	struct fake fake;

	/* Edge 0 clean in all 8 windows, edge 1 clean in 2 (does not qualify) and lost in the rest: edge 0 wins on
	 * edge 1's last window, and its two extra windows are dirty. A new phase would say nothing about what
	 * qualified here: -1, as before the phases. */
	fake_init(&fake, "m");
	fake.script[0][0] = "ccccccccdd";
	fake.script[0][1] = "cclllllll";
	zassert_equal(search(&fake, false), -1);
	zassert_equal(fake.phases, 1U);
	zassert_equal(fake.phase_calls, 0U);
	zassert_equal(fake.windows, 2U * W4_WINDOWS + 2U);
	check_failure(&fake);
}

ZTEST(diag16_edge, test_tallies_do_not_leak_into_the_next_phase)
{
	struct fake fake;

	/* Phase 0: both edges dirty twice (and edge 0 had a clean window). Phase 1: both clean throughout. */
	fake_init(&fake, "m");
	fake.bad[0] = 5U;
	fake.bad[1] = 7U;
	fake.script[0][0] = "cdd";
	fake.script[0][1] = "dd";
	fake.script[1][0] = "cccccccccc";
	fake.script[1][1] = "cccccccccc";
	zassert_equal(search(&fake, false), 0);
	zassert_equal(fake.phases, 2U);
	zassert_equal(fake.tally[0].dirty, 0U);
	zassert_equal(fake.tally[0].bad, 0U);
	zassert_equal(fake.tally[1].dirty, 0U);
	zassert_equal(fake.tally[0].taken, W4_WINDOWS + 1U, "only the windows of phase 1");
	zassert_equal(fake.tally[1].taken, W4_WINDOWS);
	zassert_equal(fake.tally[0].clean, W4_WINDOWS + 1U);
	check_success(&fake, 0);
}

ZTEST(diag16_edge, test_winner_is_the_last_window_of_the_deciding_phase)
{
	struct fake fake;

	/* Phase 1 ends on the other edge's window: one more of the winner, in phase 1, routed at the end. */
	fake_init(&fake, "m");
	fake.script[0][0] = "gg";
	fake.script[0][1] = "gg";
	fake.script[1][0] = "cccccccccc";
	fake.script[1][1] = "cccccccccc";
	zassert_equal(search(&fake, false), 0);
	zassert_equal(fake.last_phase, 1U);
	zassert_equal(fake.windows, 2U + 2U * W4_WINDOWS + 1U);
	check_success(&fake, 0);
}

ZTEST(diag16_edge, test_insist_across_phases)
{
	struct fake fake;

	/* Phase 0: both gross. Phase 1: the insisted edge 0 is clean, and alone gets windows until it qualifies. */
	fake_init(&fake, "m");
	fake.script[0][0] = "gg";
	fake.script[0][1] = "gg";
	fake.script[1][0] = "cccccccc";
	fake.script[1][1] = "cccccccc";
	zassert_equal(search(&fake, true), 0);
	zassert_equal(fake.phases, 2U);
	zassert_equal(fake.tally[0].clean, W4_CLEAN);
	zassert_equal(fake.tally[1].taken, 0U, "edge 1 got no window in the phase that decided");
	zassert_equal(fake.windows, 2U + W4_CLEAN);
	check_success(&fake, 0);
	/* The insisted edge gross on every phase it is tried: the other, clean in phase 1, is taken there. */
	fake_init(&fake, "m");
	fake.script[0][0] = "gg";
	fake.script[0][1] = "gg";
	fake.script[1][0] = "gg";
	fake.script[1][1] = "cccccccc";
	zassert_equal(search(&fake, true), 1);
	zassert_equal(fake.phases, 2U);
	check_success(&fake, 1);
}

ZTEST(diag16_edge, test_gross_boot_with_a_slip_that_does_not_move)
{
	struct fake fake;

	/* Phase A (both edges gross) stays after the first slip, as an even number of them would, and the second
	 * moves to phase B (edge 0 gross, edge 1 clean). Three phases are drawn, edge 1 wins in the last. */
	fake_init(&fake, "sm");
	fake.script[0][0] = "gggg";
	fake.script[0][1] = "gggg";
	fake.script[1][0] = "gcccccccc";
	fake.script[1][1] = "cccccccc";
	zassert_equal(search(&fake, false), 1);
	zassert_equal(fake.phases, 3U);
	zassert_equal(fake.phase_calls, 2U);
	zassert_equal(fake.last_phase, 1U);
	zassert_equal(fake.windows, 2U + 2U + 1U + W4_CLEAN);
	check_success(&fake, 1);
	/* Slips that never move: the phase limit ends it. */
	fake_init(&fake, "sssssss");
	fake.script[0][0] = "gggggggggggggggg";
	fake.script[0][1] = "gggggggggggggggg";
	zassert_equal(search(&fake, false), -1);
	zassert_equal(fake.phases, W4_PHASES);
	check_failure(&fake);
}

ZTEST_SUITE(diag16_edge, NULL, NULL, NULL, NULL, NULL);
