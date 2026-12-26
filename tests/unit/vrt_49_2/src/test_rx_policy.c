/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The receive mode's decisions (rx_policy.h): when a start of 80 MS/s that gave up is tried again.
 */

#include <errno.h>

#include <zephyr/ztest.h>

#include "rx_policy.h"

ZTEST_SUITE(rx_policy, NULL, NULL, NULL, NULL, NULL);

ZTEST(rx_policy, test_restart_waits_for_its_period)
{
	zassert_false(vrt_rx80_restart_due(-EIO, 4999, 5U));
	zassert_true(vrt_rx80_restart_due(-EIO, 5000, 5U));
	zassert_true(vrt_rx80_restart_due(-EIO, 60000, 5U));
	zassert_true(vrt_rx80_restart_due(-ETIMEDOUT, 5000, 5U));
}

ZTEST(rx_policy, test_restart_zero_and_the_configurations_refusals_never)
{
	zassert_false(vrt_rx80_restart_due(-EIO, INT64_MAX, 0U), "0 turns the restart off");
	zassert_false(vrt_rx80_restart_due(-EINVAL, 60000, 5U));
	zassert_false(vrt_rx80_restart_due(-ENOTSUP, 60000, 5U));
	/* a period in seconds that does not wrap in ms */
	zassert_false(vrt_rx80_restart_due(-EIO, 5000000, 4000000U));
}
