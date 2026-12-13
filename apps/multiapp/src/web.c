/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The web build's HTTP server (CONFIG_MULTIAPP_WEB). A stub for the feasibility measurement: one fixed page at "/"
 * and a WebSocket resource, linked with the settings of zsdr-web (web.conf) so that the memory it takes is real.
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/http/server.h>
#include <zephyr/net/http/service.h>

#include "apps.h"

LOG_MODULE_DECLARE(multiapp, LOG_LEVEL_INF);

/* clients served at once; a further connection waits in the backlog, idle ones leave after 4 s */
#define HTTP_CLIENTS 6
#define HTTP_PORT    80

static const uint8_t root_page[] = "<!DOCTYPE html><html><head><title>zsdr</title></head>"
				   "<body><h1>zsdr</h1><p>multiapp web build</p></body></html>\n";

static uint8_t ws_data[1024];

static int ws_accept(int ws_socket, struct http_request_ctx *request_ctx, void *user_data)
{
	ARG_UNUSED(ws_socket);
	ARG_UNUSED(request_ctx);
	ARG_UNUSED(user_data);
	return -ENOTSUP;
}

static struct http_resource_detail_static root_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_STATIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
		.content_type = "text/html",
	},
	.static_data = root_page,
	.static_data_len = sizeof(root_page) - 1U,
};

static struct http_resource_detail_websocket ws_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_WEBSOCKET,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
	},
	.cb = ws_accept,
	.data_buffer = ws_data,
	.data_buffer_len = sizeof(ws_data),
};

static uint16_t http_port = HTTP_PORT;

HTTP_SERVICE_DEFINE(web_service, NULL, &http_port, HTTP_CLIENTS, 8, NULL, NULL, NULL);
HTTP_RESOURCE_DEFINE(root_resource, web_service, "/", &root_detail);
HTTP_RESOURCE_DEFINE(ws_resource, web_service, "/ws", &ws_detail);

void multiapp_web_start(void)
{
	int err = http_server_start();

	if (err != 0) {
		LOG_ERR("the HTTP server did not start: %d", err);
	}
}
