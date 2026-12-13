/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The S3 receiver of the recorder apps: see app_rx.h.
 */

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#include <zsdr/zsdr.h>
#include <zsdr/zsdr_rx.h>

#include "app_rx.h"
#include "app_shell.h"

#define U(x) ((unsigned int)(x))

#define LEVEL_BURSTS 16U

struct app_rx_state app_rx = {
	.centre_khz = CONFIG_APP_RX_FREQ_MHZ * 1000U,
	.gain = CONFIG_APP_RX_GAIN,
};

int app_parse_khz(const struct shell *sh, const char *text, uint32_t *khz)
{
	uint32_t whole = 0, frac = 0, scale = 100;
	const char *cursor = text;

	if (*cursor < '0' || *cursor > '9') {
		goto bad;
	}
	for (; *cursor >= '0' && *cursor <= '9'; cursor++) {
		whole = whole * 10U + (uint32_t)(*cursor - '0');
		if (whole > 100000U) {
			goto bad;
		}
	}
	if (*cursor == '.') {
		for (cursor++; *cursor >= '0' && *cursor <= '9' && scale > 0U;
		     cursor++, scale /= 10U) {
			frac += scale * (uint32_t)(*cursor - '0');
		}
	}
	if (*cursor != '\0') {
		goto bad;
	}
	*khz = whole * 1000U + frac;
	return 0;
bad:
	shell_error(sh, "bad frequency: %s (MHz, up to 3 decimals)", text);
	return -EINVAL;
}

void app_db_str(char *out, size_t size_bytes, float ratio)
{
	int tenths_db = ratio > 1e-12f ? (int)lroundf(100.0f * log10f(ratio)) : -1200;

	snprintk(out, size_bytes, "%s%d.%d", tenths_db < 0 ? "-" : "", abs(tenths_db) / 10,
		 abs(tenths_db) % 10);
}

int app_rx_set(const struct shell *sh, uint32_t centre_khz, int gain)
{
	uint32_t lo_khz = centre_khz - APP_RX_LO_BELOW_KHZ;
	int ret;

	ret = zsdr_set_freq_offset((int32_t)(lo_khz % 1000U));
	if (ret == 0 || ret == -ERANGE) {
		ret = zsdr_set_freq(lo_khz / 1000U);
	}
	if (ret == -ERANGE) {
		shell_warn(sh, "tuned, but the PLL may not lock there");
	} else if (ret != 0) {
		shell_error(sh, "tune failed: %d (LO %u kHz)", ret, U(lo_khz));
		return ret;
	}
	if (gain != ZSDR_RX_GAIN_AUTO) {
		gain = MIN(gain, zsdr_rx_gain_max());
	}
	ret = zsdr_rx_set_gain(gain);
	if (ret != 0) {
		shell_error(sh, "gain failed: %d", ret);
		return ret;
	}
	app_rx.centre_khz = centre_khz;
	app_rx.gain = gain;
	return 0;
}

int app_rx_up(const struct shell *sh)
{
	int ret;

	if (app_rx.up) {
		return 0;
	}
	ret = zsdr_init();
	if (ret != 0) {
		shell_error(sh, "zsdr_init failed: %d", ret);
		return ret;
	}
	app_rx.up = true;
	return app_rx_set(sh, app_rx.centre_khz, app_rx.gain);
}

int app_rx_tune(const struct shell *sh, size_t argc, char **argv, uint32_t min_khz,
		uint32_t max_khz)
{
	uint32_t khz;
	long gain = app_rx.gain;
	int ret;

	if (app_parse_khz(sh, argv[1], &khz) != 0) {
		return -EINVAL;
	}
	if (khz < min_khz || khz > max_khz) {
		shell_error(sh, "%s MHz is outside %u to %u kHz", argv[1], U(min_khz), U(max_khz));
		return -EINVAL;
	}
	if (argc > 2) {
		if (strcmp(argv[2], "auto") == 0) {
			gain = ZSDR_RX_GAIN_AUTO;
		} else if (app_shell_long(sh, argv[2], 0, 255, &gain) != 0) {
			return -EINVAL;
		}
	}
	ret = app_rx_up(sh);
	if (ret == 0) {
		ret = app_rx_set(sh, khz, (int)gain);
	}
	if (ret == 0) {
		shell_print(sh, "tune: centre_khz=%u gain=%d", U(app_rx.centre_khz), app_rx.gain);
	}
	return ret;
}

int app_rx_level(const struct shell *sh, struct zsdr_iq16 *buf)
{
	uint64_t first_ns;
	int64_t sum_i = 0, sum_q = 0;
	uint64_t sum_sq = 0;
	uint32_t peak_sq = 0, max_abs = 0, sample_count = 0;
	char mean_s[16], peak_s[16];
	float mean_i, mean_q, power;
	int ret;

	ret = app_rx_up(sh);
	if (ret != 0) {
		return ret;
	}
	for (uint32_t burst = 0; burst < LEVEL_BURSTS; burst++) {
		ret = zsdr_rx_capture_iq(ZSDR_RATE_16MSPS, ZSDR_SAMPLES_MAX, buf, &first_ns);
		if (ret != 0) {
			shell_error(sh, "capture failed: %d", ret);
			return ret;
		}
		for (uint32_t k = 0; k < ZSDR_SAMPLES_MAX; k++) {
			int32_t in_i = buf[k].i, in_q = buf[k].q;
			uint32_t power_sq = (uint32_t)(in_i * in_i + in_q * in_q);

			sum_i += in_i;
			sum_q += in_q;
			sum_sq += power_sq;
			peak_sq = MAX(peak_sq, power_sq);
			max_abs = MAX(max_abs, (uint32_t)MAX(abs(in_i), abs(in_q)));
		}
		sample_count += ZSDR_SAMPLES_MAX;
	}
	mean_i = (float)sum_i / (float)sample_count;
	mean_q = (float)sum_q / (float)sample_count;
	/* Power without the DC, against a full scale complex tone (|x| = 512). */
	power = (float)sum_sq / (float)sample_count - (mean_i * mean_i + mean_q * mean_q);
	app_db_str(mean_s, sizeof(mean_s),
		   power / (float)(APP_RX_RAW_FULL_SCALE * APP_RX_RAW_FULL_SCALE));
	app_db_str(peak_s, sizeof(peak_s),
		   (float)peak_sq / (float)(APP_RX_RAW_FULL_SCALE * APP_RX_RAW_FULL_SCALE));
	shell_print(sh, "level: samples=%u mean_dbfs=%s peak_dbfs=%s max_abs=%u of %d clip=%u "
			"dc_i=%d dc_q=%d gain=%d wideband=1",
		    U(sample_count), mean_s, peak_s, U(max_abs), APP_RX_RAW_FULL_SCALE - 1,
		    max_abs >= 511U, (int)mean_i, (int)mean_q, app_rx.gain);
	return 0;
}
