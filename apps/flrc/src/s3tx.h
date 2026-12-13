/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The S3 as an FLRC and SX1280 GFSK transmitter (CONFIG_APP_FLRC_TX): `sflrc tx ...`, in s3tx.c.
 */

#ifndef FLRC_S3TX_H_
#define FLRC_S3TX_H_

#include <stdbool.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>

#if IS_ENABLED(CONFIG_APP_FLRC_TX)
/* The `sflrc tx` subcommands. */
extern const union shell_cmd_entry flrc_s3tx_cmds;

/* A transmission or the benchmark runs (the live receiver refuses to start meanwhile). */
bool flrc_s3tx_busy(void);
#else
static inline bool flrc_s3tx_busy(void)
{
	return false;
}
#endif

#endif /* FLRC_S3TX_H_ */
