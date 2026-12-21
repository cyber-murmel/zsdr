/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The web build's HTTP server (CONFIG_MULTIAPP_WEB). The host owns every resource, the sockets and the port:
 *
 *   /                      the list of apps (web/index.html, gzip, built into the image); a 302 to the board's own
 *                          name for the Host zsdr.local
 *   /apps                  GET: the apps and their state (JSON, src/webproto.h)
 *   /apps/run, /apps/stop  POST {"app":"NAME","force":false}, header X-Zsdr-Request: 1; answered before the work is
 *                          done, which the one worker thread of src/apps.c does
 *   /NAME/info, /NAME/iq   the running app's callbacks (include/multiapp/web.h): 503 while NAME does not run
 *   /zsdr-web/...          files of the drive: <drive>/www/zsdr-web/ (the flash or the stick, usb_disk.c)
 *
 * The handlers run on the HTTP server's one thread and use static buffers: the server finishes the response
 * before it calls the next handler. Every dynamic handler (not "/", the page, and the files of the drive) refuses a
 * request whose Host is not an IP literal or the board's own name (webproto_host_ok(): against DNS rebinding), and the
 * WebSocket upgrade one whose Origin is not its Host. A resource that another client holds answers a bare 409
 * (http_server_http1.c): the page reads it as "try again".
 */

#include <errno.h>
#include <string.h>
#include <strings.h>

#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/http/server.h>
#include <zephyr/net/http/service.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/net_context.h>
#include <zephyr/net/hostname.h>

#include <multiapp/web.h>

#include "apps.h"
#include "usb_disk.h"
#include "webproto.h"

LOG_MODULE_DECLARE(multiapp, LOG_LEVEL_INF);

/* clients served at once; a further connection waits in the backlog, idle ones leave after 4 s */
#define HTTP_CLIENTS 6
#define HTTP_PORT    80

#define APPS_JSON_BYTES 1536
#define REPLY_BYTES     160
#define INFO_BYTES      512
#define WHO_BYTES       48
#define WS_BUFFER_BYTES 256
#define PAGE_PATH_BYTES 64

/* What the list says of an app: its words and the page it opens (empty: it has none). */
struct app_page {
	const char *name;
	const char *description;
	const char *url;
};

static const struct app_page app_pages[] = {
	{"vrt_49_2", "VITA 49.2 radio over UDP, 20 or 40 MS/s", "/vrt_49_2/"},
	{"zsdr_web", "Browser SDR: VITA 49.2 over a WebSocket to the page", "/zsdr-web/"},
#if defined(CONFIG_MULTIAPP_WEB_TEST)
	{"webtest", "Test app: threads on both cores, no radio", "/webtest/info"},
	{"hello", "Test app: the loader check, no web page", ""},
	{"failtest", "Test app: never starts (its stack is too big)", ""},
#endif
};

static const struct app_page *page_of(const char *name)
{
	static const struct app_page none = {"", "", ""};

	for (size_t i = 0; i < ARRAY_SIZE(app_pages); i++) {
		if (strcmp(app_pages[i].name, name) == 0) {
			return &app_pages[i];
		}
	}
	return &none;
}

/* ---- the callbacks of the running app ---- */

struct web_slot {
	const char *name;
	const struct multiapp_web_app *app;
	/* callbacks of the app that run now */
	unsigned int running;
	struct k_spinlock lock;
};

static const struct multiapp_web_app *slot_enter(struct web_slot *slot)
{
	const struct multiapp_web_app *app;

	K_SPINLOCK(&slot->lock) {
		app = slot->app;
		if (app != NULL) {
			slot->running++;
		}
	}
	if (app != NULL) {
		/* A stop or run asked for from inside the callback is refused (apps.h). */
		multiapp_call_enter();
	}
	return app;
}

static void slot_leave(struct web_slot *slot)
{
	multiapp_call_leave();
	K_SPINLOCK(&slot->lock) {
		slot->running--;
	}
}

static unsigned int slot_running(struct web_slot *slot)
{
	unsigned int running;

	K_SPINLOCK(&slot->lock) {
		running = slot->running;
	}
	return running;
}

/* ---- replies ---- */

