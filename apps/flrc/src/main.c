/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The SX1280 in its FLRC, GFSK and BLE packet modes (drivers/lora/sx128x, <zsdr/sx128x_modes.h>)
 * as a reference transmitter and receiver, and the ESP32-S3's own Wi-Fi receiver as a raw IQ
 * recorder of what the SX1280 sends. The shell root is `sflrc`. The SX1280 commands exist only
 * on a board with the lora0 alias (the T3-S3); the receiver commands run on any ESP32-S3.
 * The S3 transmits only through `sflrc tx` (s3tx.c); the SX1280's power is the fixed
 * CONFIG_APP_SX_POWER_DBM.
 */

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/app_version.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#include <zsdr/zsdr.h>
#include <zsdr/zsdr_place.h>
#include <zsdr/zsdr_rx.h>

#include "app_cal.h"
#include "app_cpu.h"
#include "app_rx.h"
#include "app_shell.h"
#include "app_usb.h"
#include "cal.h"
#include "rx.h"
#include "s3tx.h"

#define U(x) ((unsigned int)(x))

/* The SX1280 parts exist only on a board with the lora0 alias (the T3-S3). */
#define HAS_SX DT_HAS_ALIAS(lora0)

#if HAS_SX
#include <zephyr/drivers/lora.h>
#include <zsdr/lora_sx128x.h>
#include <zsdr/sx128x_modes.h>

#define LORA_NODE DT_ALIAS(lora0)
#endif

/* The ISM band the S3 and the SX1280 are allowed to be tuned in, kHz. */
#define BAND_MIN_KHZ 2400000U
#define BAND_MAX_KHZ 2500000U
/* Full scale of the raw 10 bit samples. */
#define RAW_FULL_SCALE APP_RX_RAW_FULL_SCALE
#define CAP_BYTES      ((size_t)CONFIG_APP_CAP_KB * 1024U)
/* Hex payloads of `sx send` fit the shell's line (CONFIG_SHELL_CMD_BUFF_SIZE). */
#define SHELL_PAYLOAD_MAX 120U
#define RX_WAIT_MAX_MS    600000
/* Frames `sx rxn` tells apart (the sequence number of the counting payload). */
#define RXN_MAX           1000

/* `cap` takes ZSDR_SAMPLES_MAX samples of 4 bytes. */
BUILD_ASSERT(CAP_BYTES >= 4U * ZSDR_SAMPLES_MAX, "capture buffer smaller than a burst");

ZSDR_BUF_DEFINE(BULK, uint8_t, cap_buf, [CAP_BYTES], 32, NONE);

/* The last `cap`, for `cap dump`. */
static struct {
	uint32_t samples;
	uint32_t rate_hz;
} last_cap;

/* ---- Parsing ---- */

bool flrc_app_radio_started(void)
{
	return app_rx.up;
}

/* sflrc tune <MHz> [gain|auto] */
static int cmd_tune(const struct shell *sh, size_t argc, char **argv)
{
	if (flrc_rx_running()) {
		shell_error(sh, "the live receiver runs: sflrc rx stop");
		return -EBUSY;
	}
	return app_rx_tune(sh, argc, argv, BAND_MIN_KHZ, BAND_MAX_KHZ);
}

/* sflrc level: raw 10 bit samples at 16 MS/s over some milliseconds. */
static int cmd_level(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	if (flrc_rx_running()) {
		shell_error(sh, "the live receiver runs: sflrc rx stop");
		return -EBUSY;
	}
	return app_rx_level(sh, (struct zsdr_iq16 *)(void *)cap_buf);
}

