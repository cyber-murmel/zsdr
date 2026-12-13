/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * `slora cal`: the crystal correction shell of lib/app_common (app_cal.c), bound to this app's
 * receiver.
 */

#include "app_cal.h"
#include "cal.h"

static const struct app_cal_ops lora_cal_ops = {
	.radio_started = lora_app_radio_started,
#if IS_ENABLED(CONFIG_APP_LORA_RX)
	.rx_running = lora_app_rx_running,
	.lo_khz = lora_app_lo_khz,
	.rx_stop = lora_app_rx_stop,
#endif
	.rx_busy_msg = "the live receiver runs: slora rx stop",
	.rx_needed_msg = "start the receiver first (slora rx start), with the transmitter in range",
};

APP_CAL_BIND(&lora_cal_ops);
