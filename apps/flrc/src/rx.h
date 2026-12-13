/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The live receiver of apps/flrc: the S3's ring (CPU 1) stages 2 or 4 MS/s of IQ in SRAM bank 2,
 * the PHY thread (CPU 0, below the shell) moves it into the ring of lib/flrc (PSRAM) and runs the
 * soft FLRC / GFSK receiver on it. The shell side is `sflrc rx start|stop|stats|frames|trace`.
 */

#ifndef FLRC_RX_H_
#define FLRC_RX_H_

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/shell/shell.h>

/* Creates the threads; once, from main(). */
void flrc_rx_init(void);

/* The live receiver runs (it holds the radio: tune, level and cap are refused). */
bool flrc_rx_running(void);

/* `sflrc rx start|stop|stats|frames|trace`. */
extern const union shell_cmd_entry flrc_rx_cmds;
#ifdef CONFIG_ZSDR_FLRC_PROF
/** `sflrc rx prof [reset]`: cycles per receiver stage. */
int flrc_rx_prof_cmd(const struct shell *sh, size_t argc, char **argv);
#endif

/* The receiver's LO in kHz (the stream's centre less the fs/4 mix), and a stop for `cal run`. */
uint32_t flrc_rx_lo_khz(void);
int flrc_rx_stop(const struct shell *sh);

#endif /* FLRC_RX_H_ */