/* sflrc cap <n_samples> <rate 16|40|80> [dump]: one raw burst, 16 bit I and Q. */
static int cmd_cap(const struct shell *sh, size_t argc, char **argv)
{
	static const struct {
		long msps;
		enum zsdr_rate rate;
	} rates[] = {{16, ZSDR_RATE_16MSPS}, {40, ZSDR_RATE_40MSPS}, {80, ZSDR_RATE_80MSPS}};
	struct zsdr_iq16 *raw_iq = (struct zsdr_iq16 *)(void *)cap_buf;
	enum zsdr_rate rate = ZSDR_RATE_16MSPS;
	bool dump = argc > 3;
	uint64_t first_ns;
	uint64_t sum_sq = 0;
	uint32_t peak = 0;
	long count, msps;
	char mean_s[16];
	bool found = false;
	int ret;

	if (app_shell_long(sh, argv[1], ZSDR_SAMPLES_MIN, ZSDR_SAMPLES_MAX, &count) != 0 ||
	    app_shell_long(sh, argv[2], 1, 1000, &msps) != 0) {
		return -EINVAL;
	}
	for (size_t idx = 0; idx < ARRAY_SIZE(rates); idx++) {
		if (rates[idx].msps == msps) {
			rate = rates[idx].rate;
			found = true;
		}
	}
	if (!found || (dump && strcmp(argv[3], "dump") != 0)) {
		shell_error(sh, "usage: sflrc cap <n_samples> <16|40|80 MS/s> [dump]");
		return -EINVAL;
	}
	if (flrc_rx_running()) {
		shell_error(sh, "the live receiver runs: sflrc rx stop");
		return -EBUSY;
	}
	ret = app_rx_up(sh);
	if (ret != 0) {
		return ret;
	}
	ret = zsdr_rx_capture_iq(rate, (size_t)count, raw_iq, &first_ns);
	if (ret != 0) {
		shell_error(sh, "capture failed: %d", ret);
		return ret;
	}
	last_cap.samples = (uint32_t)count;
	last_cap.rate_hz = zsdr_rx_rate_hz(rate);
	for (uint32_t k = 0; k < last_cap.samples; k++) {
		int32_t in_i = raw_iq[k].i, in_q = raw_iq[k].q;

		sum_sq += (uint32_t)(in_i * in_i + in_q * in_q);
		peak = MAX(peak, (uint32_t)MAX(abs(in_i), abs(in_q)));
	}
	app_db_str(mean_s, sizeof(mean_s),
	       (float)sum_sq / (float)last_cap.samples / ((float)RAW_FULL_SCALE * RAW_FULL_SCALE));
	shell_print(sh, "cap: samples=%u rate=%u centre_khz=%u gain=%d first_ns=%llu peak=%u of %d "
			"mean_dbfs=%s crc=0x%08x",
		    U(last_cap.samples), U(last_cap.rate_hz), U(app_rx.centre_khz), app_rx.gain,
		    (unsigned long long)first_ns, U(peak), RAW_FULL_SCALE - 1, mean_s,
		    U(crc32_ieee(cap_buf, last_cap.samples * 4U)));
	if (dump) {
		/* One sample a word, I in the low half, 8 hex digits, 8 words a line. */
		for (uint32_t k = 0; k < last_cap.samples; k++) {
			shell_fprintf(sh, SHELL_NORMAL, "%04x%04x%c", (uint16_t)raw_iq[k].q,
				      (uint16_t)raw_iq[k].i, (k & 7U) == 7U ? '\n' : ' ');
		}
		shell_print(sh, "");
	}
	return 0;
}

#if HAS_SX
/* ---- SX1280 ---- */

enum sx_mode_sel {
	SEL_FLRC,
	SEL_GFSK,
	SEL_BLE,
};

static const char *const sel_name[] = {"flrc", "gfsk", "ble"};

/* The mode configurations as `sx cfg` left them; the chip has the selected one once ready. */
static struct {
	bool ready;
	enum sx_mode_sel sel;
	uint32_t freq_khz;
	struct sx128x_flrc_cfg flrc;
	struct sx128x_gfsk_cfg gfsk;
	struct sx128x_ble_cfg ble;
} sx;

static const struct device *const lora = DEVICE_DT_GET(LORA_NODE);

static uint8_t frame[SX128X_MODE_MAX_FRAME];

/* A frequency that lies in the band, kHz. */
static int parse_band_khz(const struct shell *sh, const char *text, uint32_t *khz)
{
	if (app_parse_khz(sh, text, khz) != 0) {
		return -EINVAL;
	}
	if (*khz < BAND_MIN_KHZ || *khz > BAND_MAX_KHZ) {
		shell_error(sh, "%s MHz is outside %u to %u MHz", text, U(BAND_MIN_KHZ / 1000U),
			    U(BAND_MAX_KHZ / 1000U));
		return -EINVAL;
	}
	return 0;
}

struct name_val {
	const char *name;
	int value;
};

/* A word of a table into *out; -EINVAL (printed) for an unknown one. */
static int pick(const struct shell *sh, const char *key, const char *word,
		const struct name_val *table, size_t count, int *out)
{
	for (size_t idx = 0; idx < count; idx++) {
		if (strcmp(table[idx].name, word) == 0) {
			*out = table[idx].value;
			return 0;
		}
	}
	shell_error(sh, "bad %s: %s (", key, word);
	for (size_t idx = 0; idx < count; idx++) {
		shell_fprintf(sh, SHELL_ERROR, "%s%s", idx > 0U ? " " : "", table[idx].name);
	}
	shell_error(sh, ")");
	return -EINVAL;
}

#define PICK(sh, key, word, table, out) pick(sh, key, word, table, ARRAY_SIZE(table), out)

static const struct name_val bt_names[] = {
	{"off", SX128X_BT_OFF}, {"0.5", SX128X_BT_0_5}, {"1.0", SX128X_BT_1_0}};
static const struct name_val header_names[] = {
	{"fixed", SX128X_HEADER_FIXED}, {"var", SX128X_HEADER_VARIABLE}};
static const struct name_val flrc_rates[] = {
	{"1300", SX128X_FLRC_BR_1300_BW_1200}, {"1040", SX128X_FLRC_BR_1040_BW_1200},
	{"650", SX128X_FLRC_BR_650_BW_600},    {"520", SX128X_FLRC_BR_520_BW_600},
	{"325", SX128X_FLRC_BR_325_BW_300},    {"260", SX128X_FLRC_BR_260_BW_300}};
static const struct name_val flrc_crs[] = {
	{"1/2", SX128X_FLRC_CR_1_2}, {"3/4", SX128X_FLRC_CR_3_4}, {"1/1", SX128X_FLRC_CR_1_0}};
