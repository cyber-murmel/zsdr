/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file
 * What an app gives the web build's HTTP server (src/web.c). The host owns every HTTP resource, the
 * port, the sockets of the clients and the page of apps; an app only registers callbacks while it
 * runs and removes them at its stop.
 *
 * The host serves, for an app called NAME that is registered:
 *   GET /NAME/info  the JSON of @c info, 200 (or 503 while no callbacks are registered)
 *   GET /NAME/iq    a WebSocket upgrade, handed to @c ws_accept. An upgrade is answered 101 before the host looks
 *                   at the app: while the app is not registered (or its Host or Origin is not the board's own) the
 *                   connection is closed right after the 101. A plain GET of this path answers 503 (not
 *                   registered) or 400.
 * The paths exist for the apps the host knows (web.c); any other app name is a 404.
 *
 * A callback runs on a thread of the HTTP server, so it must not block for long. The host counts the
 * callbacks that run: multiapp_web_unregister() waits until none of this app's does, then returns, and
 * after that no callback of the app is running or will run, so the stop hook may free what they use.
 * The host never calls a callback of an app that is not registered. Before an app's stop hook runs the host
 * removes its callbacks itself and waits for the running ones, so the hook finds none running and
 * multiapp_web_unregister() returns 0 at once (-ENOENT only for another app's registration).
 *
 * A callback, a shell command of an app and a stop hook must not start or stop an app: multiapp_request(),
 * multiapp_stop() and their async forms return -EDEADLK from there (the unload they would start waits for the
 * caller to return), instead of recursing. An app that wants another app started does so from a thread of its
 * own, which is not inside a callback.
 */

#ifndef MULTIAPP_WEB_H_
#define MULTIAPP_WEB_H_

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

struct multiapp_web_app {
	/** The app's name as in "multiapp list". */
	const char *name;
	/** Write the JSON of GET /NAME/info into @p buffer; the length, or a negative errno. May be NULL. */
	int (*info)(char *buffer, size_t size);
	/**
	 * A WebSocket client arrived, @p ws_socket is its (upgraded) socket. The app owns it from a return
	 * of 0, and closes it (zsock_close). On an error the host closes it. May be NULL.
	 */
	int (*ws_accept)(int ws_socket);
	/**
	 * Whether a client is using the app now; if so, write who (its address) into @p who. The page of
	 * apps asks before it stops an app that is in use. May be NULL (never in use).
	 */
	bool (*in_use)(char *who, size_t size);
};

/** Register the callbacks of the running app. -EEXIST if the name is registered, -ENOENT if the host has no
 * resources for the name. */
int multiapp_web_register(const struct multiapp_web_app *app);

/** Remove them, once none of them runs. -EBUSY after MULTIAPP_WEB_UNREGISTER_TIMEOUT_MS: the stop fails then. */
int multiapp_web_unregister(const struct multiapp_web_app *app);

/**
 * Announce the VITA 49.2 stream over DNS-SD (_vita49._udp) on UDP @p port, or stop announcing it with 0. Only
 * vrt_49_2 calls it: once its control port is bound, and at the start of its stop before the socket closes. The host
 * owns the record (a loaded extension cannot add one); without the DNS-SD responder the call does nothing.
 */
void multiapp_web_announce_vita49(uint16_t port);

#define MULTIAPP_WEB_UNREGISTER_TIMEOUT_MS 3000

#endif /* MULTIAPP_WEB_H_ */
