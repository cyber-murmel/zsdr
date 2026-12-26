/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The share of the stack's transmit packets that the USB network's stream may hold (ncm_budget.h): it never takes the
 * reserve of the other senders.
 */

#include <zephyr/ztest.h>

#include "ncm_budget.h"
#include "vrt_cells.h"

ZTEST_SUITE(ncm_budget, NULL, NULL, NULL, NULL, NULL);

ZTEST(ncm_budget, test_a_free_pool_lets_the_stream_send)
{
	zassert_true(vrt_ncm_budget_allows(16U, VRT_NCM_TX_RESERVE));
}

ZTEST(ncm_budget, test_the_reserve_stays_free)
{
	zassert_true(vrt_ncm_budget_allows(VRT_NCM_TX_RESERVE + 1U, VRT_NCM_TX_RESERVE));
	zassert_false(vrt_ncm_budget_allows(VRT_NCM_TX_RESERVE, VRT_NCM_TX_RESERVE));
	zassert_false(vrt_ncm_budget_allows(0U, VRT_NCM_TX_RESERVE));
}

/* a host that never reads: every packet sent stays queued, the pool runs down to the reserve and the stream stops there */
ZTEST(ncm_budget, test_a_stuck_host_holds_the_pool_minus_the_reserve)
{
	const size_t pool = 16U;
	size_t free_pkts = pool;
	size_t held = 0U;

	for (unsigned int k = 0; k < 1000U; k++) {
		if (vrt_ncm_budget_allows(free_pkts, VRT_NCM_TX_RESERVE)) {
			free_pkts--;
			held++;
		}
	}
	zassert_equal(held, pool - VRT_NCM_TX_RESERVE);
	zassert_equal(free_pkts, VRT_NCM_TX_RESERVE);
}

/* why: a late completion of the old stream lowers released, which the producer's room check cannot take */
ZTEST(ncm_budget, test_a_late_completion_lowers_released)
{
	struct vrt_cells cells = {0};

	vrt_cells_done(&cells, 100U);
	vrt_cells_done(&cells, 7U);
	zassert_equal((uint32_t)atomic_get(&cells.released), 8U);
}

/* Ethernet frames of the old stream complete after a USB client took the stream over */
ZTEST(ncm_budget, test_takeover_waits_for_the_frames_in_the_mac)
{
	/* the subscription dropped what was built (npend 0): only the MAC's frames are left */
	zassert_equal(vrt_ncm_round(true, true, 0U, true), VRT_NCM_WAIT);
	zassert_equal(vrt_ncm_round(true, false, 0U, true), VRT_NCM_SEND);
	zassert_true(vrt_ncm_waits_for_mac(true, true, true));
	zassert_false(vrt_ncm_waits_for_mac(true, true, false));
	zassert_false(vrt_ncm_waits_for_mac(false, true, true));
}

/* a flush (MTU change) with frames of the USB path pending: the MAC has none, so the send must run and drain or drop them;
 * held back, flush_pending would never end (inflight counts pending[]) and the stream would stall for good */
ZTEST(ncm_budget, test_a_flush_with_frames_pending_still_sends)
{
	zassert_equal(vrt_ncm_round(true, false, 5U, true), VRT_NCM_SEND);
	zassert_equal(vrt_ncm_round(true, false, 5U, false), VRT_NCM_SEND);
}

/* a batch the class did not take whole: the rest waits, and the next round sends it */
ZTEST(ncm_budget, test_a_partial_take_is_sent_again)
{
	const struct vrt_ncm_fate fate = vrt_ncm_settle(3, 8U);
	const unsigned int npend = 8U - fate.taken;

	zassert_equal(npend, 5U);
	zassert_equal(vrt_ncm_round(false, false, npend, true), VRT_NCM_SEND);
	zassert_true(vrt_sender_polls(npend, true, false, false, false));
}

