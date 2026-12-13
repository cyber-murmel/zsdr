/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * `sflrc cal`: the crystal correction shell of lib/app_common (app_cal.c), bound to the live
 * receiver (rx.c), which feeds it the carrier offset of every frame with a good CRC.
 */

#include "app_cal.h"
#include "cal.h"
#include "rx.h"

static const struct app_cal_ops flrc_cal_ops = {
	.radio_started = flrc_app_radio_started,
	.rx_running = flrc_rx_running,
	.lo_khz = flrc_rx_lo_khz,
	.rx_stop = flrc_rx_stop,
	.rx_busy_msg = "the live receiver runs: sflrc rx stop",
	.rx_needed_msg = "start the receiver first (sflrc rx start ...), with the SX1280 sending in range",
};

APP_CAL_BIND(&flrc_cal_ops);