static uint8_t reply_body[REPLY_BYTES];
static char info_body[INFO_BYTES];
static char apps_body[APPS_JSON_BYTES];

static void reply_bytes(struct http_response_ctx *rsp, int status, const void *body, size_t len)
{
	rsp->status = status;
	rsp->body = body;
	rsp->body_len = len;
	rsp->final_chunk = true;
}

static void reply_error(struct http_response_ctx *rsp, int status, const char *text, const char *user)
{
	int len = webproto_error_body((char *)reply_body, sizeof(reply_body), text, user);

	reply_bytes(rsp, status, reply_body, len > 0 ? (size_t)len : 0U);
}

static void reply_ok(struct http_response_ctx *rsp, int status)
{
	static const char ok_body[] = "{\"ok\":true}";

	reply_bytes(rsp, status, ok_body, sizeof(ok_body) - 1U);
}

/* ---- Host and Origin ---- */

static const char *header_value(const struct http_request_ctx *request_ctx, const char *name)
{
	if (request_ctx->headers_status == HTTP_HEADER_STATUS_NONE) {
		return NULL;
	}
	for (size_t i = 0; i < request_ctx->header_count; i++) {
		const struct http_header *header = &request_ctx->headers[i];

		if (strcasecmp(header->name, name) == 0) {
			return header->value;
		}
	}
	return NULL;
}

static bool headers_dropped(const struct http_request_ctx *request_ctx)
{
	return request_ctx->headers_status == HTTP_HEADER_STATUS_DROPPED;
}

static bool host_allowed(const struct http_request_ctx *request_ctx)
{
	const char *host = header_value(request_ctx, "Host");

	return webproto_request_ok(host, net_hostname_get(), headers_dropped(request_ctx));
}

/* True, with the 403 answer made, if the request names the board in a way that is not its own. */
static bool reject_host(const struct http_request_ctx *request_ctx, struct http_response_ctx *rsp)
{
	if (host_allowed(request_ctx)) {
		return false;
	}
	reply_error(rsp, 403, "the Host header is not this board's address or name", NULL);
	return true;
}

/* ---- /NAME/info and /NAME/iq ---- */

static int info_handler(struct http_client_ctx *client, enum http_transaction_status status,
			const struct http_request_ctx *request_ctx, struct http_response_ctx *rsp,
			void *user_data)
{
	struct web_slot *slot = user_data;
	const struct multiapp_web_app *app;
	int len;

	ARG_UNUSED(client);
	if (status != HTTP_SERVER_REQUEST_DATA_FINAL || reject_host(request_ctx, rsp)) {
		return 0;
	}
	app = slot_enter(slot);
	if (app == NULL || app->info == NULL) {
		if (app != NULL) {
			slot_leave(slot);
		}
		reply_error(rsp, 503, "the app is not running", NULL);
		return 0;
	}
	len = app->info(info_body, sizeof(info_body));
	slot_leave(slot);
	if (len < 0) {
		reply_error(rsp, 503, "the app has no information now", NULL);
	} else if ((size_t)len > sizeof(info_body)) {
		/* The app claims more than the buffer it was given: nothing of it can be trusted. */
		reply_error(rsp, 500, "the app's information does not fit", NULL);
	} else {
		reply_bytes(rsp, 200, info_body, (size_t)len);
	}
	return 0;
}

/* A plain GET of the WebSocket's path: the answer to "is the app there" (the upgrade is the other resource). */
static int iq_probe_handler(struct http_client_ctx *client, enum http_transaction_status status,
			    const struct http_request_ctx *request_ctx, struct http_response_ctx *rsp,
			    void *user_data)
{
	struct web_slot *slot = user_data;
	const struct multiapp_web_app *app;

	ARG_UNUSED(client);
	if (status != HTTP_SERVER_REQUEST_DATA_FINAL || reject_host(request_ctx, rsp)) {
		return 0;
	}
	app = slot_enter(slot);
	if (app == NULL) {
		reply_error(rsp, 503, "the app is not running", NULL);
		return 0;
	}
	slot_leave(slot);
	reply_error(rsp, 400, "this is a WebSocket", NULL);
	return 0;
}

