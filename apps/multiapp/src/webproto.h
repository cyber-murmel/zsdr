/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The wire format of the web build's list of apps (src/web.c), as pure functions with no Zephyr in them, so
 * that the host tests compile and run them (tests/host/test_multiapp_webproto.py).
 *
 *   GET  /apps       {"apps":[{"name","description","url","state","in_use","user","error"},...]}
 *                    state: "stopped", "starting", "running" or "stopping"; user: the address of the one
 *                    who uses the running app ("" if nobody); error: what the last start or stop of this
 *                    app ended with, in words ("" if it went well).
 *   POST /apps/run   {"app":"NAME","force":true}   (force is optional, false when absent)
 *   POST /apps/stop  the same body. Both need the header "X-Zsdr-Request: 1" and answer before the work is
 *                    done: 202 accepted (the page polls /apps), 200 already so, 400 broken body, 403 header
 *                    missing, 404 no such app, 409 in use ({"error":"in use","user":"ADDRESS"}) unless force,
 *                    413 body too long, 429 queue full (a 409 without that body is the server's: another client
 *                    holds the resource, try again). Every request needs a Host that is an IP address or one of
 *                    the board's own names (webproto_host_ok), against DNS rebinding: 403 otherwise.
 */

#ifndef MULTIAPP_WEBPROTO_H_
#define MULTIAPP_WEBPROTO_H_

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define WEBPROTO_BODY_MAX 96
#define WEBPROTO_NAME_MAX 24
#define WEBPROTO_REQUEST_HEADER "X-Zsdr-Request"
#define WEBPROTO_REQUEST_HEADER_VALUE "1"

struct webproto_request {
	char app[WEBPROTO_NAME_MAX];
	bool force;
};

/* The names of multiapp_state (src/apps.h), in its order. */
static inline const char *webproto_state_name(int state)
{
	static const char *const names[] = {"stopped", "starting", "running", "stopping"};

	return state >= 0 && state < 4 ? names[state] : "stopped";
}

/*
 * Whether a stop request has something to do in @p state (multiapp_state): the app runs, or its start is queued or
 * under way, in which case the stop waits behind the start on the one worker and ends what that start made.
 */
static inline bool webproto_stop_has_work(int state)
{
	return state == 1 || state == 2;
}

/* An errno of a start or stop in words for the page; "" for 0. */
static inline const char *webproto_error_text(int err)
{
	switch (err) {
	case 0:
		return "";
	case -ENOENT:
		return "no such app";
	case -EBUSY:
		return "something still uses the app, it did not end";
	case -ENOMEM:
		return "not enough memory to load the app";
	case -ENOEXEC:
		return "the app's file is unusable";
	case -EIO:
		return "the app did not start";
	case -ETIMEDOUT:
		return "the app did not end in time";
	case -ETXTBSY:
		return "a disk command (copy, remove, format) is not finished, try again after it";
	case -EADDRINUSE:
		return "a client began to use the app while the change waited, nothing was changed";
	default:
		return "the app could not be started or stopped";
	}
}

static inline bool webproto_name_char_ok(char letter)
{
	bool alpha = (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z');
	bool digit = letter >= '0' && letter <= '9';

	return alpha || digit || letter == '_' || letter == '-' || letter == '.';
}

/* The value after `"key"` and its colon, blanks skipped; NULL if the key is not there. */
static inline const char *webproto_value_of(const char *body, const char *key)
{
	char quoted[16];
	const char *cursor;

	if (snprintf(quoted, sizeof(quoted), "\"%s\"", key) >= (int)sizeof(quoted)) {
		return NULL;
	}
	cursor = strstr(body, quoted);
	if (cursor == NULL) {
		return NULL;
	}
	cursor += strlen(quoted);
	while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r') {
		cursor++;
	}
	if (*cursor != ':') {
		return NULL;
	}
	cursor++;
	while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r') {
		cursor++;
	}
	return cursor;
}

/*
 * The body of a run or stop request (NUL-terminated). 0, or -EINVAL if it is no object with an "app" that
 * is a plain name, or if "force" is neither true nor false.
 */
