/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * `slora cal` is app_cal.c of lib/app_common; cal.c binds it to the receiver of main.c, which
 * declares here what it offers.
 */

#ifndef LORA_CAL_H_
#define LORA_CAL_H_

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>

/* zsdr_init() has run (the radio comes up on first use, main.c). */
bool lora_app_radio_started(void);

#if IS_ENABLED(CONFIG_APP_LORA_RX)
/* The live receiver runs, its LO in kHz, and stop it (main.c). */
bool lora_app_rx_running(void);
uint32_t lora_app_lo_khz(void);
int lora_app_rx_stop(const struct shell *sh);
#endif

#endif /* LORA_CAL_H_ */
