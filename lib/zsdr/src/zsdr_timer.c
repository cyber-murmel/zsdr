/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * esp_timer, started once per boot (include/zsdr/zsdr_timer.h).
 */

#include <errno.h>
#include <stdbool.h>

#include <zephyr/kernel.h>

#include <esp_timer.h>

#include <zsdr/zsdr_timer.h>

/*
 * The HAL starts esp_timer itself at boot (a SYS_INIT of esp_timer.c) when one of these drivers is built.
 * esp_timer_init() logs an error for a second start, and the HAL has no call to ask whether it ran.
 */
#define HAL_STARTS_ESP_TIMER \
	(IS_ENABLED(CONFIG_WIFI_ESP32) || IS_ENABLED(CONFIG_BT_ESP32) || IS_ENABLED(CONFIG_IEEE802154_ESP32))

static K_MUTEX_DEFINE(timer_lock);
static bool started;

int zsdr_esp_timer_start(void)
{
	int ret = 0;

	if (HAL_STARTS_ESP_TIMER) {
		return 0;
	}
	k_mutex_lock(&timer_lock, K_FOREVER);
	if (!started) {
		esp_err_t err = esp_timer_init();

		if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
			started = true;
		} else {
			ret = -EIO;
		}
	}
	k_mutex_unlock(&timer_lock);
	return ret;
}