static uint8_t ws_buffer[WS_BUFFER_BYTES];

/* A browser page of another site (or a rebound name) must not open the board's WebSocket: Origin is Host's page. */
static bool ws_origin_allowed(const struct http_request_ctx *request_ctx)
{
	return webproto_upgrade_ok(header_value(request_ctx, "Origin"), header_value(request_ctx, "Host"),
				   net_hostname_get(), headers_dropped(request_ctx));
}

/*
 * The upgrade has been answered (101) before this runs, so a refusal is the closing of the connection: for an app
 * that does not run, or a Host or Origin that is not the board's own. A negative result makes the server close it.
 */
static int ws_setup(int ws_socket, struct http_request_ctx *request_ctx, void *user_data)
{
	struct web_slot *slot = user_data;
	const struct multiapp_web_app *app;
	int ret;

	if (!ws_origin_allowed(request_ctx)) {
		return -EACCES;
	}
	app = slot_enter(slot);
	if (app == NULL) {
		return -ESHUTDOWN;
	}
	ret = app->ws_accept != NULL ? app->ws_accept(ws_socket) : -ENOTSUP;
	slot_leave(slot);
	return ret;
}

/*
 * The apps with callbacks: X(identifier, extension name, URL path). The path is not the name (zsdr-web is not a C
 * identifier and its extension may be called otherwise), and it is a literal, so that it joins the resource paths.
 */
#define WEB_APP_SLOTS(X) X(vrt_49_2, "vrt_49_2", "vrt_49_2") X(zsdr_web, "zsdr_web", "zsdr-web")
#define WEB_TEST_SLOTS(X) X(webtest, "webtest", "webtest")

#if defined(CONFIG_MULTIAPP_WEB_TEST)
#define WEB_SLOTS(X) WEB_APP_SLOTS(X) WEB_TEST_SLOTS(X)
#else
#define WEB_SLOTS(X) WEB_APP_SLOTS(X)
#endif

static uint16_t http_port = HTTP_PORT;

#include "app_dns_sd.h"

/* TXT: one key, "path=/" (length byte first) */
APP_DNS_SD_DEFINE(http_sd, "_http", "_tcp", "\x06" "path=/", HTTP_PORT);
/*
 * VITA 49.2 on the command port of vrt_49_2: closed until the extension opens it (multiapp_web_announce_vita49()).
 * TXT: txtvers=1, proto=vita49.2, tx=0 (the web build's vrt_49_2 is receive only, ext/vrt_ext.c asserts it).
 */
APP_DNS_SD_DEFINE(vita49_sd, "_vita49", "_udp", "\x09" "txtvers=1" "\x0e" "proto=vita49.2" "\x04" "tx=0", 0);

void multiapp_web_announce_vita49(uint16_t port)
{
#ifdef CONFIG_MDNS_RESPONDER_DNS_SD
	app_dns_sd_set_port(&vita49_sd, port);
#else
	ARG_UNUSED(port);
#endif
}

/* The page's files: the service's fallback (set up in multiapp_web_start() from usb_disk.c's root). */
static struct http_resource_detail_static_fs page_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_STATIC_FS,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
	},
};

HTTP_SERVICE_DEFINE(web_service, NULL, &http_port, HTTP_CLIENTS, 8, NULL, &page_detail.common, NULL);

