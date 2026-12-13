/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file
 * @brief Per-stage cycle profile of the soft FLRC / GFSK receiver (CONFIG_ZSDR_FLRC_PROF).
 *
 * The probes read the cycle counter around whole calls and blocks and add the difference to
 * flrc_prof. With the option off the macros expand to nothing: no code, no data. Nested stages
 * overlap (stage contains d2_push contains run_events ...): read the table as a tree, not as a
 * sum. The probes themselves cost a few cycles a call (two counter reads and a 64 bit add), so
 * the total is a little above the unprofiled one. On native_sim a counter that ticks once per
 * read stands in for CCOUNT.
 */

#ifndef ZSDR_FLRC_PROF_H_
#define ZSDR_FLRC_PROF_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The probed stages. */
enum flrc_prof_id {
	FLRC_PROF_FE_PRODUCE,   /**< the copy into the PHY ring (rx.c drain, flrc_phy_fe_produce) */
	FLRC_PROF_STAGE,        /**< flrc_phy stage(): the whole consumer call, all below included */
	FLRC_PROF_D2_PUSH,      /**< gfsk_d2_push() */
	FLRC_PROF_FE_RUN,       /**< gfsk_fe_run(): DC remover and mixer (calls: slices) */
	FLRC_PROF_HIST_PUT,     /**< history_put() (calls: samples) */
	FLRC_PROF_RUN_EVENTS,   /**< run_events() (calls: samples) */
	FLRC_PROF_FILT_EDGE,    /**< filt() at the symbol instants (edge_event) */
	FLRC_PROF_FILT_MID,     /**< filt() at the mid points (run_events) */
	FLRC_PROF_FILT_TAPS,    /**< filt(): the tap loop, both call sites */
	FLRC_PROF_FILT_ROT,     /**< filt(): the rotator, power and limiter, both call sites */
	FLRC_PROF_STEP_IDLE,    /**< symbol_step() in the idle state (calls: idle symbols) */
	FLRC_PROF_STEP_BURST,   /**< symbol_step() in any other state (calls: burst symbols) */
	FLRC_PROF_EMIT,         /**< emit_symbol() */
	FLRC_PROF_IDLE,         /**< idle_step() */
	FLRC_PROF_TIMING,       /**< timing_loop() */
	FLRC_PROF_ACQ,          /**< acquisition_step() */
	FLRC_PROF_ON_SYMBOL,    /**< flrc_phy on_symbol(), all below included */
	FLRC_PROF_SYNC_PUSH,    /**< gfsk_sync_push_soft() */
	FLRC_PROF_SEARCH,       /**< search_step() */
	FLRC_PROF_RX_BIT,       /**< rx_bit() from on_symbol() */
	FLRC_PROF_COUNT
};

struct flrc_prof {
	uint64_t cyc[FLRC_PROF_COUNT];   /**< cycles per stage */
	uint64_t calls[FLRC_PROF_COUNT]; /**< probed calls per stage */
	uint64_t samples;                /**< samples through gfsk_d2_push() */
	uint64_t edge_events;            /**< symbol instants */
	uint64_t mid_events;             /**< mid points */
	uint64_t gate_slices;            /**< idle slices the power gate looked at */
	uint64_t gated_slices;           /**< ... of which it held (no events) */
	uint32_t fake;                   /**< native_sim: the stand-in counter */
};

extern struct flrc_prof flrc_prof; /* defined in lib/gfsk/gfsk_d2.c */

#ifdef CONFIG_ZSDR_FLRC_PROF

#ifdef CONFIG_SOC_SERIES_ESP32S3
#include <zsdr/zsdr_xtensa.h>
static inline __attribute__((always_inline)) uint32_t flrc_prof_now(void)
{
	return zsdr_ccount();
}
#else
static inline uint32_t flrc_prof_now(void)
{
	return ++flrc_prof.fake;
}
#endif

static inline __attribute__((always_inline)) void flrc_prof_add(enum flrc_prof_id id, uint32_t cyc,
								 uint32_t calls)
{
	flrc_prof.cyc[id] += cyc;
	flrc_prof.calls[id] += calls;
}

/** Zero all counters. */
void flrc_prof_reset(void);

/** Declare the start stamp @p var of a probe. */
#define FLRC_PROF_BEGIN(var) const uint32_t var = flrc_prof_now()
/** Add the cycles since @p var to stage @p id as one call. */
#define FLRC_PROF_END(var, id) flrc_prof_add((id), flrc_prof_now() - (var), 1U)
/** Statements that only exist with the profile. */
#define FLRC_PROF_DO(...) __VA_ARGS__

#else /* !CONFIG_ZSDR_FLRC_PROF */

#define FLRC_PROF_BEGIN(var) (void)0
#define FLRC_PROF_END(var, id) (void)0
#define FLRC_PROF_DO(...)

#endif

#ifdef __cplusplus
}
#endif

#endif /* ZSDR_FLRC_PROF_H_ */
