/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The shell words of the FLRC and GFSK packet modes, see modecfg.h.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include "app_shell.h"
#include "modecfg.h"

#define U(x) ((unsigned int)(x))

#define RATE_KBPS_MIN 100
#define RATE_KBPS_MAX 2000
#define H_MILLI_MIN   350
#define H_MILLI_MAX   2000
#define MILLI_MAX     100
#define SHELL_BYTE_MAX 255

long flrc_modecfg_milli(const char *text)
{
	long whole = 0, frac = 0, scale = 100;
	const char *cur = text;

	if (*cur < '0' || *cur > '9') {
		return -1;
	}
	while (*cur >= '0' && *cur <= '9') {
		whole = whole * 10 + (*cur++ - '0');
		if (whole > MILLI_MAX) {
			return -1;
		}
	}
	if (*cur == '.') {
		cur++;
		while (*cur >= '0' && *cur <= '9' && scale > 0) {
			frac += (*cur++ - '0') * scale;
			scale /= 10;
		}
	}
	return *cur == '\0' ? whole * 1000 + frac : -1;
}

static int parse_hex_sync(const struct shell *sh, const char *text, struct flrc_phy_sync *sync,
			  size_t min_bytes, size_t max_bytes)
{
	const size_t digits = strlen(text);
	size_t bytes = digits / 2U;

	if ((digits & 1U) != 0U || bytes < min_bytes || bytes > max_bytes) {
		shell_error(sh, "bad sync %s: %u to %u bytes of hex", text, U(min_bytes),
			    U(max_bytes));
		return -EINVAL;
	}
	if (hex2bin(text, digits, sync->word, sizeof(sync->word)) != bytes) {
		shell_error(sh, "bad sync %s: not hex", text);
		return -EINVAL;
	}
	sync->len = (uint8_t)bytes;
	return 0;
}

int flrc_modecfg_head(const struct shell *sh, size_t argc, char **argv, const char *usage,
		      struct flrc_phy_cfg *cfg, size_t *bt_idx)
{
	long rate_kbps;
	bool gfsk;

	if (argc >= 1U && strcmp(argv[0], "flrc") == 0) {
		gfsk = false;
	} else if (argc >= 1U && strcmp(argv[0], "gfsk") == 0) {
		gfsk = true;
	} else {
		shell_error(sh, "%s", usage);
		return -EINVAL;
	}
	*bt_idx = gfsk ? 3U : 2U;
	if (argc <= *bt_idx || app_shell_long(sh, argv[1], RATE_KBPS_MIN, RATE_KBPS_MAX, &rate_kbps) != 0) {
		shell_error(sh, "%s", usage);
		return -EINVAL;
	}
	flrc_phy_cfg_default(cfg, gfsk ? FLRC_PHY_MODE_GFSK : FLRC_PHY_MODE_FLRC,
			     (uint32_t)rate_kbps * 1000U);
	cfg->crc = gfsk ? 2 : 1; /* the SX1280's defaults: 2 byte CRC, variable header */
	cfg->header = true;
	if (gfsk) {
		long milli = flrc_modecfg_milli(argv[2]);

		if (milli < H_MILLI_MIN || milli >= H_MILLI_MAX) {
			shell_error(sh, "h: 0.35 to below 2");
			return -EINVAL;
		}
		cfg->h_q12 = (uint16_t)((milli * 4096 + 500) / 1000);
	}
	return 0;
}

int flrc_modecfg_option(const struct shell *sh, const char *key, const char *val,
			struct flrc_phy_cfg *cfg)
{
	const bool gfsk = cfg->mode == FLRC_PHY_MODE_GFSK;
	long num;

	if (val == NULL) {
		if (strcmp(key, "white") == 0 && gfsk) {
			cfg->whiten = true;
		} else if (strcmp(key, "nosync") == 0 && !gfsk) {
			memset(cfg->sync, 0, sizeof(cfg->sync));
		} else {
			shell_error(sh, "bad option: %s", key);
			return -EINVAL;
		}
	} else if (strcmp(key, "sync") == 0) {
		memset(cfg->sync, 0, sizeof(cfg->sync));
		return parse_hex_sync(sh, val, &cfg->sync[0], gfsk ? 1U : 4U, gfsk ? 5U : 4U) != 0
			       ? -EINVAL : 0;
	} else if (strcmp(key, "hdr") == 0) {
		if (strcmp(val, "var") != 0 && strcmp(val, "fixed") != 0) {
			shell_error(sh, "hdr=var|fixed");
			return -EINVAL;
		}
		cfg->header = val[0] == 'v';
	} else if (strcmp(key, "cr") == 0 && !gfsk) {
		if (strcmp(val, "1") == 0) {
			cfg->cr = FLRC_PHY_CR_1;
		} else if (strcmp(val, "3/4") == 0) {
			cfg->cr = FLRC_PHY_CR_3_4;
		} else if (strcmp(val, "1/2") == 0) {
			cfg->cr = FLRC_PHY_CR_1_2;
		} else {
			shell_error(sh, "cr=1|3/4|1/2");
			return -EINVAL;
		}
	} else if (strcmp(key, "crc") == 0 || strcmp(key, "len") == 0) {
		if (app_shell_long(sh, val, 0, SHELL_BYTE_MAX, &num) != 0) {
			shell_error(sh, "for %s", key);
			return -EINVAL;
		}
		if (key[0] == 'c') {
			cfg->crc = (uint8_t)num;
		} else {
			cfg->length = (uint8_t)num;
			cfg->header = false;
		}
	} else {
		return -ENOENT;
	}
	return 0;
}
