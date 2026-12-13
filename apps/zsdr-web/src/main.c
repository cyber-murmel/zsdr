/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The browser SDR: an HTTP server with the page (from the file system), GET /info (what the radio can do, JSON) and the
 * WebSocket /iq (VITA 49.2 packets out, control messages in; stream.c).
 */

#include <errno.h>
#include <string.h>

#include <zephyr/app_version.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/http/server.h>
#include <zephyr/net/http/service.h>

#include "ctl.h"
#include "radio.h"
#include "stream.h"
#include "usb_disk.h"

LOG_MODULE_REGISTER(zsdr_web, LOG_LEVEL_INF);

#define BOARD_NAME "ESP32-S31 CoreBoard"

static uint16_t http_port = 80;
static char info_json[512];
static size_t info_len;

static int info_handler(struct http_client_ctx *client, enum http_transaction_status status,
			const struct http_request_ctx *request_ctx, struct http_response_ctx *response_ctx,
			void *user_data)
{
	ARG_UNUSED(client);
	ARG_UNUSED(request_ctx);
	ARG_UNUSED(user_data);
	if (status == HTTP_SERVER_REQUEST_DATA_FINAL) {
		response_ctx->body = (const uint8_t *)info_json;
		response_ctx->body_len = info_len;
		response_ctx->final_chunk = true;
	}
	return 0;
}

static struct http_resource_detail_dynamic info_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_DYNAMIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
		.content_type = "application/json",
	},
	.cb = info_handler,
};

static uint8_t ws_data[256];

static int iq_setup(int ws_socket, struct http_request_ctx *request_ctx, void *user_data)
{
	ARG_UNUSED(request_ctx);
	ARG_UNUSED(user_data);
	/* a negative result closes the connection: one client at a time */
	return stream_accept(ws_socket);
}

/*
 * clients served at once (the WebSocket is one); a further connection waits in the backlog, idle ones leave after 4 s
 */
#define HTTP_CLIENTS 6

static struct http_resource_detail_websocket iq_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_WEBSOCKET,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
	},
	.cb = iq_setup,
	.data_buffer = ws_data,
	.data_buffer_len = sizeof(ws_data),
};

/* the service's fallback: every other path is a file of the page; the root follows the stick (usb_disk.c) */
static struct http_resource_detail_static_fs page_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_STATIC_FS,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
	},
};

HTTP_SERVICE_DEFINE(zsdr_web_service, NULL, &http_port, HTTP_CLIENTS, 8, NULL, &page_detail.common, NULL);
HTTP_RESOURCE_DEFINE(info_resource, zsdr_web_service, "/info", &info_detail);
HTTP_RESOURCE_DEFINE(iq_resource, zsdr_web_service, "/iq", &iq_detail);

HTTP_SERVER_CONTENT_TYPE(wasm, "application/wasm")
HTTP_SERVER_CONTENT_TYPE(json, "application/json")
HTTP_SERVER_CONTENT_TYPE(ico, "image/x-icon")
HTTP_SERVER_CONTENT_TYPE(txt, "text/plain")

int main(void)
{
	int ret = radio_init();
	int len;

	if (ret != 0) {
		LOG_ERR("no radio (%d): the page is served without one", ret);
	}
	len = ctl_info(info_json, sizeof(info_json), BOARD_NAME, APP_VERSION_STRING, radio_gain_max());
	info_len = len > 0 ? (size_t)len : 0U;
	(void)usb_disk_init(&page_detail.fs_path);
	ret = http_server_start();
	if (ret != 0) {
		LOG_ERR("http_server_start: %d", ret);
	}
	LOG_INF("zsdr-web up, page from %s", usb_disk_root());
	return 0;
}