#define WEB_SLOT_RESOURCES(id, app_name, url_path)                                                 \
	static struct web_slot slot_##id = {.name = app_name};                                     \
	static struct http_resource_detail_dynamic info_detail_##id = {                            \
		.common = {.type = HTTP_RESOURCE_TYPE_DYNAMIC,                                     \
			   .bitmask_of_supported_http_methods = BIT(HTTP_GET),                     \
			   .content_type = "application/json"},                                    \
		.cb = info_handler,                                                                \
		.user_data = &slot_##id,                                                           \
	};                                                                                         \
	static struct http_resource_detail_dynamic probe_detail_##id = {                           \
		.common = {.type = HTTP_RESOURCE_TYPE_DYNAMIC,                                     \
			   .bitmask_of_supported_http_methods = BIT(HTTP_GET),                     \
			   .content_type = "application/json"},                                    \
		.cb = iq_probe_handler,                                                            \
		.user_data = &slot_##id,                                                           \
	};                                                                                         \
	static struct http_resource_detail_websocket ws_detail_##id = {                            \
		.common = {.type = HTTP_RESOURCE_TYPE_WEBSOCKET,                                   \
			   .bitmask_of_supported_http_methods = BIT(HTTP_GET)},                    \
		.cb = ws_setup,                                                                    \
		.data_buffer = ws_buffer,                                                          \
		.data_buffer_len = sizeof(ws_buffer),                                              \
		.user_data = &slot_##id,                                                           \
	};                                                                                         \
	HTTP_RESOURCE_DEFINE(info_res_##id, web_service, "/" url_path "/info", &info_detail_##id); \
	HTTP_RESOURCE_DEFINE(probe_res_##id, web_service, "/" url_path "/iq", &probe_detail_##id); \
	HTTP_RESOURCE_DEFINE(ws_res_##id, web_service, "/" url_path "/iq", &ws_detail_##id)

#define WEB_SLOT_DEFINE(id, app_name, url_path) WEB_SLOT_RESOURCES(id, app_name, url_path);
WEB_SLOTS(WEB_SLOT_DEFINE)

#define WEB_SLOT_ENTRY(id, app_name, url_path) &slot_##id,
static struct web_slot *const slots[] = {WEB_SLOTS(WEB_SLOT_ENTRY)};

static struct web_slot *slot_find(const char *name)
{
	for (size_t i = 0; i < ARRAY_SIZE(slots); i++) {
		if (strcmp(slots[i]->name, name) == 0) {
			return slots[i];
		}
	}
	return NULL;
}

int multiapp_web_register(const struct multiapp_web_app *app)
{
	struct web_slot *slot = slot_find(app->name);
	int ret = 0;

	if (slot == NULL) {
		return -ENOENT;
	}
	K_SPINLOCK(&slot->lock) {
		if (slot->app != NULL) {
			ret = -EEXIST;
		} else {
			slot->app = app;
		}
	}
	return ret;
}

/* Wait, bounded, until no callback of the slot runs. */
static int slot_wait_idle(struct web_slot *slot)
{
	int64_t deadline_ms = k_uptime_get() + MULTIAPP_WEB_UNREGISTER_TIMEOUT_MS;

	while (slot_running(slot) != 0U) {
		if (k_uptime_get() > deadline_ms) {
			LOG_ERR("%s: a web callback does not return", slot->name);
			return -EBUSY;
		}
		k_msleep(1);
	}
	return 0;
}

int multiapp_web_unregister(const struct multiapp_web_app *app)
{
	struct web_slot *slot = slot_find(app->name);
	int ret = 0;

	if (slot == NULL) {
		return -ENOENT;
	}
	K_SPINLOCK(&slot->lock) {
		if (slot->app == app) {
			slot->app = NULL;
		} else if (slot->app != NULL) {
			ret = -ENOENT;
		}
		/* NULL: the host detached the app before its stop hook ran, nothing left to do. */
	}
	if (ret != 0) {
		return ret;
	}
	return slot_wait_idle(slot);
}

static int web_drop(const char *app_name, bool (*in_ext)(const void *obj, void *ctx), void *ctx,
		    bool warn)
{
	int result = 0;

	for (size_t i = 0; i < ARRAY_SIZE(slots); i++) {
		struct web_slot *slot = slots[i];
		bool dropped = false;

		K_SPINLOCK(&slot->lock) {
			if (slot->app != NULL && in_ext(slot->app, ctx)) {
				slot->app = NULL;
				dropped = true;
			}
		}
		if (dropped && warn) {
			LOG_WRN("%s: its web callbacks were still registered, removed", slot->name);
		}
		/*
		 * An app that unregistered but whose callback did not return in time (slot_wait_idle() gave up) has
		 * no pointer in its slot any more and a callback may still run in its memory.
		 */
		if ((dropped || strcmp(slot->name, app_name) == 0) && slot_wait_idle(slot) != 0) {
			result = -EBUSY;
		}
	}
	return result;
}

int multiapp_web_drop(const char *app_name, bool (*in_ext)(const void *obj, void *ctx), void *ctx)
{
	return web_drop(app_name, in_ext, ctx, true);
}

int multiapp_web_detach(const char *app_name, bool (*in_ext)(const void *obj, void *ctx), void *ctx)
{
	return web_drop(app_name, in_ext, ctx, false);
}

bool multiapp_web_app_in_use(const char *name, char *who, size_t who_size)
{
	struct web_slot *slot = slot_find(name);
	const struct multiapp_web_app *app = slot != NULL ? slot_enter(slot) : NULL;
	bool in_use = false;

	who[0] = '\0';
	if (app == NULL) {
		return false;
	}
	if (app->in_use != NULL) {
		in_use = app->in_use(who, who_size);
	}
	slot_leave(slot);
	return in_use;
}

int multiapp_web_unload_gate(bool close)
{
	return usb_disk_unload_check(close);
}

void multiapp_web_unload_open(void)
{
	usb_disk_unload_reopen();
}

/* ---- GET /apps ---- */

static int apps_handler(struct http_client_ctx *client, enum http_transaction_status status,
			const struct http_request_ctx *request_ctx, struct http_response_ctx *rsp,
			void *user_data)
{
	size_t pos = 0;
	bool first = true;
	int ret = webproto_put_text(apps_body, sizeof(apps_body), &pos, "{\"apps\":[");

	ARG_UNUSED(client);
	ARG_UNUSED(user_data);
	if (status != HTTP_SERVER_REQUEST_DATA_FINAL || reject_host(request_ctx, rsp)) {
		return 0;
	}
	for (size_t i = 0; ret == 0 && i < multiapp_embedded_count; i++) {
		const struct multiapp_embedded *def = &multiapp_embedded[i];
		const struct app_page *page = page_of(def->name);
		char who[WHO_BYTES];
		int last_error;
		enum multiapp_state state;
		bool in_use = false;

		if (def->module) {
			continue;
		}
		state = multiapp_state_of(def->name, &last_error);
		who[0] = '\0';
		if (state == MULTIAPP_RUNNING) {
			in_use = multiapp_web_app_in_use(def->name, who, sizeof(who));
		}
		ret = webproto_put_app(apps_body, sizeof(apps_body), &pos, first, def->name, page->description,
				       page->url, state, in_use, who, last_error);
		first = false;
	}
	if (ret == 0) {
		ret = webproto_put_text(apps_body, sizeof(apps_body), &pos, "]}");
	}
	if (ret != 0) {
		reply_error(rsp, 500, "the list does not fit", NULL);
		return 0;
	}
	reply_bytes(rsp, 200, apps_body, pos);
	return 0;
}

static struct http_resource_detail_dynamic apps_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_DYNAMIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
		.content_type = "application/json",
	},
	.cb = apps_handler,
};
HTTP_RESOURCE_DEFINE(apps_resource, web_service, "/apps", &apps_detail);

#if defined(CONFIG_MULTIAPP_WEB_TEST)
/* GET /wdt_test/http: the HTTP server's thread blocks here for good, as a handler that hangs would (src/watchdog.c). */
static int wdt_test_handler(struct http_client_ctx *client, enum http_transaction_status status,
			    const struct http_request_ctx *request_ctx, struct http_response_ctx *rsp,
			    void *user_data)
{
	ARG_UNUSED(client);
	ARG_UNUSED(request_ctx);
	ARG_UNUSED(rsp);
	ARG_UNUSED(user_data);
	if (status == HTTP_SERVER_REQUEST_DATA_FINAL) {
		k_sleep(K_FOREVER);
	}
	return 0;
}

static struct http_resource_detail_dynamic wdt_test_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_DYNAMIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
		.content_type = "text/plain",
	},
	.cb = wdt_test_handler,
};
HTTP_RESOURCE_DEFINE(wdt_test_resource, web_service, "/wdt_test/http", &wdt_test_detail);
#endif

