/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The receive mode's decisions (rx_policy.h): wait for the sender or drop a node, and the cells' side of a wait
 * (vrt_cells_try()).
 */

#include <errno.h>

#include <zephyr/ztest.h>

#include "rx_policy.h"
#include "vrt_cells.h"

#define RING   16U
#define MARGIN VRT_HOLD_MARGIN_NODES

ZTEST_SUITE(rx_policy, NULL, NULL, NULL, NULL, NULL);

ZTEST(rx_policy, test_room_means_push_at_any_lag)
{
	zassert_equal(vrt_hold_decide(true, 0U, RING, MARGIN), VRT_HOLD_PUSH);
	zassert_equal(vrt_hold_decide(true, RING, RING, MARGIN), VRT_HOLD_PUSH);
}

ZTEST(rx_policy, test_no_room_waits_up_to_the_margin)
{
	/* the ring skips at lag RING - 1: the last lag that waits leaves MARGIN nodes below it */
	zassert_equal(vrt_hold_decide(false, 1U, RING, MARGIN), VRT_HOLD_WAIT);
	zassert_equal(vrt_hold_decide(false, RING - 2U - MARGIN, RING, MARGIN), VRT_HOLD_WAIT);
	zassert_equal(vrt_hold_decide(false, RING - 1U - MARGIN, RING, MARGIN), VRT_HOLD_DROP);
	zassert_equal(vrt_hold_decide(false, RING - 1U, RING, MARGIN), VRT_HOLD_DROP);
	zassert_equal(vrt_hold_decide(false, RING, RING, MARGIN), VRT_HOLD_DROP);
}

ZTEST(rx_policy, test_a_ring_too_small_for_the_margin_never_waits)
{
	zassert_equal(vrt_hold_decide(false, 0U, MARGIN + 1U, MARGIN), VRT_HOLD_DROP);
	zassert_equal(vrt_hold_decide(false, 0U, 2U, MARGIN), VRT_HOLD_DROP);
	zassert_equal(vrt_hold_decide(false, 0U, MARGIN + 2U, MARGIN), VRT_HOLD_WAIT);
	zassert_equal(vrt_hold_decide(false, 0U, 0U, 0U), VRT_HOLD_DROP);
}

ZTEST(rx_policy, test_a_huge_lag_does_not_wrap)
{
	zassert_equal(vrt_hold_decide(false, UINT32_MAX, RING, MARGIN), VRT_HOLD_DROP);
}

ZTEST(rx_policy, test_sleep_is_the_time_to_the_margin)
{
	/* 51 us a node (40 MS/s, 8+8 bit) and ticks of 100 us: lag 1 has 510 us to go, less the tick the kernel adds */
	zassert_equal(vrt_hold_sleep_ticks(1U, RING, MARGIN, 51U, 100U), 4U);
	/* less than two ticks to go: the least sleep, which with the kernel's tick stays inside the margin */
	zassert_equal(vrt_hold_sleep_ticks(RING - 2U - MARGIN, RING, MARGIN, 51U, 100U), 1U);
	zassert_true(2U * 100U <= MARGIN * 51U);
	/* never 0, which would spin, not even where the decision is to drop */
	zassert_equal(vrt_hold_sleep_ticks(RING - 1U - MARGIN, RING, MARGIN, 51U, 100U), 1U);
	zassert_equal(vrt_hold_sleep_ticks(RING, RING, MARGIN, 51U, 100U), 1U);
	/* a slow rate: 3190 us a node */
	zassert_equal(vrt_hold_sleep_ticks(1U, RING, MARGIN, 3190U, 100U), 318U);
}

/* The cells: a node that finds them full is offered again, not dropped, until the caller says drop. */
static uint8_t cell_mem[4][64];
static struct vrt_cell_meta cell_meta[4];
static struct vrt_cells cells;
static uint8_t node[64];

static void cells_start(void)
{
	vrt_cells_init(&cells, &cell_mem[0][0], cell_meta, 4U, 64U);
	vrt_cells_start(&cells, 32U, 40000000U, 0U, 0, 0U, false, false);
}

/* two nodes of two cells fill the four cells; an index counts samples, two bytes each */
static void fill_cells(void)
{
	cells_start();
	zassert_equal(vrt_cells_try(&cells, node, 64U, 0U), 0);
	vrt_cells_commit(&cells);
	zassert_equal(vrt_cells_try(&cells, node, 64U, 32U), 0);
	vrt_cells_commit(&cells);
}

ZTEST(rx_policy, test_try_keeps_a_node_that_does_not_fit)
{
	fill_cells();
	zassert_equal(vrt_cells_try(&cells, node, 64U, 64U), -EAGAIN);
	zassert_equal(cells.dropped_nodes, 0U);
	zassert_equal(cells.gaps, 0U);
	zassert_equal(vrt_cells_try(&cells, node, 64U, 64U), -EAGAIN, "offered again: still no gap");
	zassert_equal(cells.gaps, 0U);
	/* the sender frees two cells: the same node goes in, and no gap says it was held */
	vrt_cells_done(&cells, 0U);
	vrt_cells_done(&cells, 1U);
	zassert_equal(vrt_cells_try(&cells, node, 64U, 64U), 0);
	zassert_equal(cells.gaps, 0U);
	zassert_false(cells.loss_pending);
}

ZTEST(rx_policy, test_push_after_try_drops_and_counts_once)
{
	fill_cells();
	zassert_equal(vrt_cells_try(&cells, node, 64U, 64U), -EAGAIN);
	zassert_equal(vrt_cells_push(&cells, node, 64U, 64U), -ENOSPC);
	zassert_equal(cells.dropped_nodes, 1U);
	zassert_equal(cells.gaps, 1U);
	/* the node after the dropped one follows it: no second gap from the held offer */
	vrt_cells_done(&cells, 0U);
	vrt_cells_done(&cells, 1U);
	zassert_equal(vrt_cells_push(&cells, node, 64U, 96U), 0);
	zassert_equal(cells.gaps, 1U);
}

ZTEST(rx_policy, test_a_ring_skip_before_a_held_node_is_counted_once)
{
	fill_cells();
	/* the ring skipped two nodes, and then the cells are full */
	zassert_equal(vrt_cells_try(&cells, node, 64U, 192U), -EAGAIN);
	zassert_equal(cells.gaps, 1U);
	zassert_equal(vrt_cells_try(&cells, node, 64U, 192U), -EAGAIN);
	zassert_equal(cells.gaps, 1U, "the skip is not counted again at the second offer");
}

ZTEST(rx_policy, test_restart_waits_for_its_period)
{
	zassert_false(vrt_rx80_restart_due(-EIO, 4999, 5U));
	zassert_true(vrt_rx80_restart_due(-EIO, 5000, 5U));
	zassert_true(vrt_rx80_restart_due(-EIO, 60000, 5U));
	zassert_true(vrt_rx80_restart_due(-ETIMEDOUT, 5000, 5U));
}

ZTEST(rx_policy, test_restart_zero_and_the_configurations_refusals_never)
{
	zassert_false(vrt_rx80_restart_due(-EIO, INT64_MAX, 0U), "0 is today's behaviour");
	zassert_false(vrt_rx80_restart_due(-EINVAL, 60000, 5U));
	zassert_false(vrt_rx80_restart_due(-ENOTSUP, 60000, 5U));
	/* a period in seconds that does not wrap in ms */
	zassert_false(vrt_rx80_restart_due(-EIO, 5000000, 4000000U));
}