static const struct name_val gfsk_rates[] = {
	{"2000_2400", SX128X_GFSK_BR_2000_BW_2400}, {"1600_2400", SX128X_GFSK_BR_1600_BW_2400},
	{"1000_2400", SX128X_GFSK_BR_1000_BW_2400}, {"1000_1200", SX128X_GFSK_BR_1000_BW_1200},
	{"800_2400", SX128X_GFSK_BR_800_BW_2400},   {"800_1200", SX128X_GFSK_BR_800_BW_1200},
	{"500_1200", SX128X_GFSK_BR_500_BW_1200},   {"500_600", SX128X_GFSK_BR_500_BW_600},
	{"400_1200", SX128X_GFSK_BR_400_BW_1200},   {"400_600", SX128X_GFSK_BR_400_BW_600},
	{"250_600", SX128X_GFSK_BR_250_BW_600},     {"250_300", SX128X_GFSK_BR_250_BW_300},
	{"125_300", SX128X_GFSK_BR_125_BW_300}};
static const struct name_val ble_states[] = {
	{"31", SX128X_BLE_PAYLOAD_MAX_31}, {"37", SX128X_BLE_PAYLOAD_MAX_37},
	{"255", SX128X_BLE_PAYLOAD_MAX_255}, {"test", SX128X_BLE_TX_TEST_MODE}};
/* Index is the register value: 0.35, then 0.5 to 4.0 in steps of 0.25. */
static const struct name_val mod_indices[] = {
	{"0.35", SX128X_MOD_IND_0_35}, {"0.5", SX128X_MOD_IND_0_50},
	{"0.75", SX128X_MOD_IND_0_75}, {"1.0", SX128X_MOD_IND_1_00},
	{"1.25", SX128X_MOD_IND_1_25}, {"1.5", SX128X_MOD_IND_1_50},
	{"1.75", SX128X_MOD_IND_1_75}, {"2.0", SX128X_MOD_IND_2_00},
	{"2.25", SX128X_MOD_IND_2_25}, {"2.5", SX128X_MOD_IND_2_50},
	{"2.75", SX128X_MOD_IND_2_75}, {"3.0", SX128X_MOD_IND_3_00},
	{"3.25", SX128X_MOD_IND_3_25}, {"3.5", SX128X_MOD_IND_3_50},
	{"3.75", SX128X_MOD_IND_3_75}, {"4.0", SX128X_MOD_IND_4_00}};

/* A hex word of up to max_digits digits into *out. */
static int parse_word(const struct shell *sh, const char *key, const char *text,
		      size_t max_digits, uint32_t *out)
{
	char *end;
	unsigned long parsed;

	if (*text == '\0' || strlen(text) > max_digits) {
		goto bad;
	}
	parsed = strtoul(text, &end, 16);
	if (*end != '\0') {
		goto bad;
	}
	*out = (uint32_t)parsed;
	return 0;
bad:
	shell_error(sh, "bad %s: %s (up to %u hex digits)", key, text, U(max_digits));
	return -EINVAL;
}

/* A number in [min, max]. */
static int parse_num(const struct shell *sh, const char *key, const char *text, long min,
		     long max, long *out)
{
	if (app_shell_long(sh, text, min, max, out) != 0) {
		shell_error(sh, "for %s", key);
		return -EINVAL;
	}
	return 0;
}

/* Hex bytes, 1 to 5, as a GFSK sync word. */
static int parse_gfsk_sync(const struct shell *sh, const char *text, struct sx128x_gfsk_cfg *cfg)
{
	size_t digits = strlen(text);
	uint8_t bytes[5];

	if (digits == 0U || (digits & 1U) != 0U || digits > 10U ||
	    hex2bin(text, digits, bytes, sizeof(bytes)) != digits / 2U) {
		shell_error(sh, "bad sync: %s (2 to 10 hex digits, whole bytes)", text);
		return -EINVAL;
	}
	cfg->sync_len = (uint8_t)(digits / 2U);
	memset(cfg->sync_word[0], 0, sizeof(cfg->sync_word[0]));
	memcpy(cfg->sync_word[0], bytes, digits / 2U);
	return 0;
}

/* The keys of every mode that mean the same: returns 1 when handled, 0 when not, <0 on error. */
static int common_key(const struct shell *sh, const char *key, const char *val,
		      enum sx128x_bt *bt_out, enum sx128x_header *header_out)
{
	int pick_val;

	if (strcmp(key, "freq") == 0) {
		return parse_band_khz(sh, val, &sx.freq_khz) == 0 ? 1 : -EINVAL;
	}
	if (bt_out != NULL && strcmp(key, "bt") == 0) {
		if (PICK(sh, key, val, bt_names, &pick_val) != 0) {
			return -EINVAL;
		}
		*bt_out = (enum sx128x_bt)pick_val;
		return 1;
	}
	if (header_out != NULL && strcmp(key, "hdr") == 0) {
		if (PICK(sh, key, val, header_names, &pick_val) != 0) {
			return -EINVAL;
		}
		*header_out = (enum sx128x_header)pick_val;
		return 1;
	}
	return 0;
}

