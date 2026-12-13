/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The shell words that set up an FLRC or GFSK packet mode, shared by the receiver (`sflrc rx start`)
 * and the transmitter (`sflrc tx cfg`):
 *   flrc <kb/s> <bt> [options]
 *   gfsk <kb/s> <h> <bt> [white] [options]
 * The bt word differs (the receiver's filter or `auto`, the transmitter's `off` or 0.5 and up), so
 * the caller reads it; the options that frame the packet are the same:
 *   sync=<hex> nosync (FLRC) hdr=var|fixed crc=<code> len=<bytes> (fixed header) white (GFSK)
 */

#ifndef FLRC_MODECFG_H_
#define FLRC_MODECFG_H_

#include <stddef.h>

#include <zephyr/shell/shell.h>

#include <zsdr/flrc_phy.h>

/** A decimal "0.35" or "1" as thousandths; -1 for anything else. */
long flrc_modecfg_milli(const char *text);

/**
 * The mode word, the rate and (GFSK) the modulation index of argv[0..]: the configuration gets the
 * SX1280's defaults (GFSK 2 byte CRC, FLRC code 1, variable header) and the mode, rate and h.
 * On return *bt_idx is the index of the bt word; the options start behind it. Prints @p usage and
 * returns -EINVAL when the words are missing or wrong.
 */
int flrc_modecfg_head(const struct shell *sh, size_t argc, char **argv, const char *usage,
		      struct flrc_phy_cfg *cfg, size_t *bt_idx);

/**
 * One option token, key and val split at '=' (val NULL for a flag). Returns 0 when taken,
 * -ENOENT when the key is not a framing option (the caller may know it), else -EINVAL after a message.
 */
int flrc_modecfg_option(const struct shell *sh, const char *key, const char *val,
			struct flrc_phy_cfg *cfg);

#endif /* FLRC_MODECFG_H_ */
