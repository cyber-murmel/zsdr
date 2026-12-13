/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file
 * @brief `sflrc rx prof [reset]`: the per-stage cycle profile of the soft receiver
 * (CONFIG_ZSDR_FLRC_PROF, lib/gfsk/gfsk_d2.c, lib/flrc/flrc_phy.c).
 */

#include <errno.h>
#include <string.h>

#include <zephyr/shell/shell.h>

#include <zsdr/flrc_prof.h>

#include "rx.h"

#define U(x) ((unsigned int)(x))

static const char *const stage_name[FLRC_PROF_COUNT] = {
	[FLRC_PROF_FE_PRODUCE] = "fe_produce_copy",
	[FLRC_PROF_STAGE] = "stage",
	[FLRC_PROF_D2_PUSH] = "d2_push",
	[FLRC_PROF_FE_RUN] = "fe_run",
	[FLRC_PROF_HIST_PUT] = "history_put",
	[FLRC_PROF_RUN_EVENTS] = "run_events",
	[FLRC_PROF_FILT_EDGE] = "filt_edge",
	[FLRC_PROF_FILT_MID] = "filt_mid",
	[FLRC_PROF_FILT_TAPS] = "filt_taps",
	[FLRC_PROF_FILT_ROT] = "filt_rot",
	[FLRC_PROF_STEP_IDLE] = "step_idle",
	[FLRC_PROF_STEP_BURST] = "step_burst",
	[FLRC_PROF_EMIT] = "emit",
	[FLRC_PROF_IDLE] = "idle_step",
	[FLRC_PROF_TIMING] = "timing",
	[FLRC_PROF_ACQ] = "acquisition",
	[FLRC_PROF_ON_SYMBOL] = "on_symbol",
	[FLRC_PROF_SYNC_PUSH] = "sync_push",
	[FLRC_PROF_SEARCH] = "search_step",
	[FLRC_PROF_RX_BIT] = "rx_bit",
};

/*
 * prof: one line a stage, the stages nest (stage contains d2_push contains run_events ...)
 *  prof: stage=<name> cyc=<total> calls=<n> cyc_per_call_x10=<n> cyc_per_sample_x100=<n>
 *  prof: samples= edge_events= mid_events= idle_syms= burst_syms= cyc_per_idle_sym= cyc_per_burst_sym=
 *  prof: gate_slices= gated=
 */
int flrc_rx_prof_cmd(const struct shell *sh, size_t argc, char **argv)
{
	/* a copy: the receiver keeps counting while the lines go out */
	static struct flrc_prof snap;
	const uint64_t samples = flrc_prof.samples;

	if (argc > 1) {
		if (strcmp(argv[1], "reset") != 0) {
			shell_error(sh, "usage: prof [reset]");
			return -EINVAL;
		}
		flrc_prof_reset();
		shell_print(sh, "prof: cleared");
		return 0;
	}
	memcpy(&snap, &flrc_prof, sizeof(snap));
	for (int id = 0; id < FLRC_PROF_COUNT; id++) {
		const uint64_t cyc = snap.cyc[id], calls = snap.calls[id];

		shell_print(sh, "prof: stage=%s cyc=%llu calls=%llu cyc_per_call_x10=%llu "
				"cyc_per_sample_x100=%llu",
			    stage_name[id], cyc, calls, calls != 0U ? cyc * 10U / calls : 0ULL,
			    samples != 0U ? cyc * 100U / samples : 0ULL);
	}
	{
		const uint64_t idle_n = snap.calls[FLRC_PROF_STEP_IDLE];
		const uint64_t burst_n = snap.calls[FLRC_PROF_STEP_BURST];

		shell_print(sh, "prof: samples=%llu edge_events=%llu mid_events=%llu idle_syms=%llu "
				"burst_syms=%llu cyc_per_idle_sym=%llu cyc_per_burst_sym=%llu",
			    snap.samples, snap.edge_events, snap.mid_events, idle_n, burst_n,
			    idle_n != 0U ? snap.cyc[FLRC_PROF_STEP_IDLE] / idle_n : 0ULL,
			    burst_n != 0U ? snap.cyc[FLRC_PROF_STEP_BURST] / burst_n : 0ULL);
		shell_print(sh, "prof: gate_slices=%llu gated=%llu", snap.gate_slices, snap.gated_slices);
	}
	return 0;
}
