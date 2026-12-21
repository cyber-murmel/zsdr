/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The share of the stack's transmit packets that the USB network's stream may hold (ncm_budget.h): it never takes the
 * reserve of the other senders.
 */

#include <zephyr/ztest.h>

#include "ncm_budget.h"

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