static inline int webproto_parse_request(const char *body, struct webproto_request *out)
{
	const char *value;
	size_t len = 0;

	memset(out, 0, sizeof(*out));
	while (*body == ' ' || *body == '\t' || *body == '\n' || *body == '\r') {
		body++;
	}
	if (*body != '{') {
		return -EINVAL;
	}
	value = webproto_value_of(body, "app");
	if (value == NULL || *value != '"') {
		return -EINVAL;
	}
	for (value++; *value != '"'; value++, len++) {
		if (len + 1U >= sizeof(out->app) || !webproto_name_char_ok(*value)) {
			return -EINVAL;
		}
		out->app[len] = *value;
	}
	if (len == 0U) {
		return -EINVAL;
	}
	value = webproto_value_of(body, "force");
	if (value == NULL) {
		return 0;
	}
	if (strncmp(value, "true", 4) == 0) {
		out->force = true;
	} else if (strncmp(value, "false", 5) != 0) {
		return -EINVAL;
	}
	return 0;
}

/* Whether @p text is up to @p len characters of an IPv4 address ("192.168.0.2"). */
static inline bool webproto_ipv4_ok(const char *text, size_t len)
{
	size_t groups = 0;
	size_t digits = 0;
	unsigned int value = 0;

	for (size_t idx = 0; idx <= len; idx++) {
		char byte = idx < len ? text[idx] : '.';

		if (byte >= '0' && byte <= '9') {
			value = value * 10U + (unsigned int)(byte - '0');
			digits++;
			if (digits > 3U || value > 255U) {
				return false;
			}
		} else if (byte == '.' && digits > 0U) {
			groups++;
			digits = 0;
			value = 0;
		} else {
			return false;
		}
	}
	return groups == 4U;
}

/* Whether @p text is up to @p len characters of "[...]" with an IPv6 address in it. */
static inline bool webproto_ipv6_ok(const char *text, size_t len)
{
	bool colon = false;

	if (len < 4U || text[0] != '[' || text[len - 1U] != ']') {
		return false;
	}
	for (size_t idx = 1; idx + 1U < len; idx++) {
		char byte = text[idx];
		bool hex = (byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'f') || (byte >= 'A' && byte <= 'F');

		colon = colon || byte == ':';
		if (!hex && byte != ':' && byte != '.') {
			return false;
		}
	}
	return colon;
}

/* Whether @p port is ":" and digits, or nothing. */
static inline bool webproto_port_ok(const char *port)
{
	if (port[0] == '\0') {
		return true;
	}
	if (port[0] != ':' || port[1] == '\0') {
		return false;
	}
	for (size_t idx = 1; port[idx] != '\0'; idx++) {
		if (port[idx] < '0' || port[idx] > '9') {
			return false;
		}
	}
	return true;
}

/* The length of the host name in "name", "name:port" or "[v6]:port", or 0 if it is malformed. */
static inline size_t webproto_host_name_length(const char *host)
{
	const char *colon;

	if (host[0] == '[') {
		const char *close = strchr(host, ']');

		return close != NULL && webproto_port_ok(close + 1) ? (size_t)(close - host) + 1U : 0U;
	}
	colon = strchr(host, ':');
	if (colon == NULL) {
		return strlen(host);
	}
	return strchr(colon + 1, ':') == NULL && webproto_port_ok(colon) ? (size_t)(colon - host) : 0U;
}

/*
 * Whether a request's Host header names this board: an IP address, "localhost", or its own name (the
 * hostname the network publishes, @p own_name, alone or with ".local"), with or without a port. Anything
 * else is a name that a page of another site may have pointed at this address (DNS rebinding).
 */
static inline bool webproto_host_ok(const char *host, const char *own_name)
{
	size_t len;
	size_t own_len = own_name != NULL ? strlen(own_name) : 0U;

	if (host == NULL || host[0] == '\0' || strlen(host) > 80U) {
		return false;
	}
	len = webproto_host_name_length(host);
	if (len == 0U) {
		return false;
	}
	if (webproto_ipv4_ok(host, len) || webproto_ipv6_ok(host, len)) {
		return true;
	}
	if (len == 9U && strncasecmp(host, "localhost", len) == 0) {
		return true;
	}
	if (own_len == 0U) {
		return false;
	}
	return (len == own_len && strncasecmp(host, own_name, len) == 0) ||
	       (len == own_len + 6U && strncasecmp(host, own_name, own_len) == 0 &&
		strncasecmp(host + own_len, ".local", 6U) == 0);
}

/* The name that every board tries to take (CONFIG_MDNS_RESPONDER_SHARED_NAME of the network config, plus ".local"). */
#define WEBPROTO_SHARED_HOST "zsdr.local"

/* The most digits of the counter in "zsdr-<n>.local", which the responder appends when another board has the name. */
#define WEBPROTO_SHARED_SUFFIX_DIGITS 5U