/* ---- POST /apps/run and /apps/stop ---- */

/* The headers the handlers read (CONFIG_HTTP_SERVER_CAPTURE_HEADER_COUNT in web.conf is the number of them). */
HTTP_SERVER_REGISTER_HEADER_CAPTURE(request_header, WEBPROTO_REQUEST_HEADER);
HTTP_SERVER_REGISTER_HEADER_CAPTURE(host_header, "Host");
HTTP_SERVER_REGISTER_HEADER_CAPTURE(origin_header, "Origin");

/*
 * The request being read. The server lets one client at a time hold a resource (a second one gets a bare 409,
 * http_server_http1.c), but not across resources: a client may be in the middle of /apps/run while another is in
 * /apps/stop. So each of the two resources has its own, and the headers of a request are kept in it from its first
 * callback (the server hands them over only there) to the last.
 */
struct post_state {
	struct webproto_body body;
	bool header_ok;
	bool host_ok;
};

struct post_resource {
	bool run;
	struct post_state post;
};

static void post_begin(struct post_state *post, const struct http_request_ctx *request_ctx)
{
	const char *marker = header_value(request_ctx, WEBPROTO_REQUEST_HEADER);

	memset(post, 0, sizeof(*post));
	post->header_ok = marker != NULL && strcmp(marker, WEBPROTO_REQUEST_HEADER_VALUE) == 0;
	post->host_ok = host_allowed(request_ctx);
}

