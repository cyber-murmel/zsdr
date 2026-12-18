/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The radio of the browser SDR: the settings the page asks for, and the thread that runs the diag16 ring for them.
 * Every change of a setting is a new generation (its low 8 bits are the epoch of the context packets) and ends the
 * run in progress. The ring's nodes go to the stream (stream.h).
 */

#ifndef ZSDR_WEB_RADIO_H_
#define ZSDR_WEB_RADIO_H_

#include <stdbool.h>
#include <stdint.h>

struct radio_state {
	/** the tuned centre in Hz (the LO's residual included once the radio tuned), else the asked one */
	uint64_t freq_hz;
	uint32_t rate_sps;
	/** gain index, or ZSDR_RX_GAIN_AUTO */
	int gain;
	bool on;
	/** the generation of the settings */
	uint32_t gen;
};

/** zsdr_init() and the radio thread. */
int radio_init(void);

/** Ends the run and the radio thread and joins it; 0, or the join's error (the thread still runs). */
int radio_stop(void);

int radio_gain_max(void);

void radio_get(struct radio_state *state);

/**
 * The window of the 80 MS/s 4+4 bit items, bits [L+3:L] of the receiver's 10, that a start will use with the gain automatic or
 * fixed: L, or 0 when the library chooses it from a burst at the start (a fixed gain) or the build has no 80 MS/s.
 */
int radio_lsb_window(bool agc_gain);

/** radio_lsb_window() for the settings now wanted, 0 when their rate is not the 80 MS/s one: the ack's "lsb". */
int radio_ack_lsb(void);

/** The current generation (changes at once with a setting). */
uint32_t radio_gen(void);

/* Each takes a setting and returns the generation that holds it. */
uint32_t radio_set_freq(uint64_t hz);
uint32_t radio_set_rate(uint32_t sps);
uint32_t radio_set_gain(int gain);
uint32_t radio_set_on(bool on);

/** Samples since boot at `rate` (the time base of the stream). */
uint64_t radio_boot_index(uint32_t rate_sps);

#endif