/* Whether host[0..len) is "-<n>": a decimal counter of one to five digits without a leading zero. */
static inline bool webproto_shared_suffix_ok(const char *host, size_t len)
{
	if (len < 2U || len > 1U + WEBPROTO_SHARED_SUFFIX_DIGITS || host[0] != '-' || host[1] < '1' ||
	    host[1] > '9') {
		return false;
	}
	for (size_t idx = 2U; idx < len; idx++) {
		if (host[idx] < '0' || host[idx] > '9') {
			return false;
		}
	}
	return true;
}

/*
 * Whether a request's Host header is the shared name or the one a board took when another had it
 * ("zsdr-2.local", "zsdr-3.local", ...), with or without a port. These names are not own names
 * (webproto_host_ok() refuses them): they only get "/", answered with a redirect to the board's own name, because
 * that name is the one the page and its WebSocket can be reached by without telling boards apart by chance.
 */
static inline bool webproto_is_shared_name(const char *host)
{
	const size_t base_len = sizeof(WEBPROTO_SHARED_HOST) - sizeof(".local");
	const size_t local_len = sizeof(".local") - 1U;
	size_t len;

	if (host == NULL) {
		return false;
	}
	len = webproto_host_name_length(host);
	if (len < base_len + local_len) {
		return false;
	}
	if (strncasecmp(host, WEBPROTO_SHARED_HOST, base_len) != 0 ||
	    strncasecmp(host + len - local_len, ".local", local_len) != 0) {
		return false;
	}
	return len == base_len + local_len ||
	       webproto_shared_suffix_ok(host + base_len, len - base_len - local_len);
}

/* Whether @p name is one DNS label of letters, digits and hyphens, so that it cannot break out of a header value. */
static inline bool webproto_label_ok(const char *name)
{
	if (name == NULL || name[0] == '\0' || name[0] == '-') {
		return false;
	}
	for (size_t idx = 0; name[idx] != '\0'; idx++) {
		char chr = name[idx];
		bool allowed = (chr >= '0' && chr <= '9') || (chr >= 'a' && chr <= 'z') ||
			  (chr >= 'A' && chr <= 'Z') || chr == '-';

		if (!allowed) {
			return false;
		}
	}
	return true;
}

/*
 * The Location of the redirect from the shared name: "http://<own_name>.local/", from the board's own hostname
 * and never from the request. The server is on port 80, so no port is named. Returns the length, -EINVAL if
 * @p own_name is not a host label, -ENOSPC if @p size does not hold it with its end.
 */
static inline int webproto_shared_location(char *buf, size_t size, const char *own_name)
{
	int len;

	if (!webproto_label_ok(own_name)) {
		return -EINVAL;
	}
	len = snprintf(buf, size, "http://%s.local/", own_name);
	return len >= 0 && (size_t)len < size ? len : -ENOSPC;
}

/*
 * Whether a WebSocket upgrade with @p origin may proceed: none (a native tool, no browser) or the same
 * host as the Host header (a page that this board served). A page of another site names its own origin.
 */
static inline bool webproto_origin_ok(const char *origin, const char *host)
{
	const char *rest = origin;

	if (origin == NULL) {
		return true;
	}
	if (host == NULL) {
		return false;
	}
	if (strncasecmp(origin, "http://", 7U) == 0) {
		rest = origin + 7;
	} else if (strncasecmp(origin, "https://", 8U) == 0) {
		rest = origin + 8;
	} else {
		return false;
	}
	return strcasecmp(rest, host) == 0;
}

/*
 * Whether a request may be answered: the Host header names this board, and the server captured every header
 * of it (@p headers_dropped: it dropped one that did not fit, which could have been the Origin).
 */
static inline bool webproto_request_ok(const char *host, const char *own_name, bool headers_dropped)
{
	return !headers_dropped && webproto_host_ok(host, own_name);
}

/* The same for a WebSocket upgrade, which also checks the Origin (missing: a native tool, not a browser). */
static inline bool webproto_upgrade_ok(const char *origin, const char *host, const char *own_name,
				       bool headers_dropped)
{
	return webproto_request_ok(host, own_name, headers_dropped) && webproto_origin_ok(origin, host);
}

/* The HTTP status for a request to run an app while @p other_in_use: 202 or 409. */
static inline int webproto_run_status(bool other_in_use, bool force)
{
	return other_in_use && !force ? 409 : 202;
}