/* The name of the running app, "" if none. */
static const char *running_name(void)
{
	for (size_t i = 0; i < multiapp_embedded_count; i++) {
		const struct multiapp_embedded *def = &multiapp_embedded[i];

		if (!def->module && multiapp_state_of(def->name, NULL) == MULTIAPP_RUNNING) {
			return def->name;
		}
	}
	return "";
}

static void answer_queue(struct http_response_ctx *rsp, int queued)
{
	if (queued == -EBUSY) {
		reply_error(rsp, 429, "busy with another change, try again", NULL);
	} else if (queued == -ESHUTDOWN) {
		reply_error(rsp, 503, "the board is about to restart, reload the page after it", NULL);
	} else if (queued != 0) {
		reply_error(rsp, 500, "the request was not queued", NULL);
	} else {
		reply_ok(rsp, 202);
	}
}

/*
 * Run @p name: 200 if it runs or starts already, 409 while the app that runs is in use, else queued (202). The job asks
 * again when its turn comes (apps.c): a client may have come in the meantime.
 */
static void act_run(struct http_response_ctx *rsp, const struct webproto_request *request)
{
	enum multiapp_state state = multiapp_state_of(request->app, NULL);
	const char *other = running_name();
	char who[WHO_BYTES];

	if (state == MULTIAPP_RUNNING || state == MULTIAPP_STARTING) {
		reply_ok(rsp, 200);
		return;
	}
	if (other[0] != '\0' &&
	    webproto_run_status(multiapp_web_app_in_use(other, who, sizeof(who)), request->force) == 409) {
		reply_error(rsp, 409, "in use", who);
		return;
	}
	if (multiapp_web_unload_gate(false) != 0) {
		reply_error(rsp, 409, "busy: a command of the running app is not finished", NULL);
		return;
	}
	answer_queue(rsp, multiapp_request_async(request->app, request->force));
}

/*
 * Stop @p name: 200 if it neither runs nor starts, 409 while it is in use, else queued (202), for this app only. A
 * stop during the start waits behind it on the worker (a stop of an app that is no longer there does nothing).
 */
static void act_stop(struct http_response_ctx *rsp, const struct webproto_request *request)
{
	char who[WHO_BYTES];

	if (!webproto_stop_has_work(multiapp_state_of(request->app, NULL))) {
		reply_ok(rsp, 200);
		return;
	}
	if (webproto_run_status(multiapp_web_app_in_use(request->app, who, sizeof(who)), request->force) == 409) {
		reply_error(rsp, 409, "in use", who);
		return;
	}
	if (multiapp_web_unload_gate(false) != 0) {
		reply_error(rsp, 409, "busy: a command of the app is not finished", NULL);
		return;
	}
	answer_queue(rsp, multiapp_stop_async(request->app, request->force));
}

