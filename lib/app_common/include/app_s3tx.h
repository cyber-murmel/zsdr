/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The S3 as a transmitter of rendered frames (app_s3tx.c): a sample source (a modulator) feeds the
 * zsdr gapless ring at 5 MS/s (40 MS/s / 8, interpolated to the DAC). One frame is one transmission:
 * the stream starts, the ring is primed with zeros, the frame follows, then zeros, and the stream
 * stops, so the radio is back to receive between frames.
 *
 * Safety: the engine sets the transmit gain step before every frame, reads it back and refuses to go
 * on when it differs or exceeds the app's limit (struct app_s3tx.gain_max).
 *
 * The renderer runs in the shell's thread at a raised priority (no extra stack: internal RAM is
 * full on the XIAO), not pinned; the DAC's leading filler is on CPU 1, and the live receiver is off.
 */

#ifndef APP_S3TX_H_
#define APP_S3TX_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>

#include <zsdr/zsdr.h>

/* A usual input rate of the stream (struct app_s3tx_stream.rate_hz): 40 MS/s over 8, one of the
 * integer divisors of the DAC rate.
 */
#define APP_S3TX_RATE_HZ 5000000U
/* Samples rendered and written at a time: the least size of the chunk buffer the app provides. */
#define APP_S3TX_CHUNK_SAMPLES 512U

/* The modulator the engine plays; cfg is the app's own settings struct, passed through. */
struct app_s3tx_source {
	/* Encode the payload; the number of samples of the whole frame, or a negative errno. */
	int (*init)(void *state, const void *cfg, const uint8_t *payload, size_t len);
	/* Up to n samples of the frame into out; fewer than n at its end, 0 on a failure. */
	size_t (*render)(void *state, struct zsdr_iq16 *out, size_t n);
	/* The modulator's state, in the app's memory (PSRAM, it is read at every sample). */
	void *state;
};

/* What the app lends the engine: the radio's owner hooks, the buffers, the gain limit. */
struct app_s3tx {
	const struct app_s3tx_source *source;
	/* The live receiver holds the ring. */
	bool (*rx_running)(void);
	/* What the shell says when it does (and how to stop it). */
	const char *rx_busy_msg;
	/* The radio is up at its first use. */
	int (*radio_up)(const struct shell *sh);
	/* The receiver's centre and gain after a transmission has moved the LO. */
	int (*radio_restore)(const struct shell *sh);
	/* The zeros and the live-rendered frame pass through it; chunk_samples is its size, at least
	 * APP_S3TX_CHUNK_SAMPLES (checked at claim and transmit: -EINVAL).
	 */
	struct zsdr_iq16 *chunk;
	size_t chunk_samples;
	/* A frame of at most prerender_samples is rendered into prerender before the radio is on. */
	struct zsdr_iq16 *prerender;
	size_t prerender_samples;
	/* The largest TX power step, and the Kconfig symbol that sets it for the message. */
	int gain_max;
	const char *gain_max_name;
};

/* Where one transmission goes: the whole MHz of the LO, the step and the sample rate. The rate
 * belongs here (not to the engine) because it is a property of the modulation the app has set
 * up for this frame, like the LO; the lead, tail and playout deadline follow from it.
 */
struct app_s3tx_stream {
	uint32_t lo_mhz;
	/* Input rate in Hz, at least 1 kS/s; one of the DAC's integer divisors, e.g. APP_S3TX_RATE_HZ. */
	uint32_t rate_hz;
	int gain;
};

struct app_s3tx_result {
	size_t samples;
	uint32_t late;
	uint32_t dropped;
	bool prerendered;
};

/* A transmission or the benchmark runs (the live receiver refuses to start meanwhile). */
bool app_s3tx_busy(void);

/* The transmitter alone (no radio), at the raised priority; release with app_s3tx_release(). */
int app_s3tx_claim(const struct shell *sh, const struct app_s3tx *eng);
void app_s3tx_release(void);

/* The radio up and the transmitter claimed; release with app_s3tx_release_radio(). */
int app_s3tx_claim_radio(const struct shell *sh, const struct app_s3tx *eng);
void app_s3tx_release_radio(const struct shell *sh, const struct app_s3tx *eng);

/* One frame, one transmission (claimed first); cfg goes to source->init(). */
int app_s3tx_transmit(const struct shell *sh, const struct app_s3tx *eng,
		      const struct app_s3tx_stream *stream, const void *cfg, const uint8_t *payload,
		      size_t len, struct app_s3tx_result *result);

/* Render one whole frame into the chunk, timing the renderer alone: cycles and samples are added to. */
int app_s3tx_bench_frame(const struct app_s3tx *eng, const void *cfg, const uint8_t *payload,
			 size_t len, uint64_t *cycles, uint64_t *samples);

/* The TX LO's PLL residual latched at the end of the last transmission; false before the first
 * one and after a failed one.
 */
bool app_s3tx_lo_residual(int32_t *residual_hz);

/* Print one transmission's line ("TX <seq> ok ..."). */
void app_s3tx_print_result(const struct shell *sh, unsigned int seq, int ret,
			   const struct app_s3tx_result *result);

/* Shell handler of a `dac` subcommand: the DAC player's statistics of the last frame. */
int app_s3tx_cmd_dac(const struct shell *sh, size_t argc, char **argv);

#endif /* APP_S3TX_H_ */