/* @p text as a JSON string (quoted, escaped) at out[*pos]; -ENOSPC if it does not fit. */
static inline int webproto_put_string(char *out, size_t size, size_t *pos, const char *text)
{
	size_t cursor = *pos;

	if (cursor + 3U > size) {
		return -ENOSPC;
	}
	out[cursor++] = '"';
	for (; *text != '\0'; text++) {
		unsigned char byte = (unsigned char)*text;
		char escape[7] = {0};
		size_t escape_len;

		if (byte == '"' || byte == '\\') {
			escape[0] = '\\';
			escape[1] = (char)byte;
		} else if (byte < 0x20U) {
			(void)snprintf(escape, sizeof(escape), "\\u%04x", byte);
		} else {
			escape[0] = (char)byte;
		}
		escape_len = strlen(escape);
		if (cursor + escape_len + 2U > size) {
			return -ENOSPC;
		}
		memcpy(out + cursor, escape, escape_len);
		cursor += escape_len;
	}
	out[cursor++] = '"';
	out[cursor] = '\0';
	*pos = cursor;
	return 0;
}

static inline int webproto_put_text(char *out, size_t size, size_t *pos, const char *text)
{
	size_t len = strlen(text);

	if (*pos + len + 1U > size) {
		return -ENOSPC;
	}
	memcpy(out + *pos, text, len + 1U);
	*pos += len;
	return 0;
}

/* One entry of "apps" at out[*pos] (a comma first when @p first is false). 0 or -ENOSPC. */
static inline int webproto_put_app(char *out, size_t size, size_t *pos, bool first, const char *name,
				   const char *description, const char *url, int state, bool in_use,
				   const char *user, int last_error)
{
	int ret = webproto_put_text(out, size, pos, first ? "{\"name\":" : ",{\"name\":");

	if (ret == 0) {
		ret = webproto_put_string(out, size, pos, name);
	}
	if (ret == 0) {
		ret = webproto_put_text(out, size, pos, ",\"description\":");
	}
	if (ret == 0) {
		ret = webproto_put_string(out, size, pos, description);
	}
	if (ret == 0) {
		ret = webproto_put_text(out, size, pos, ",\"url\":");
	}
	if (ret == 0) {
		ret = webproto_put_string(out, size, pos, url);
	}
	if (ret == 0) {
		ret = webproto_put_text(out, size, pos, ",\"state\":");
	}
	if (ret == 0) {
		ret = webproto_put_string(out, size, pos, webproto_state_name(state));
	}
	if (ret == 0) {
		ret = webproto_put_text(out, size, pos, in_use ? ",\"in_use\":true,\"user\":" : ",\"in_use\":false,\"user\":");
	}
	if (ret == 0) {
		ret = webproto_put_string(out, size, pos, in_use ? user : "");
	}
	if (ret == 0) {
		ret = webproto_put_text(out, size, pos, ",\"error\":");
	}
	if (ret == 0) {
		ret = webproto_put_string(out, size, pos, webproto_error_text(last_error));
	}
	if (ret == 0) {
		ret = webproto_put_text(out, size, pos, "}");
	}
	return ret;
}

/* {"error":TEXT} or, with a user, {"error":TEXT,"user":USER}; the length or -ENOSPC. */
static inline int webproto_error_body(char *out, size_t size, const char *text, const char *user)
{
	size_t pos = 0;
	int ret = webproto_put_text(out, size, &pos, "{\"error\":");

	if (ret == 0) {
		ret = webproto_put_string(out, size, &pos, text);
	}
	if (ret == 0 && user != NULL) {
		ret = webproto_put_text(out, size, &pos, ",\"user\":");
		if (ret == 0) {
			ret = webproto_put_string(out, size, &pos, user);
		}
	}
	if (ret == 0) {
		ret = webproto_put_text(out, size, &pos, "}");
	}
	return ret == 0 ? (int)pos : ret;
}

/* A request body that arrives in pieces: the pieces are joined up to WEBPROTO_BODY_MAX - 1 bytes, then too_long. */
struct webproto_body {
	char text[WEBPROTO_BODY_MAX];
	size_t len;
	bool too_long;
};

static inline void webproto_body_append(struct webproto_body *body, const char *data, size_t len)
{
	if (body->too_long) {
		return;
	}
	if (body->len + len >= sizeof(body->text)) {
		body->too_long = true;
		return;
	}
	memcpy(body->text + body->len, data, len);
	body->len += len;
	body->text[body->len] = '\0';
}

#endif /* MULTIAPP_WEBPROTO_H_ */
