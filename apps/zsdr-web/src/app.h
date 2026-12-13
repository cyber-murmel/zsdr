/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The browser SDR without its HTTP service: the radio, the stream and the ring. The standalone image (main.c) puts an
 * HTTP server in front of it, the multiapp host's extension (ext_main.c) gives the host's server its callbacks.
 */

#ifndef ZSDR_WEB_APP_H_
#define ZSDR_WEB_APP_H_

#include <stdbool.h>
#include <stddef.h>

/** Starts the radio thread and builds the JSON of /info; -errno when there is no radio (info still works). */
int zsdr_web_start(void);

/** The JSON of /info into `buffer`: its length, or -ENOSPC. */
int zsdr_web_info(char *buffer, size_t size);

/** The upgraded socket of a client of /iq: 0 and the stream owns it, else the caller closes it. */
int zsdr_web_accept(int ws_socket);

/** Whether a client holds the stream; its address in `who`. */
bool zsdr_web_in_use(char *who, size_t size);

/**
 * Ends the client, the threads of the stream, the radio and the ring and joins them, removes the receive hook; no
 * client is accepted from the call on. 0, or the first error (the app still runs in part: the caller must not free it).
 */
int zsdr_web_stop(void);

#endif