/* Keys that take a number or a word, flrc. */
static int flrc_key(const struct shell *sh, const char *key, const char *val)
{
	struct sx128x_flrc_cfg *cfg = &sx.flrc;
	uint32_t word;
	long num;
	int pick_val;

	if (strcmp(key, "rate") == 0) {
		if (PICK(sh, key, val, flrc_rates, &pick_val) != 0) {
			return -EINVAL;
		}
		cfg->rate = (enum sx128x_flrc_rate)pick_val;
	} else if (strcmp(key, "cr") == 0) {
		if (PICK(sh, key, val, flrc_crs, &pick_val) != 0) {
			return -EINVAL;
		}
		cfg->cr = (enum sx128x_flrc_cr)pick_val;
	} else if (strcmp(key, "pre") == 0) {
		/* AGC preamble bits, 8 to 32 in steps of 4. */
		if (parse_num(sh, key, val, 8, 32, &num) != 0 || num % 4 != 0) {
			shell_error(sh, "pre: 8 to 32, a multiple of 4");
			return -EINVAL;
		}
		cfg->agc_preamble = (enum sx128x_flrc_preamble)(((num - 4) / 4) << 4);
	} else if (strcmp(key, "sync") == 0) {
		if (parse_word(sh, key, val, 8, &word) != 0) {
			return -EINVAL;
		}
		cfg->sync_word_32 = true;
		cfg->sync_word[0] = word;
		cfg->sync_match = SX128X_SYNC_MATCH_1;
	} else if (strcmp(key, "nosync") == 0) {
		cfg->sync_word_32 = false;
		cfg->sync_match = 0;
	} else if (strcmp(key, "tol") == 0) {
		if (parse_num(sh, key, val, 0, 15, &num) != 0) {
			return -EINVAL;
		}
		cfg->sync_tolerance_set = true;
		cfg->sync_tolerance = (uint8_t)num;
	} else if (strcmp(key, "crc") == 0) {
		/* The raw code of the CRC field: 0 off, 1 to 3 for 2 to 4 bytes (measured on air). */
		if (parse_num(sh, key, val, 0, 3, &num) != 0) {
			return -EINVAL;
		}
		cfg->crc = (enum sx128x_flrc_crc)(num << 4);
	} else if (strcmp(key, "len") == 0) {
		if (parse_num(sh, key, val, 0, 255, &num) != 0) {
			return -EINVAL;
		}
		cfg->payload_len = (uint8_t)num;
	} else {
		return 0;
	}
	return 1;
}

/* gfsk */
static int gfsk_key(const struct shell *sh, const char *key, const char *val)
{
	struct sx128x_gfsk_cfg *cfg = &sx.gfsk;
	long num;
	int pick_val;

	if (strcmp(key, "rate") == 0) {
		if (PICK(sh, key, val, gfsk_rates, &pick_val) != 0) {
			return -EINVAL;
		}
		cfg->rate = (enum sx128x_gfsk_rate)pick_val;
	} else if (strcmp(key, "mi") == 0) {
		if (PICK(sh, key, val, mod_indices, &pick_val) != 0) {
			return -EINVAL;
		}
		cfg->mod_index = (enum sx128x_mod_index)pick_val;
	} else if (strcmp(key, "pre") == 0) {
		if (parse_num(sh, key, val, 4, 32, &num) != 0) {
			return -EINVAL;
		}
		cfg->preamble_bits = (uint8_t)num;
	} else if (strcmp(key, "sync") == 0) {
		if (parse_gfsk_sync(sh, val, cfg) != 0) {
			return -EINVAL;
		}
		cfg->sync_match = SX128X_SYNC_MATCH_1;
	} else if (strcmp(key, "nosync") == 0) {
		cfg->sync_match = 0;
	} else if (strcmp(key, "tol") == 0) {
		if (parse_num(sh, key, val, 0, 15, &num) != 0) {
			return -EINVAL;
		}
		cfg->sync_tolerance_set = true;
		cfg->sync_tolerance = (uint8_t)num;
	} else if (strcmp(key, "crc") == 0) {
		if (parse_num(sh, key, val, 0, 2, &num) != 0) {
			return -EINVAL;
		}
		cfg->crc_bytes = (uint8_t)num;
	} else if (strcmp(key, "len") == 0) {
		if (parse_num(sh, key, val, 0, 255, &num) != 0) {
			return -EINVAL;
		}
		cfg->payload_len = (uint8_t)num;
	} else if (strcmp(key, "wh") == 0) {
		if (parse_num(sh, key, val, 0, 1, &num) != 0) {
			return -EINVAL;
		}
		cfg->whitening = num != 0;
	} else {
		return 0;
	}
	return 1;
}

/* ble */
static int ble_key(const struct shell *sh, const char *key, const char *val)
{
	struct sx128x_ble_cfg *cfg = &sx.ble;
	uint32_t word;
	long num;
	int pick_val;

	if (strcmp(key, "rate") == 0) {
		if (PICK(sh, key, val, gfsk_rates, &pick_val) != 0) {
			return -EINVAL;
		}
		cfg->rate = (enum sx128x_gfsk_rate)pick_val;
	} else if (strcmp(key, "mi") == 0) {
		if (PICK(sh, key, val, mod_indices, &pick_val) != 0) {
			return -EINVAL;
		}
		cfg->mod_index = (enum sx128x_mod_index)pick_val;
	} else if (strcmp(key, "state") == 0) {
		if (PICK(sh, key, val, ble_states, &pick_val) != 0) {
			return -EINVAL;
		}
		cfg->state = (enum sx128x_ble_state)pick_val;
	} else if (strcmp(key, "crc") == 0 || strcmp(key, "wh") == 0) {
		if (parse_num(sh, key, val, 0, 1, &num) != 0) {
			return -EINVAL;
		}
		if (key[0] == 'c') {
			cfg->crc = num != 0;
		} else {
			cfg->whitening = num != 0;
		}
	} else if (strcmp(key, "aa") == 0) {
		if (parse_word(sh, key, val, 8, &word) != 0) {
			return -EINVAL;
		}
		cfg->access_address = word;
	} else if (strcmp(key, "init") == 0) {
		if (parse_word(sh, key, val, 6, &word) != 0) {
			return -EINVAL;
		}
		cfg->crc_init_set = true;
		cfg->crc_init = word;
	} else {
		return 0;
	}
	return 1;
}