static void act_on_request(struct http_response_ctx *rsp, const struct post_resource *resource)
{
	const struct post_state *post = &resource->post;
	struct webproto_request request;
	const struct multiapp_embedded *def;

	if (!post->host_ok) {
		reply_error(rsp, 403, "the Host header is not this board's address or name", NULL);
	} else if (!post->header_ok) {
		reply_error(rsp, 403, "the request header is missing", NULL);
	} else if (post->body.too_long) {
		reply_error(rsp, 413, "the request is too long", NULL);
	} else if (webproto_parse_request(post->body.text, &request) != 0) {
		reply_error(rsp, 400, "the request is not {\"app\":\"NAME\"}", NULL);
	} else if ((def = multiapp_embedded_find(request.app)) == NULL || def->module) {
		reply_error(rsp, 404, "no such app", NULL);
	} else if (resource->run) {
		act_run(rsp, &request);
	} else {
		act_stop(rsp, &request);
	}
}

static int post_handler(struct http_client_ctx *client, enum http_transaction_status status,
			const struct http_request_ctx *request_ctx, struct http_response_ctx *rsp,
			void *user_data)
{
	struct post_resource *resource = user_data;
	struct post_state *post = &resource->post;

	ARG_UNUSED(client);
	if (status == HTTP_SERVER_REQUEST_DATA_MORE || status == HTTP_SERVER_REQUEST_DATA_FINAL) {
		if (request_ctx->headers_status != HTTP_HEADER_STATUS_NONE) {
			post_begin(post, request_ctx);
		}
		if (request_ctx->data_len != 0U) {
			webproto_body_append(&post->body, (const char *)request_ctx->data, request_ctx->data_len);
		}
	}
	if (status == HTTP_SERVER_REQUEST_DATA_FINAL) {
		act_on_request(rsp, resource);
	}
	return 0;
}

#define POST_RESOURCE(id, path, run_flag)                                                          \
	static struct post_resource id##_post = {.run = (run_flag)};                               \
	static struct http_resource_detail_dynamic id##_detail = {                                 \
		.common = {.type = HTTP_RESOURCE_TYPE_DYNAMIC,                                     \
			   .bitmask_of_supported_http_methods = BIT(HTTP_POST),                    \
			   .content_type = "application/json"},                                    \
		.cb = post_handler,                                                                \
		.user_data = &id##_post,                                                           \
	};                                                                                         \
	HTTP_RESOURCE_DEFINE(id##_resource, web_service, path, &id##_detail)

POST_RESOURCE(run, "/apps/run", true);
POST_RESOURCE(stop, "/apps/stop", false);

/* ---- the page of the list, /vrt_49_2/ and the files of /zsdr-web/ ---- */

static const uint8_t index_page[] = {
#include "multiapp_index.html.gz.inc"
};

static const struct http_header index_headers[] = {{"Content-Encoding", "gzip"}};

/* Long enough for "http://" + the longest hostname (NET_HOSTNAME_MAX_LEN) + ".local/". One client at a time holds "/". */
static char shared_name_location_value[96];
static struct http_header shared_name_location[] = {{"Location", shared_name_location_value}};

/* Whether the 302 to the board's own name is made: the hostname is the network's, never the request's. */
static bool reply_redirect_to_own_name(struct http_response_ctx *rsp)
{
	if (webproto_shared_location(shared_name_location_value, sizeof(shared_name_location_value),
				     net_hostname_get()) < 0) {
		return false;
	}
	rsp->headers = shared_name_location;
	rsp->header_count = ARRAY_SIZE(shared_name_location);
	reply_bytes(rsp, 302, "", 0);
	return true;
}

/*
 * "/": the page of the list. Under the shared name (zsdr.local, which many boards answer) a 302, not a 301 that a
 * browser keeps, to the board's own name, so that the page and its WebSocket stay with the board that answered.
 * Every other path answers a 403 to that name (reject_host()).
 */
static int index_handler(struct http_client_ctx *client, enum http_transaction_status status,
			 const struct http_request_ctx *request_ctx, struct http_response_ctx *rsp,
			 void *user_data)
{
	ARG_UNUSED(client);
	ARG_UNUSED(user_data);
	if (status != HTTP_SERVER_REQUEST_DATA_FINAL) {
		return 0;
	}
	if (webproto_is_shared_name(header_value(request_ctx, "Host")) && reply_redirect_to_own_name(rsp)) {
		return 0;
	}
	rsp->headers = index_headers;
	rsp->header_count = ARRAY_SIZE(index_headers);
	reply_bytes(rsp, 200, index_page, sizeof(index_page));
	return 0;
}

static struct http_resource_detail_dynamic index_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_DYNAMIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
		.content_type = "text/html",
	},
	.cb = index_handler,
};
HTTP_RESOURCE_DEFINE(index_resource, web_service, "/", &index_detail);

