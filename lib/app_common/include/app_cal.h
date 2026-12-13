/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The crystal correction shell of the apps (app_cal.c): `<root> cal show|run|set|clear`. The app
 * puts app_cal_cmds under its own shell root (`slora cal`, `sflrc cal`), binds the hooks of its
 * receiver with APP_CAL_BIND() and feeds the carrier offsets of the frames it decodes to
 * app_cal_feed().
 */

#ifndef APP_CAL_H_
#define APP_CAL_H_

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>

/* What the app tells the shell about its receiver; every hook may be NULL on an app without one
 * (and APP_CAL_BIND may be left out). `show`, `set` and `clear` work without any; rx_busy_msg
 * NULL gives a default text. `run` needs rx_running, lo_khz and rx_stop, and says so with
 * -ENOTSUP when one is NULL or no ops are bound; rx_needed_msg NULL gives a default text.
 */
struct app_cal_ops {
	/* zsdr_init() has run (the radio comes up on first use). */
	bool (*radio_started)(void);
	/* The live receiver runs: it holds the radio's lock, so a correction cannot be applied. */
	bool (*rx_running)(void);
	/* The receiver's LO in kHz. */
	uint32_t (*lo_khz)(void);
	/* Stop the receiver (`run` stops it before it retunes); 0 when it has stopped. */
	int (*rx_stop)(const struct shell *sh);
	/* The shell's lines when the receiver runs (set, clear) and when it does not (run). */
	const char *rx_busy_msg;
	const char *rx_needed_msg;
};

void app_cal_bind(const struct app_cal_ops *ops);

/* Binds ops at boot: APP_CAL_BIND(&my_ops) once at file scope. */
#define APP_CAL_BIND(ops)                                                                          \
	static int app_cal_bind_init(void)                                                         \
	{                                                                                          \
		app_cal_bind(ops);                                                                 \
		return 0;                                                                          \
	}                                                                                          \
	SYS_INIT(app_cal_bind_init, APPLICATION, 0)

/* The `cal` subcommands. `run` needs CONFIG_ZSDR_APP_CAL_RUN and the hooks of a receiver. */
extern const union shell_cmd_entry app_cal_cmds;

#if IS_ENABLED(CONFIG_ZSDR_APP_CAL_RUN)
/* A frame with a good CRC was decoded, carrier offset in Hz (PHY thread). */
void app_cal_feed(float cfo_hz);
#endif

#endif /* APP_CAL_H_ */