/* The channel and power go through lora_config(); the packet type of the mode after it. */
static int sx_apply(const struct shell *sh)
{
	struct lora_modem_config lora_cfg = {
		.frequency = sx.freq_khz * 1000U,
		.bandwidth = BW_800_KHZ,
		.datarate = SF_7,
		.coding_rate = CR_4_5,
		.preamble_len = 12,
		.tx_power = CONFIG_APP_SX_POWER_DBM,
		.tx = true,
	};
	int ret = lora_config(lora, &lora_cfg);

	if (ret == 0) {
		switch (sx.sel) {
		case SEL_FLRC:
			ret = sx128x_flrc_config(lora, &sx.flrc);
			break;
		case SEL_GFSK:
			ret = sx128x_gfsk_config(lora, &sx.gfsk);
			break;
		default:
			ret = sx128x_ble_config(lora, &sx.ble);
			break;
		}
	}
	sx.ready = ret == 0;
	if (ret != 0) {
		shell_error(sh, "SX1280 config failed: %d", ret);
	}
	return ret;
}

static int sx_need_ready(const struct shell *sh)
{
	if (!device_is_ready(lora)) {
		shell_error(sh, "SX1280 not ready");
		return -ENODEV;
	}
	if (!sx.ready) {
		shell_error(sh, "SX1280 not configured: sflrc sx cfg <flrc|gfsk|ble> [key=val..]");
		return -ENODEV;
	}
	return 0;
}

/* sflrc sx cfg <flrc|gfsk|ble> [key=val ...]: starts from the mode's defaults. */
static int cmd_sx_cfg(const struct shell *sh, size_t argc, char **argv)
{
	enum sx_mode_sel sel;
	int ret;

	if (strcmp(argv[1], "flrc") == 0) {
		sel = SEL_FLRC;
		sx128x_flrc_cfg_default(&sx.flrc);
	} else if (strcmp(argv[1], "gfsk") == 0) {
		sel = SEL_GFSK;
		sx128x_gfsk_cfg_default(&sx.gfsk);
	} else if (strcmp(argv[1], "ble") == 0) {
		sel = SEL_BLE;
		sx128x_ble_cfg_default(&sx.ble);
	} else {
		shell_error(sh, "unknown mode: %s (flrc, gfsk, ble)", argv[1]);
		return -EINVAL;
	}
	sx.sel = sel;
	sx.freq_khz = CONFIG_APP_SX_FREQ_MHZ * 1000U;
	for (size_t idx = 2; idx < argc; idx++) {
		char *val = strchr(argv[idx], '=');
		enum sx128x_bt *bt_out = NULL;
		enum sx128x_header *header_out = NULL;

		if (val == NULL) {
			if (strcmp(argv[idx], "nosync") != 0) {
				shell_error(sh, "not key=val: %s", argv[idx]);
				return -EINVAL;
			}
			val = argv[idx] + strlen(argv[idx]);
		} else {
			*val++ = '\0';
		}
		if (sel == SEL_FLRC) {
			bt_out = &sx.flrc.bt;
			header_out = &sx.flrc.header;
		} else if (sel == SEL_GFSK) {
			bt_out = &sx.gfsk.bt;
			header_out = &sx.gfsk.header;
		} else {
			bt_out = &sx.ble.bt;
		}
		ret = common_key(sh, argv[idx], val, bt_out, header_out);
		if (ret == 0) {
			ret = sel == SEL_FLRC ? flrc_key(sh, argv[idx], val)
			      : sel == SEL_GFSK ? gfsk_key(sh, argv[idx], val)
						: ble_key(sh, argv[idx], val);
		}
		if (ret == 0) {
			shell_error(sh, "unknown key for %s: %s", sel_name[sel], argv[idx]);
		}
		if (ret <= 0) {
			sx.ready = false;
			return -EINVAL;
		}
	}
	ret = sx_apply(sh);
	if (ret == 0) {
		shell_print(sh, "sx cfg: mode=%s freq_khz=%u power_dbm=%d", sel_name[sel],
			    U(sx.freq_khz), CONFIG_APP_SX_POWER_DBM);
	}
	return ret;
}