static const uint8_t vrt_page[] = {
#include "multiapp_vrt_49_2.html.gz.inc"
};

static struct http_resource_detail_static vrt_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_STATIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
		.content_type = "text/html",
		.content_encoding = "gzip",
	},
	.static_data = vrt_page,
	.static_data_len = sizeof(vrt_page),
};
HTTP_RESOURCE_DEFINE(vrt_resource, web_service, "/vrt_49_2/", &vrt_detail);
/* Without the slash, as /zsdr-web works either way. */
HTTP_RESOURCE_DEFINE(vrt_bare_resource, web_service, "/vrt_49_2", &vrt_detail);

static bool file_exists(const char *path)
{
	struct fs_dirent entry;

	return fs_stat(path, &entry) == 0 && entry.type == FS_DIR_ENTRY_FILE;
}

static bool zsdr_web_page_present(void)
{
	char path[PAGE_PATH_BYTES];

	(void)snprintf(path, sizeof(path), "%s/zsdr-web/index.html", usb_disk_root());
	if (file_exists(path)) {
		return true;
	}
	(void)snprintf(path, sizeof(path), "%s/zsdr-web/index.html.gz", usb_disk_root());
	return file_exists(path);
}

static const struct http_header zsdr_web_location[] = {{"Location", "/zsdr-web/index.html"}};

static int zsdr_web_handler(struct http_client_ctx *client, enum http_transaction_status status,
			    const struct http_request_ctx *request_ctx, struct http_response_ctx *rsp,
			    void *user_data)
{
	static const char missing[] =
		"<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"utf-8\"><title>zsdr-web</title></head><body>"
		"<h1>The zsdr-web page is not on this board</h1><p>Its files belong in the folder www/zsdr-web of the "
		"drive (the flash, or a USB stick). Copy them there and reload this page.</p>"
		"<p><a href=\"/\">Back to the list of apps</a></p></body></html>\n";

	ARG_UNUSED(client);
	ARG_UNUSED(user_data);
	if (status != HTTP_SERVER_REQUEST_DATA_FINAL || reject_host(request_ctx, rsp)) {
		return 0;
	}
	if (zsdr_web_page_present()) {
		rsp->headers = zsdr_web_location;
		rsp->header_count = ARRAY_SIZE(zsdr_web_location);
		reply_bytes(rsp, 302, "", 0);
	} else {
		reply_bytes(rsp, 404, missing, sizeof(missing) - 1U);
	}
	return 0;
}

static struct http_resource_detail_dynamic zsdr_web_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_DYNAMIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
		.content_type = "text/html",
	},
	.cb = zsdr_web_handler,
};
HTTP_RESOURCE_DEFINE(zsdr_web_slash_resource, web_service, "/zsdr-web/", &zsdr_web_detail);
HTTP_RESOURCE_DEFINE(zsdr_web_resource, web_service, "/zsdr-web", &zsdr_web_detail);

HTTP_SERVER_CONTENT_TYPE(wasm, "application/wasm")
HTTP_SERVER_CONTENT_TYPE(json, "application/json")
HTTP_SERVER_CONTENT_TYPE(ico, "image/x-icon")
HTTP_SERVER_CONTENT_TYPE(txt, "text/plain")

uint16_t multiapp_web_port(void)
{
	return http_port;
}

void multiapp_web_start(void)
{
	int err = usb_disk_init(&page_detail.fs_path);

	if (err != 0) {
		LOG_ERR("the drive for the pages did not come up: %d", err);
	}
	err = http_server_start();
	if (err != 0) {
		LOG_ERR("the HTTP server did not start: %d", err);
	}
}
