/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of s3tx_band_ok() (apps/flrc/src/s3tx_band.h): the whole signal, shifted by the
 * carrier offset, inside 2400 to 2483.5 MHz, at the exact edges.
 */

#include <zephyr/ztest.h>

#include "s3tx_band.h"

/* Half the Carson bandwidth in kHz, 0.75 times the bit rate rounded up (FLRC, h 0.5). */
#define HALF_FLRC_1300 975U
#define HALF_FLRC_650  488U
#define HALF_FLRC_325  244U
/* GFSK at 1 Mbit/s, h 1.0: the bit rate times (1 + 1) / 2. */
#define HALF_GFSK_1000 1000U

#define LOW_EDGE_KHZ(half)  (S3TX_BAND_MIN_KHZ + (half))
#define HIGH_EDGE_KHZ(half) (S3TX_BAND_MAX_KHZ - (half))

ZTEST_SUITE(flrc_s3tx_band, NULL, NULL, NULL, NULL, NULL);

ZTEST(flrc_s3tx_band, test_bench_channels)
{
	zassert_true(s3tx_band_ok(2475000U, 0, HALF_FLRC_1300));
	/* 2485 to 2500 MHz is above the allowed band, whatever the bandwidth. */
	zassert_false(s3tx_band_ok(2485000U, 0, 0U));
	zassert_false(s3tx_band_ok(2500000U, 0, 0U));
}

ZTEST(flrc_s3tx_band, test_edges_per_bandwidth)
{
	static const uint32_t halves[] = {HALF_FLRC_1300, HALF_FLRC_650, HALF_FLRC_325,
					  HALF_GFSK_1000};

	for (size_t i = 0; i < ARRAY_SIZE(halves); i++) {
		const uint32_t half = halves[i];

		zassert_true(s3tx_band_ok(2440000U, 0, half), "inside, half %u", half);
		zassert_true(s3tx_band_ok(LOW_EDGE_KHZ(half), 0, half), "low edge, half %u", half);
		zassert_false(s3tx_band_ok(LOW_EDGE_KHZ(half) - 1U, 0, half), "low over, half %u",
			      half);
		zassert_true(s3tx_band_ok(HIGH_EDGE_KHZ(half), 0, half), "high edge, half %u",
			     half);
		zassert_false(s3tx_band_ok(HIGH_EDGE_KHZ(half) + 1U, 0, half),
			      "high over, half %u", half);
	}
}

ZTEST(flrc_s3tx_band, test_cfo_one_hz_steps)
{
	const uint32_t half = HALF_FLRC_650;

	/* A positive cfo moves the signal up: the high edge allows none, the low edge allows it. */
	zassert_true(s3tx_band_ok(HIGH_EDGE_KHZ(half) - 1U, 1000, half));
	zassert_false(s3tx_band_ok(HIGH_EDGE_KHZ(half) - 1U, 1001, half));
	zassert_false(s3tx_band_ok(HIGH_EDGE_KHZ(half), 1, half));
	zassert_true(s3tx_band_ok(LOW_EDGE_KHZ(half), 1, half));
	/* A negative cfo moves it down. */
	zassert_true(s3tx_band_ok(LOW_EDGE_KHZ(half) + 1U, -1000, half));
	zassert_false(s3tx_band_ok(LOW_EDGE_KHZ(half) + 1U, -1001, half));
	zassert_false(s3tx_band_ok(LOW_EDGE_KHZ(half), -1, half));
	zassert_true(s3tx_band_ok(HIGH_EDGE_KHZ(half), -1, half));
}

ZTEST(flrc_s3tx_band, test_large_cfo)
{
	zassert_true(s3tx_band_ok(2440000U, 1000000, HALF_FLRC_1300));
	zassert_true(s3tx_band_ok(2440000U, -1000000, HALF_FLRC_1300));
	zassert_false(s3tx_band_ok(2483000U, 1000000, HALF_FLRC_1300));
	zassert_false(s3tx_band_ok(2401000U, -1000000, HALF_FLRC_1300));
}

ZTEST(flrc_s3tx_band, test_signal_wider_than_band)
{
	zassert_false(s3tx_band_ok(2440000U, 0, 50000U));
}