/* sflrc sx show */
static int cmd_sx_show(const struct shell *sh, size_t argc, char **argv)
{
	uint32_t crc_errors = 0, header_errors = 0;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	if (!device_is_ready(lora)) {
		shell_print(sh, "sx: not ready");
		return 0;
	}
	if (!sx.ready) {
		shell_print(sh, "sx: ready=0 chip_mode=%d", (int)sx128x_get_mode(lora));
		return 0;
	}
	(void)sx128x_get_mode_rx_errors(lora, &crc_errors, &header_errors);
	shell_print(sh, "sx: ready=1 mode=%s chip_mode=%d freq_khz=%u power_dbm=%d "
			"crc_errors=%u header_errors=%u",
		    sel_name[sx.sel], (int)sx128x_get_mode(lora), U(sx.freq_khz),
		    CONFIG_APP_SX_POWER_DBM, U(crc_errors), U(header_errors));
	switch (sx.sel) {
	case SEL_FLRC:
		shell_print(sh, "flrc: rate=0x%02x cr=0x%02x bt=0x%02x agc_pre=0x%02x sync32=%u "
				"match=%u sync0=0x%08x hdr=0x%02x len=%u crc=0x%02x tol=%d",
			    U(sx.flrc.rate), U(sx.flrc.cr), U(sx.flrc.bt), U(sx.flrc.agc_preamble),
			    sx.flrc.sync_word_32, U(sx.flrc.sync_match), U(sx.flrc.sync_word[0]),
			    U(sx.flrc.header), U(sx.flrc.payload_len), U(sx.flrc.crc),
			    sx.flrc.sync_tolerance_set ? sx.flrc.sync_tolerance : -1);
		break;
	case SEL_GFSK:
		shell_print(sh, "gfsk: rate=0x%02x mi=0x%02x bt=0x%02x pre=%u sync_len=%u match=%u "
				"sync0=%02x%02x%02x%02x%02x hdr=0x%02x len=%u crc=%u wh=%u tol=%d",
			    U(sx.gfsk.rate), U(sx.gfsk.mod_index), U(sx.gfsk.bt),
			    U(sx.gfsk.preamble_bits), U(sx.gfsk.sync_len), U(sx.gfsk.sync_match),
			    sx.gfsk.sync_word[0][0], sx.gfsk.sync_word[0][1],
			    sx.gfsk.sync_word[0][2], sx.gfsk.sync_word[0][3],
			    sx.gfsk.sync_word[0][4], U(sx.gfsk.header), U(sx.gfsk.payload_len),
			    U(sx.gfsk.crc_bytes), sx.gfsk.whitening,
			    sx.gfsk.sync_tolerance_set ? sx.gfsk.sync_tolerance : -1);
		break;
	default:
		shell_print(sh, "ble: rate=0x%02x mi=0x%02x bt=0x%02x state=0x%02x crc=%u wh=%u "
				"aa=0x%08x init=0x%06x",
			    U(sx.ble.rate), U(sx.ble.mod_index), U(sx.ble.bt), U(sx.ble.state),
			    sx.ble.crc, sx.ble.whitening, U(sx.ble.access_address),
			    U(sx.ble.crc_init));
		break;
	}
	return 0;
}

/* The longest transmission wait, and the margin the driver adds to it. */
#define TX_TIMEOUT_MS 1000U

static int sx_send_one(const struct shell *sh, size_t len)
{
	int ret = sx128x_mode_tx(lora, frame, (uint16_t)len, TX_TIMEOUT_MS);

	if (ret != 0) {
		shell_error(sh, "send failed: %d", ret);
	}
	return ret;
}

/* Frame i of `sendn` and `send len=`: a counting fill; a BLE frame carries its PDU length. */
static void fill_frame(size_t len, uint16_t seq)
{
	for (size_t idx = 0; idx < len; idx++) {
		frame[idx] = (uint8_t)idx;
	}
	if (sx.sel == SEL_BLE) {
		frame[0] = (uint8_t)seq;
		frame[1] = (uint8_t)(len - 2U);
	} else {
		sys_put_be16(seq, frame);
	}
}

/* sflrc sx send <hex>|len=<n> */
static int cmd_sx_send(const struct shell *sh, size_t argc, char **argv)
{
	size_t len;
	int ret;

	ARG_UNUSED(argc);
	if (sx_need_ready(sh) != 0) {
		return -ENODEV;
	}
	if (strncmp(argv[1], "len=", 4) == 0) {
		long num;

		if (app_shell_long(sh, argv[1] + 4, 2, SX128X_MODE_FIFO_SIZE, &num) != 0) {
			return -EINVAL;
		}
		len = (size_t)num;
		fill_frame(len, 0);
	} else {
		size_t digits = strlen(argv[1]);

		if (digits == 0U || (digits & 1U) != 0U || digits / 2U > SHELL_PAYLOAD_MAX ||
		    hex2bin(argv[1], digits, frame, sizeof(frame)) != digits / 2U) {
			shell_error(sh, "bad payload: an even number of hex digits, 1 to %u bytes, or "
					"len=<n>", U(SHELL_PAYLOAD_MAX));
			return -EINVAL;
		}
		len = digits / 2U;
	}
	ret = sx_send_one(sh, len);
	shell_print(sh, "send: mode=%s len=%u ret=%d", sel_name[sx.sel], U(len), ret);
	return ret;
}

