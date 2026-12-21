/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The browser SDR: an HTTP server with the page (from the file system), GET /info (what the radio can do, JSON) and the
 * WebSocket /iq (VITA 49.2 packets out, control messages in; stream.c).
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/http/server.h>
#include <zephyr/net/http/service.h>
#include <zephyr/net/hostname.h>

#include "app.h"
#if defined(CONFIG_APP_NET_FALLBACK) && !defined(LL_EXTENSION_BUILD)
#include "app_net_fallback.h"
#include <zephyr/net/ethernet.h>
#endif
#include "usb_disk.h"
#include "../../multiapp/src/webproto.h"

LOG_MODULE_REGISTER(zsdr_web, LOG_LEVEL_INF);

#define HTTP_PORT 80
#include "app_dns_sd.h"

/* TXT: one key, "path=/" (length byte first) */
APP_DNS_SD_DEFINE(http_sd, "_http", "_tcp", "\x06" "path=/", HTTP_PORT);

static uint16_t http_port = HTTP_PORT;
/* the same bytes for every request: the JSON is made once at start */
static char info_json[512];
static int info_len;

static int info_handler(struct http_client_ctx *client, enum http_transaction_status status,
			const struct http_request_ctx *request_ctx, struct http_response_ctx *response_ctx,
			void *user_data)
{
	ARG_UNUSED(client);
	ARG_UNUSED(request_ctx);
	ARG_UNUSED(user_data);
	if (status == HTTP_SERVER_REQUEST_DATA_FINAL) {
		info_len = zsdr_web_info(info_json, sizeof(info_json));
		response_ctx->body = (const uint8_t *)info_json;
		response_ctx->body_len = info_len > 0 ? (size_t)info_len : 0U;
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
	return zsdr_web_accept(ws_socket);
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

/* The Host header, for the root below (CONFIG_HTTP_SERVER_CAPTURE_HEADER_COUNT in socs/ is the number of them). */
HTTP_SERVER_REGISTER_HEADER_CAPTURE(host_header, "Host");

/* Long enough for "http://" + the longest hostname (NET_HOSTNAME_MAX_LEN) + ".local/". One client at a time holds "/". */
static char own_name_location_value[96];
static struct http_header own_name_location[] = {{"Location", own_name_location_value}};
static const struct http_header page_location[] = {{"Location", "/index.html"}};

static const char *host_header_value(const struct http_request_ctx *request_ctx)
{
	if (request_ctx->headers_status == HTTP_HEADER_STATUS_NONE) {
		return NULL;
	}
	for (size_t idx = 0; idx < request_ctx->header_count; idx++) {
		if (strcasecmp(request_ctx->headers[idx].name, "Host") == 0) {
			return request_ctx->headers[idx].value;
		}
	}
	return NULL;
}

/*
 * "/": under the shared name (zsdr.local, which many boards answer) a 302, not a 301 that a browser keeps, to the
 * board's own name, from the board's hostname and never from the request. Any other Host gets a relative 302 to
 * /index.html, which the file system fallback below serves.
 */
static int root_handler(struct http_client_ctx *client, enum http_transaction_status status,
			const struct http_request_ctx *request_ctx, struct http_response_ctx *response_ctx,
			void *user_data)
{
	ARG_UNUSED(client);
	ARG_UNUSED(user_data);
	if (status != HTTP_SERVER_REQUEST_DATA_FINAL) {
		return 0;
	}
	response_ctx->status = 302;
	response_ctx->final_chunk = true;
	response_ctx->headers = page_location;
	response_ctx->header_count = ARRAY_SIZE(page_location);
	if (webproto_is_shared_name(host_header_value(request_ctx)) &&
	    webproto_shared_location(own_name_location_value, sizeof(own_name_location_value),
				     net_hostname_get()) >= 0) {
		response_ctx->headers = own_name_location;
		response_ctx->header_count = ARRAY_SIZE(own_name_location);
	}
	return 0;
}

static struct http_resource_detail_dynamic root_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_DYNAMIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
		.content_type = "text/html",
	},
	.cb = root_handler,
};

/* the service's fallback: every other path is a file of the page; the root follows the stick (usb_disk.c) */
static struct http_resource_detail_static_fs page_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_STATIC_FS,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
	},
};

HTTP_SERVICE_DEFINE(zsdr_web_service, NULL, &http_port, HTTP_CLIENTS, 8, NULL, &page_detail.common, NULL);
HTTP_RESOURCE_DEFINE(root_resource, zsdr_web_service, "/", &root_detail);
HTTP_RESOURCE_DEFINE(info_resource, zsdr_web_service, "/info", &info_detail);
HTTP_RESOURCE_DEFINE(iq_resource, zsdr_web_service, "/iq", &iq_detail);

HTTP_SERVER_CONTENT_TYPE(wasm, "application/wasm")
HTTP_SERVER_CONTENT_TYPE(json, "application/json")
HTTP_SERVER_CONTENT_TYPE(ico, "image/x-icon")
HTTP_SERVER_CONTENT_TYPE(txt, "text/plain")

int main(void)
{
	int ret;

	(void)zsdr_web_start();
#if defined(CONFIG_APP_NET_FALLBACK) && !defined(LL_EXTENSION_BUILD)
	/* as an extension of multiapp the host makes the call */
	int fallback_ret = app_net_fallback_start(net_if_lookup_by_dev(DEVICE_DT_GET(DT_NODELABEL(eth))));

	if (fallback_ret != 0) {
		LOG_WRN("address fallback not started: %d", fallback_ret);
	}
#endif
	(void)usb_disk_init(&page_detail.fs_path);
	ret = http_server_start();
	if (ret != 0) {
		LOG_ERR("http_server_start: %d", ret);
	}
	LOG_INF("zsdr-web up, page from %s", usb_disk_root());
	return 0;
}
