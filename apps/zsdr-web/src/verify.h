/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The check of an 80 MS/s run (CONFIG_ZSDR_WEB_RX80_VERIFY), after apps/vrt_49_2's rx_verify.c without its status counters.
 * The web host has no capture bank for the library's own check, so the library's start takes the synchronizer's clean
 * edge by its windows alone, which on marginal boots (about 6 of 90) accepts a wrong one. The radio thread's sink asks at
 * the first node of a run (ws_verify_step()) and drops every node until a thread of this file has looked for a snapshot
 * of the engine in the stream (zsdr_diag16_ring_verify(), the sender held still by ring_hold()). The helper's stack and
 * its 36 KB of scratch are in PSRAM (place.h): a burst owns group 3, the host's BANK2 heap.
 */

#ifndef ZSDR_WEB_VERIFY_H_
#define ZSDR_WEB_VERIFY_H_

#include <stdbool.h>

enum ws_verify_step {
	/** the answer is not in: the node is dropped */
	WS_VERIFY_WAIT,
	/** verified, or no verdict (the timing spoilt every try, no answer in time): the run goes on */
	WS_VERIFY_GO,
	/** the run is not the engine's: end it (ws_verify_take_wrong() has the edge) */
	WS_VERIFY_STOP,
};

#ifdef CONFIG_ZSDR_WEB_RX80_VERIFY

/** The helper thread, once; 0 or -errno. */
int ws_verify_start(void);

/** The helper thread ends and is joined (the module is unloaded); 0, or the join's error. */
int ws_verify_end(void);

/** Before a run of the ring: whether it is an 80 MS/s one that is to be checked. */
void ws_verify_arm(bool wide);

/** From the sink at each node until the first one is let through: the step to take. */
enum ws_verify_step ws_verify_step(void);

/** After the run (also one that ended early): the check of it is over, and an answer that has come too late is dropped. */
void ws_verify_settle(void);

/** Whether the check found the run wrong; *edge is the synchronizer edge it ran on (ZSDR_DIAG16_SYNC_*). Clears it. */
bool ws_verify_take_wrong(unsigned int *edge);

#else

static inline int ws_verify_start(void) { return 0; }
static inline int ws_verify_end(void) { return 0; }
static inline void ws_verify_arm(bool wide) { (void)wide; }
static inline enum ws_verify_step ws_verify_step(void) { return WS_VERIFY_GO; }
static inline void ws_verify_settle(void) {}
static inline bool ws_verify_take_wrong(unsigned int *edge) { (void)edge; return false; }

#endif

#endif
