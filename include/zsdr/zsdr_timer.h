/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Starting esp_timer once per boot, whoever asks first.
 */

#ifndef ZSDR_ZSDR_TIMER_H_
#define ZSDR_ZSDR_TIMER_H_

/**
 * @brief Start the HAL's esp_timer unless it is started already.
 *
 * esp_timer_init() logs an error for a second start and the HAL has no call to ask whether it ran,
 * so every user goes through here. In a multiapp boot this lives in the host, which owns
 * esp_timer's state: the modules (sdr, wifi) that ask share one answer across loads and unloads.
 *
 * @retval 0 esp_timer runs.
 * @retval -EIO esp_timer_init() failed.
 */
int zsdr_esp_timer_start(void);

#endif /* ZSDR_ZSDR_TIMER_H_ */
