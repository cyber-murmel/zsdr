/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The S3 receiver of the recorder apps (lora, flrc): its centre and gain, the shell's
 * frequency parsing and the `tune` and `level` commands. The app's Kconfig sets the start
 * values, CONFIG_APP_RX_FREQ_MHZ and CONFIG_APP_RX_GAIN.
 */

#ifndef APP_RX_H_
#define APP_RX_H_

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/shell/shell.h>

#include <zsdr/zsdr.h>

/* The LO's distance below the stream's centre (the fs/4 mix). */
#define APP_RX_LO_BELOW_KHZ 4000U

/* Full scale of the raw 10 bit samples. */
#define APP_RX_RAW_FULL_SCALE 512

/* The receiver as `tune` left it; up once zsdr_init() has run. */
struct app_rx_state {
	bool up;
	uint32_t centre_khz;
	int gain;
};

extern struct app_rx_state app_rx;

/* A frequency in MHz, "2425" or "2425.5" (up to three decimals), as kHz. */
int app_parse_khz(const struct shell *sh, const char *text, uint32_t *khz);

/* "dB" of a power ratio in tenths, as text (no float printf in the build). */
void app_db_str(char *out, size_t size_bytes, float ratio);

/* Tune the LO for a centre and set the gain; the state follows. */
int app_rx_set(const struct shell *sh, uint32_t centre_khz, int gain);

/* Bring the radio up on first use, at the start values. */
int app_rx_up(const struct shell *sh);

/* `tune <MHz> [gain|auto]` with the centre in [min_khz, max_khz]. */
int app_rx_tune(const struct shell *sh, size_t argc, char **argv, uint32_t min_khz,
		uint32_t max_khz);

/* `level`: raw samples at 16 MS/s into buf (ZSDR_SAMPLES_MAX of them), mean and peak power. */
int app_rx_level(const struct shell *sh, struct zsdr_iq16 *buf);

#endif /* APP_RX_H_ */