/* sflrc sx sendn <n> <len> <interval_ms> */
static int cmd_sx_sendn(const struct shell *sh, size_t argc, char **argv)
{
	long count, len, gap;
	long sent = 0;
	int ret = 0;

	ARG_UNUSED(argc);
	if (sx_need_ready(sh) != 0 || app_shell_long(sh, argv[1], 1, 1000, &count) != 0 ||
	    app_shell_long(sh, argv[2], 2, SX128X_MODE_FIFO_SIZE, &len) != 0 ||
	    app_shell_long(sh, argv[3], 0, 60000, &gap) != 0) {
		return -EINVAL;
	}
	for (long idx = 0; idx < count; idx++) {
		fill_frame((size_t)len, (uint16_t)idx);
		ret = sx_send_one(sh, (size_t)len);
		if (ret != 0) {
			break;
		}
		sent++;
		if (gap > 0 && idx + 1 < count) {
			k_msleep(gap);
		}
	}
	shell_print(sh, "sendn: mode=%s sent=%ld of %ld len=%ld ret=%d", sel_name[sx.sel], sent,
		    count, len, ret);
	return ret;
}

/* sflrc sx rx <timeout_ms>: one frame, or the reason there is none. */
static int cmd_sx_rx(const struct shell *sh, size_t argc, char **argv)
{
	struct sx128x_rx_info info;
	long timeout;
	int len;

	ARG_UNUSED(argc);
	if (sx_need_ready(sh) != 0 || app_shell_long(sh, argv[1], 1, RX_WAIT_MAX_MS, &timeout) != 0) {
		return -EINVAL;
	}
	len = sx128x_mode_rx(lora, frame, sizeof(frame), (uint32_t)timeout, &info);
	if (len == -EAGAIN) {
		shell_print(sh, "SXRX timeout");
		return 0;
	}
	if (len == -EIO) {
		shell_print(sh, "SXRX header_error");
		return 0;
	}
	if (len < 0) {
		shell_error(sh, "recv failed: %d", len);
		return len;
	}
	shell_fprintf(sh, SHELL_NORMAL,
		      "SXRX len=%d rssi=%d slot=%u sync_err=%u crc_err=%u len_err=%u trunc=%u "
		      "abort=%u hdr=%u data=",
		      len, info.rssi_dbm, U(info.sync_slot), info.sync_error, info.crc_error,
		      info.length_error, info.truncated, info.abort, info.header_received);
	for (int idx = 0; idx < len; idx++) {
		shell_fprintf(sh, SHELL_NORMAL, "%02x", frame[idx]);
	}
	shell_print(sh, "");
	return 0;
}

/*
 * The counting payload of `sx sendn` and `sflrc tx sendn`: sequence number big endian, byte k
 * is k.
 */
static bool counting_payload(const uint8_t *data, size_t len, uint16_t *seq)
{
	if (len < 2U) {
		return false;
	}
	*seq = sys_get_be16(data);
	for (size_t idx = 2; idx < len; idx++) {
		if (data[idx] != (uint8_t)idx) {
			return false;
		}
	}
	return true;
}

/* What `sx rxn` counted. */
struct rxn_count {
	uint32_t ok, crc_bad, hdr_err, wrong, dup, noise;
	int32_t rssi_sum;
};

/*
 * A frame with a bad CRC is a damaged real frame when at most a quarter of the bits of bytes 2..
 * differ from the counting payload; otherwise the SX1280 false-synced on noise (about half the
 * bits wrong).
 */
static bool damaged_counting_frame(const uint8_t *data, size_t len)
{
	size_t bits = 0;

	for (size_t idx = 2; idx < len; idx++) {
		bits += __builtin_popcount((uint8_t)(data[idx] ^ (uint8_t)idx));
	}
	return len > 2U && bits * 4U <= (len - 2U) * 8U;
}

/* One received frame into the count; the bitmap holds the sequence numbers seen. */
static void rxn_account(struct rxn_count *cnt, uint8_t *seen, long count, size_t len, size_t want,
			const struct sx128x_rx_info *info)
{
	uint16_t seq = 0;

	if (info->crc_error) {
		if (damaged_counting_frame(frame, len)) {
			cnt->crc_bad++;
		} else {
			cnt->noise++;
		}
	} else if (info->sync_error || info->length_error || info->truncated || len != want ||
		   !counting_payload(frame, len, &seq) || seq >= count) {
		cnt->wrong++;
	} else if ((seen[seq / 8U] & BIT(seq % 8U)) != 0U) {
		cnt->dup++;
	} else {
		seen[seq / 8U] |= BIT(seq % 8U);
		cnt->ok++;
		cnt->rssi_sum += info->rssi_dbm;
	}
}

/*
 * sflrc sx rxn <n> <idle_ms> <len>: receive in a loop and count, for `flrc_cap.py txper`: frames
 * with a good CRC and the counting payload of a sequence number below n (once), bad CRC, header
 * errors, anything else. Ends when sequence n-1 came, when n frames with our sync and length
 * (ok + crc_bad) came, or when nothing came for idle_ms (first_ms before the first frame, default
 * idle_ms: the transmitter needs a moment to start). Noise (hdr_err, wrong, dup, and noise: CRC
 * errors far from the counting payload) is counted and reported but does not end it. len is 3 or
 * more: a damaged frame of 2 bytes cannot be told from noise.
 */
