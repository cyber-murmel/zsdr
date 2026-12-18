/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The kept region of a lent capture bank (zsdr_burst_region.h): the sizes the web build uses
 * (ZSDR_S31_BURST_KEEP 13312, the start's longest burst 256 + 768 + 2048 words, four guard words).
 */

#include <zephyr/ztest.h>

#include "zsdr_burst_region.h"

#define FULL  26624U
#define GUARD 4U
#define FIRST 256U
#define KEEP  13312U
#define START_BURST (768U + 2048U)

static int admit(uint32_t keep, bool lent, uint32_t count)
{
	return zsdr_burst_admit(FULL, keep, lent, GUARD, FIRST, count);
}

/* A bank that is not lent has its whole aperture, whatever the kept size. */
ZTEST(burst_region, test_not_lent)
{
	zassert_equal(zsdr_burst_capacity(FULL, KEEP, false, GUARD), FULL);
	zassert_equal(zsdr_burst_capacity(FULL, 0U, false, GUARD), FULL);
	zassert_equal(admit(KEEP, false, START_BURST), 0);
	zassert_equal(admit(0U, false, FULL - FIRST), 0);
	zassert_equal(admit(0U, false, FULL - FIRST + 1U), -ENOMEM);
}

/* A lent bank's aperture is the kept region less the guard words. */
ZTEST(burst_region, test_lent_capacity)
{
	zassert_equal(zsdr_burst_capacity(FULL, KEEP, true, GUARD), KEEP / 4U - GUARD);
	zassert_equal(zsdr_burst_capacity(FULL, GUARD * 4U, true, GUARD), 0U);
	zassert_equal(zsdr_burst_capacity(FULL, 0U, true, GUARD), 0U);
}

/* Bursts that end inside the region run, the start's longest one among them; one word more or capture size does not. */
ZTEST(burst_region, test_lent_bursts)
{
	const uint32_t room = KEEP / 4U - GUARD - FIRST;

	zassert_equal(admit(KEEP, true, START_BURST), 0);
	zassert_equal(admit(KEEP, true, 1024U), 0);
	zassert_equal(admit(KEEP, true, room), 0);
	zassert_equal(admit(KEEP, true, room + 1U), -ENOMEM);
	zassert_equal(admit(KEEP, true, FULL - FIRST), -ENOMEM, "a capture is refused");
	zassert_equal(admit(KEEP, true, 0U), -ENOMEM);
}

/* No kept region: a lent bank refuses every burst, -EBUSY as before. */
ZTEST(burst_region, test_lent_no_region)
{
	zassert_equal(admit(0U, true, 1U), -EBUSY);
	zassert_equal(admit(0U, true, START_BURST), -EBUSY);
}

ZTEST_SUITE(burst_region, NULL, NULL, NULL, NULL, NULL);
