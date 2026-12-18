/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The browser SDR without its HTTP service (app.h).
 */

#include <errno.h>
#include <string.h>

#include <zephyr/app_version.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "app.h"
#include "ctl.h"
#include "radio.h"
#include "ring.h"
#include "stream.h"

LOG_MODULE_DECLARE(zsdr_web);

#define BOARD_NAME  "ESP32-S31 CoreBoard"
#define INFO_BYTES  512

static char info_json[INFO_BYTES];
static size_t info_len;

int zsdr_web_start(void)
{
	int ret = radio_init();
	int len;

	if (ret != 0) {
		LOG_ERR("no radio (%d): the page is served without one", ret);
	}
	len = ctl_info(info_json, sizeof(info_json), BOARD_NAME, APP_VERSION_STRING, radio_gain_max(), radio_lsb_window(true));
	info_len = len > 0 ? (size_t)len : 0U;
	return ret;
}

int zsdr_web_info(char *buffer, size_t size)
{
	if (info_len + 1U > size) {
		return -ENOSPC;
	}
	memcpy(buffer, info_json, info_len + 1U);
	return (int)info_len;
}

int zsdr_web_accept(int ws_socket)
{
	return stream_accept(ws_socket);
}

bool zsdr_web_in_use(char *who, size_t size)
{
	return stream_in_use(who, size);
}

int zsdr_web_stop(void)
{
	/* the client's teardown needs the radio thread (it waits for the run to end): the stream goes first */
	int stream_ret = stream_stop();
	int radio_ret = radio_stop();
	int ring_ret = ring_stop();

	if (stream_ret != 0) {
		return stream_ret;
	}
	return radio_ret != 0 ? radio_ret : ring_ret;
}