/* no carrier: the batch built is dropped by the send, then the ready cells are, so a context that cannot go does not fill the ring */
ZTEST(ncm_budget, test_no_carrier_drops_instead_of_waiting_for_the_context)
{
	zassert_equal(vrt_ncm_round(false, false, 4U, false), VRT_NCM_SEND);
	zassert_equal(vrt_ncm_round(false, false, 0U, false), VRT_NCM_DROP);
	zassert_equal(vrt_ncm_round(false, false, 0U, true), VRT_NCM_SEND);
	/* the old stream first: its completions set released */
	zassert_equal(vrt_ncm_round(true, true, 0U, false), VRT_NCM_WAIT);
}

/* the way back, USB network to Ethernet: nothing of the old stream is in the MAC, so the Ethernet path is never held */
ZTEST(ncm_budget, test_the_way_back_to_ethernet_is_never_held)
{
	zassert_false(vrt_ncm_waits_for_mac(false, true, false));
	zassert_false(vrt_sender_polls(0U, false, true, false, true));
}

/* the sender wakes every millisecond for frames waiting for room, the handover, and a class without its callback */
ZTEST(ncm_budget, test_the_sender_polls_while_it_cannot_be_woken)
{
	zassert_false(vrt_sender_polls(0U, false, false, false, false));
	zassert_true(vrt_sender_polls(3U, false, false, false, false));
	zassert_true(vrt_sender_polls(0U, true, true, true, false));
	zassert_false(vrt_sender_polls(0U, true, true, false, false));
	zassert_true(vrt_sender_polls(0U, true, false, false, true));
	zassert_false(vrt_sender_polls(0U, true, false, false, false));
}

ZTEST(ncm_budget, test_frames_all_taken_are_done)
{
	const struct vrt_ncm_fate fate = vrt_ncm_settle(8, 8U);

	zassert_equal(fate.taken, 8U);
	zassert_equal(fate.dropped, 0U);
}

/* the NTB filled up: the rest stays in pending[] for the next round */
ZTEST(ncm_budget, test_frames_not_taken_stay)
{
	struct vrt_ncm_fate fate = vrt_ncm_settle(3, 8U);

	zassert_equal(fate.taken, 3U);
	zassert_equal(fate.dropped, 0U);
	fate = vrt_ncm_settle(0, 8U);
	zassert_equal(fate.taken, 0U);
	zassert_equal(fate.dropped, 0U);
}

/* no more is taken than was offered, whatever the class says */
ZTEST(ncm_budget, test_taken_is_at_most_offered)
{
	zassert_equal(vrt_ncm_settle(9, 8U).taken, 8U);
}

/* the host has the data interface off, no carrier, a frame too big: the whole batch is lost, none is kept */
ZTEST(ncm_budget, test_a_failed_send_drops_the_batch)
{
	const int errors[] = {-EACCES, -ENETDOWN, -EMSGSIZE};

	for (size_t k = 0; k < ARRAY_SIZE(errors); k++) {
		const struct vrt_ncm_fate fate = vrt_ncm_settle(errors[k], 8U);

		zassert_equal(fate.taken, 0U);
		zassert_equal(fate.dropped, 8U);
	}
}

/* a host that is away for a while and comes back: every batch built while it was away is dropped, so the next one is fresh */
ZTEST(ncm_budget, test_a_host_that_comes_back_gets_fresh_batches)
{
	unsigned int dropped = 0U;
	unsigned int taken = 0U;

	for (unsigned int round = 0U; round < 10U; round++) {
		const int result = round < 6U ? -EACCES : 8;
		const struct vrt_ncm_fate fate = vrt_ncm_settle(result, 8U);

		dropped += fate.dropped;
		taken += fate.taken;
	}
	zassert_equal(dropped, 6U * 8U);
	zassert_equal(taken, 4U * 8U);
}

/* cells taken or dropped go back in order: the last of them frees all before it (released counts, vrt_cells_done()) */
ZTEST(ncm_budget, test_the_last_consumed_cell_frees_the_batch)
{
	struct vrt_cells cells = {0};
	const struct vrt_ncm_fate fate = vrt_ncm_settle(5, 8U);
	const uint32_t first = 40U;

	vrt_cells_done(&cells, first + fate.taken + fate.dropped - 1U);
	zassert_equal((uint32_t)atomic_get(&cells.released), first + 5U);
}
