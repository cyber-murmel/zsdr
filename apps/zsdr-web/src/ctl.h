/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The text side of the WebSocket: control requests of the browser and the replies. Pure functions
 * (no Zephyr), so that tests/unit/zsdr_web_pack covers them.
 */
#ifndef ZSDR_WEB_CTL_H_
#define ZSDR_WEB_CTL_H_

#include <stddef.h>
#include <stdint.h>

enum ctl_op {
	CTL_TUNE,
	CTL_RATE,
	CTL_GAIN,
	CTL_START,
	CTL_STOP,
};

struct ctl_req {
	enum ctl_op op;
	/** CTL_TUNE: frequency in Hz */
	uint64_t hz;
	/** CTL_RATE: samples per second */
	uint32_t sps;
	/** CTL_GAIN: the gain index, or the automatic gain */
	int gain;
	int gain_auto;
};

/** The one rate whose items are 4+4 bit (one byte a sample), offered where the library has the wide start. */
#define CTL_RATE_4BIT_HZ 80000000U

/** The formats of /info: the 8+8 bit items of every rate, and the 4+4 bit ones of CTL_RATE_4BIT_HZ where it is offered. */
#ifdef CONFIG_ZSDR_DIAG16_WIDE4
#define CTL_FORMATS "\"8+8\",\"4+4\""
#else
#define CTL_FORMATS "\"8+8\""
#endif

/** The rates of /info, in the order it lists them (8+8 bit items: 160 MHz over an even number). */
extern const uint32_t ctl_rates[];
extern const size_t ctl_rates_count;

#define CTL_FREQ_MIN_HZ 2200000000ULL
#define CTL_FREQ_MAX_HZ 2900000000ULL

/**
 * Parse one text frame ({"op":...}). Returns 0, or -EINVAL with *err set to a static message.
 * Values are range checked (tune: 2200..2900 MHz, rate: in ctl_rates, gain: 0..gain_max or auto).
 */
int ctl_parse(const char *text, size_t len, int gain_max, struct ctl_req *out, const char **err);

/**
 * {"op":"ack","epoch":N} and, when @p lsb is above 0, ,"lsb":L (the window [L+3:L] of the 4+4 bit items the start
 * will use). Returns the length written, or -ENOSPC.
 */
int ctl_ack(char *buf, size_t size, uint8_t epoch, int lsb);

/** {"op":"err","msg":"..."} (msg is escaped). Returns the length written, or -ENOSPC. */
int ctl_err(char *buf, size_t size, const char *msg);

/** The body of GET /info, with "lsb" (the window of 4+4 bit items) when @p lsb is above 0. Returns the length written, or -ENOSPC. */
int ctl_info(char *buf, size_t size, const char *board, const char *firmware, int gain_max, int lsb);

#endif
