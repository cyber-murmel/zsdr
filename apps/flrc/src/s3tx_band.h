/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The band edge check of the S3 FLRC and GFSK transmitter (s3tx.c), free of the shell and the
 * settings so that a host test can run it.
 */

#ifndef FLRC_S3TX_BAND_H_
#define FLRC_S3TX_BAND_H_

#include <stdbool.h>
#include <stdint.h>

/* The ISM band the whole signal must stay inside, in kHz. */
#define S3TX_BAND_MIN_KHZ 2400000U
#define S3TX_BAND_MAX_KHZ 2483500U

/*
 * Whether the signal, centred on channel_khz shifted by cfo_hz and reaching half_khz to each side,
 * lies inside S3TX_BAND_MIN_KHZ to S3TX_BAND_MAX_KHZ. Touching an edge is inside.
 */
static inline bool s3tx_band_ok(uint32_t channel_khz, int32_t cfo_hz, uint32_t half_khz)
{
	const int64_t centre_hz = (int64_t)channel_khz * 1000 + cfo_hz;

	return centre_hz >= (int64_t)(S3TX_BAND_MIN_KHZ + half_khz) * 1000 &&
	       centre_hz <= (int64_t)(S3TX_BAND_MAX_KHZ - half_khz) * 1000;
}

#endif /* FLRC_S3TX_BAND_H_ */