static int cmd_sx_rxn(const struct shell *sh, size_t argc, char **argv)
{
	uint8_t seen[(RXN_MAX + 7U) / 8U] = {0};
	struct rxn_count cnt = {0};
	long count, idle, want, first_wait;
	bool timed_out = false;
	int len = 0;

	if (sx_need_ready(sh) != 0 || app_shell_long(sh, argv[1], 1, RXN_MAX, &count) != 0 ||
	    app_shell_long(sh, argv[2], 1, RX_WAIT_MAX_MS, &idle) != 0 ||
	    app_shell_long(sh, argv[3], 3, SX128X_MODE_FIFO_SIZE, &want) != 0) {
		return -EINVAL;
	}
	first_wait = idle;
	if (argc > 4U && app_shell_long(sh, argv[4], 1, RX_WAIT_MAX_MS, &first_wait) != 0) {
		return -EINVAL;
	}
	while (cnt.ok + cnt.crc_bad < (uint32_t)count &&
	       (seen[(count - 1) / 8] & BIT((count - 1) % 8)) == 0U) {
		struct sx128x_rx_info info = {0};
		/* noise during the transmitter's start must not cut the wait for the first frame */
		const bool first = cnt.ok + cnt.crc_bad == 0U;

		len = sx128x_mode_rx(lora, frame, sizeof(frame), (uint32_t)(first ? first_wait : idle),
				     &info);
		if (len == -EAGAIN) {
			timed_out = true;
			break;
		}
		if (len == -EIO) {
			cnt.hdr_err++;
		} else if (len < 0) {
			break;
		} else {
			rxn_account(&cnt, seen, count, (size_t)len, (size_t)want, &info);
		}
	}
	shell_print(sh, "SXRXN n=%ld ok=%u crc_bad=%u hdr_err=%u wrong=%u dup=%u rssi_dbm=%d "
			"noise=%u timeout=%u ret=%d", count, U(cnt.ok), U(cnt.crc_bad), U(cnt.hdr_err),
		    U(cnt.wrong), U(cnt.dup), cnt.ok > 0U ? (int)(cnt.rssi_sum / (int32_t)cnt.ok) : 0,
		    U(cnt.noise), timed_out, len < 0 && !timed_out && len != -EIO ? len : 0);
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(
	sx_cmds,
	SHELL_CMD_ARG(cfg, NULL,
		      "<flrc|gfsk|ble> [key=val ...]: freq bt hdr; flrc: rate cr pre sync nosync "
		      "tol crc len; gfsk: rate mi pre sync nosync tol crc len wh; ble: rate mi "
		      "state crc wh aa init",
		      cmd_sx_cfg, 2, 16),
	SHELL_CMD(show, NULL, "The SX1280 mode settings and error counters", cmd_sx_show),
	SHELL_CMD_ARG(send, NULL, "<hex>|len=<n>: one frame", cmd_sx_send, 2, 0),
	SHELL_CMD_ARG(sendn, NULL, "<n> <len> <interval_ms>: counting frames", cmd_sx_sendn, 4, 0),
	SHELL_CMD_ARG(rx, NULL, "<timeout_ms>: receive one frame", cmd_sx_rx, 2, 0),
	SHELL_CMD_ARG(rxn, NULL, "<n> <idle_ms> <len> [first_ms]: count the counting frames of n",
		      cmd_sx_rxn, 4, 1),
	SHELL_SUBCMD_SET_END);
#endif /* HAS_SX */

SHELL_STATIC_SUBCMD_SET_CREATE(
	sflrc_cmds,
#if HAS_SX
	SHELL_CMD(sx, &sx_cmds, "SX1280 FLRC, GFSK and BLE: cfg, show, send, sendn, rx", NULL),
#endif
	SHELL_CMD_ARG(tune, NULL, "<MHz> [gain|auto]: S3 receiver centre and gain", cmd_tune, 2, 1),
	SHELL_CMD(level, NULL, "Short burst: mean and peak power, clipping", cmd_level),
	SHELL_CMD_ARG(cap, NULL, "<n_samples> <16|40|80 MS/s> [dump]: one raw IQ burst", cmd_cap,
		      3, 1),
	SHELL_CMD(rx, &flrc_rx_cmds, "Live receiver: start, stop, stats, frames, trace", NULL),
#if IS_ENABLED(CONFIG_APP_FLRC_TX)
	SHELL_CMD(tx, &flrc_s3tx_cmds,
		  "S3 FLRC and GFSK transmitter: cfg, opt, show, send, sendn, bench", NULL),
#endif
	SHELL_CMD(cal, &app_cal_cmds, "Crystal correction: show, run, set, clear", NULL),
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(sflrc, &sflrc_cmds, "SX1280 FLRC, GFSK and BLE and S3 recorder", NULL);

int main(void)
{
	printk("flrc %s\n", APP_VERSION_STRING);
	/* Before USB starts: its controller interrupt lands on the CPU that allocates it. */
	app_cpu_pin_system_threads(0);
	flrc_rx_init();
	if (app_usb_init() != 0) {
		printk("flrc: usb init failed\n");
	}
	app_cpu_pin_system_threads(0);
#if HAS_SX
	if (!device_is_ready(lora)) {
		printk("flrc: SX1280 not ready\n");
	}
#endif
	return 0;
}
