/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Two samples per symbol GFSK / MSK receiver (SX1280 FLRC, GFSK, BLE at any bit rate), the
 * alternative to the 4 samples per symbol chain of gfsk_rate.h plus the Ubertooth core
 * (gfsk_demod.h): planar int16 IQ at the capture rate (any rate of at least 2 samples per
 * symbol, normally 4 or 2 MS/s) to bits with soft values for gfsk_sync.h. Not used by the
 * Ubertooth app.
 *
 * Chain, per input sample: optional DC remover (the shared gfsk_fe stage of gfsk_rate.h), then
 * ONE polyphase decimating FIR, which is the receive filter, the resampler and, with cfg.if_hz,
 * the frequency translation of a low-IF receiver: its taps are a Gaussian of the receive BT
 * (cfg.bt_q8, 0: 0.7; wide enough to keep the phase excursion of one symbol, which a matched
 * half sine lowpass averages away and the one symbol differential detector needs), spanning
 * 3 symbols (about 3 Fin / Rb taps, 33 phases of fractional position, each row normalised to
 * unity DC gain). Its output instants run on a Q32
 * position accumulator in input samples (the exact ratio Fin / Rb, as in gfsk_rate.c) that the
 * timing loop steers: a symbol instant (the phase trajectory sampled at the symbol boundary,
 * where the phase step of one symbol is the bit's alone) and the midpoint after it, 2 filter
 * outputs per symbol.
 *
 * Low IF (cfg.if_hz != 0): the taps are the real prototype times exp(-j 2 pi if tau) (complex,
 * Q15, 4 real MACs a tap, one set per fractional phase), so the filter output is the baseband
 * signal up to a rotation by exp(-j 2 pi (if + cfo) t_out) at the output instant, which one
 * complex multiply per output applies, from a Q32 phase of the exact position (the timing loop's
 * steered one). The carrier offset (set_cfo(), the estimate) is only in that rotator, so it
 * changes for free between packets; the taps stay at the nominal IF. Each row of taps also has
 * its response at DC forced to exactly zero (the same constant is subtracted from every tap, a
 * boxcar whose response at the IF is small, so the gain at the signal is nearly unchanged), so the ADC offset and the LO leakage vanish whatever
 * their size, and the 1/f noise around them is in the stopband. With if_hz = 0 the same code
 * runs with real taps (and then wants cfg.dc_shift). IF placement rule: the signal's occupied
 * half bandwidth is about 0.6 Rb (99 percent of the power of MSK, 1.2 Rb), and the carrier
 * offset adds to it, so  0.7 Rb + 50 kHz <= |if_hz| <= Fin / 2 - 0.7 Rb;  that holds for
 * Rb <= (Fin / 2 - 50 kHz) / 1.4: 1.3 Mb/s and below at 4 MS/s (IF about 1 MHz: 1.3, 1.04, 0.65,
 * 0.52, 0.325, 0.26 all fit), 0.65 Mb/s and below at 2 MS/s (IF 0.5 MHz); 2 Mb/s and 1 Mb/s
 * at 2 MS/s do not, they take if_hz = 0 and the DC remover.
 *
 * Timing: Gardner error e = Re(conj(ym) (y[n] - y[n-1])), normalised by the running power with
 * shifts (no division per symbol), in a second order loop (proportional and frequency term,
 * integer, Q32 samples). For MSK it is zero at the boundary alignment whatever the data and the
 * carrier offset, nonzero only on bit transitions, and has the sign of the lateness.
 *
 * Detection: d[n] = y[n] conj(y[n-1]), the phase step of the symbol (+-pi h, a CFO adds
 * 2 pi cfo / Rb); the decision is the sign of Im(d), the soft value Im(d) / power in Q9 (full
 * scale at h 0.5: about +-512). The half symbol variant sums Im(ym conj(y[n-1])) and
 * Im(y[n] conj(ym)), the two half steps, instead. No division or arctangent per symbol. The
 * decision range is |cfo| < h Rb / 2 (Rb / 4 at h 0.5).
 *
 * Acquisition (gfsk_d2_acquire(), or the optional power trigger): on the alternating preamble
 * the products d[n] d[n+1] are all exp(j 2 pi 2 cfo / Rb) (the data terms cancel), whatever the
 * timing, once the timing instant has settled. So the first cfg.acq_cfo_syms symbols (9) close the
 * timing loop with a wide bandwidth (the carrier offset not yet removed, the decisions of these
 * symbols are unreliable), the next cfg.acq_time_syms (8) sum the products, one arctangent turns
 * the sum into the offset, which goes to the output rotator; then the loop narrows for the data.
 * The 17 symbols of acquisition use up most of a 21 bit FLRC preamble: search for the sync word
 * with at most the last 4 preamble bits in the pattern. The offset the estimator can take is
 * below Rb / 4.
 *
 * Allocation free, int16 / int32 per sample (no per-sample mixer: the rotator runs twice a symbol),
 * float only in gfsk_d2_init(). The state is the
 * caller's; chunk-split invariant.
 */

#ifndef GFSK_D2_H_
#define GFSK_D2_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zsdr/gfsk_rate.h>
#include <zsdr/gfsk_sync.h>

#define GFSK_D2_NT_MAX 64U  /* taps of the decimating filter, about 3 Fin / Rb */
#define GFSK_D2_PHB    5U   /* log2 of the phases */
#define GFSK_D2_PH     (1U << GFSK_D2_PHB)
#define GFSK_D2_RS     128U /* history ring, per plane (mirrored) */
#define GFSK_D2_RATE_MIN 125000U
#define GFSK_D2_RATE_MAX 2600000U

enum gfsk_d2_det {
	GFSK_D2_DET_SYMBOL = 0, /* one symbol differential detector (default) */
	GFSK_D2_DET_HALF = 1,   /* two half symbol products summed */
};

/* gfsk_d2_cfg.flags */
#define GFSK_D2_NO_CFO_EST 0x01U /* acquire() closes the timing loop only, the NCO stays */

struct gfsk_d2_cfg {
	uint32_t in_rate_hz;  /* input sample rate, Hz: 2 to about 21 samples per symbol */
	uint32_t bit_rate_hz; /* symbol rate, Hz */
	int32_t if_hz;        /* intermediate frequency the signal sits at (0: baseband), Hz; the filter
			       * translates it to DC, see the IF placement rule above */
	int32_t cfo_hz;       /* carrier offset on top of the IF, Hz (the signal sits at if_hz + cfo_hz) */
	uint16_t bt_q8;       /* receive filter BT in Q8 (0: 0.7; not the transmitter's BT) */
	uint8_t dc_shift;     /* DC remover before the filter: 0 (off, with an IF the filter's exact null
			       * at DC does it) or GFSK_FE_DC_MIN..GFSK_FE_DC_MAX */
	uint8_t det;          /* enum gfsk_d2_det */
	uint8_t flags;
	uint8_t trig_db;      /* 0: always in tracking mode, the caller calls gfsk_d2_acquire();
			       * else: acquire by itself when two symbols are trig_db dB above the noise
			       * floor, and fall back to idle when the burst ends */
	uint8_t acq_cfo_syms; /* symbols of the CFO stage (0: 9) */
	uint8_t acq_time_syms; /* symbols of the wide timing stage (0: 8) */
	uint16_t bl_acq_q12;  /* loop noise bandwidth x symbol time while acquiring, Q12 (0: 0.1) */
	uint16_t bl_track_q12; /* ... while tracking, Q12 (0: 0.01) */
};

/* One symbol: the decision about the symbol that ended at input sample t. */
struct gfsk_d2_sym {
	uint32_t t;    /* input sample index of the symbol's end instant (wraps at 2^32) */
	int16_t soft;  /* signed, positive: a 1; |soft| 512 is a clean symbol */
	uint8_t bit;
};

enum gfsk_d2_state {
	GFSK_D2_IDLE = 0, /* waiting for the trigger (trig_db != 0 only) */
	GFSK_D2_ACQ_CFO,
	GFSK_D2_ACQ_TIME,
	GFSK_D2_TRACK,
};

struct gfsk_d2 {
	struct gfsk_d2_cfg cfg;
	uint32_t nt;          /* taps in use */
	uint64_t step;        /* input samples per symbol, Q32 */
	uint64_t edge_pos;    /* position of the next symbol instant, input samples Q32 */
	uint64_t mid_pos;     /* position of the midpoint before it */
	uint32_t due;         /* input samples to have consumed before the next event */
	uint32_t nin;         /* input samples consumed */
	struct gfsk_fe fe;    /* DC remover and NCO (gfsk_rate.h) */
	int32_t fr;           /* timing loop frequency term, Q32 samples per symbol */
	int32_t kp_acq, ki_acq, kp_trk, ki_trk; /* loop gains, Q32 samples per unit of Q12 error */
	int32_t ym_i, ym_q, yp_i, yp_q; /* the midpoint, the previous symbol instant */
	int32_t dp_i, dp_q;   /* the previous symbol's d, normalised (CFO stages) */
	int64_t sum_i, sum_q; /* sum of d[n] d[n+1] */
	int32_t pavg;         /* running power at the symbol instants */
	int32_t nfloor;       /* noise floor of that power (trigger) */
	uint32_t prec;        /* 2^24 / (pavg >> psh) */
	uint8_t psh;
	uint8_t pseed;
	uint8_t ev;           /* next event: 0 midpoint, 1 symbol instant */
	uint8_t state;
	uint8_t cnt;          /* symbols in the state / hits of the trigger */
	uint8_t have_prev, have_dp;
	uint8_t npow;         /* symbols since the reciprocal was made */
	uint8_t quiet;        /* symbols below the end of burst threshold */
	uint16_t trig_thr;    /* trigger threshold as a power ratio, Q2 (not dB) */
	/* Taps, real and imaginary parts (the imaginary ones are used only with an IF). */
	int16_t taps_i[(GFSK_D2_PH + 1U) * GFSK_D2_NT_MAX];
	int16_t taps_q[(GFSK_D2_PH + 1U) * GFSK_D2_NT_MAX];
	uint32_t ps;          /* (if_hz + cfo_hz) / in_rate, turns per input sample, Q32 */
	uint32_t ph_off;      /* the output rotator's phase offset, turns Q32 (keeps it continuous) */
	uint8_t lowif;        /* complex taps (if_hz != 0) */
	/* History, each plane mirrored so that the window is contiguous. */
	int16_t hi[2U * GFSK_D2_RS], hq[2U * GFSK_D2_RS];
};

/** Set up. 0, or -EINVAL for a rate outside the limits or a filter beyond GFSK_D2_NT_MAX taps. */
int gfsk_d2_init(struct gfsk_d2 *recv, const struct gfsk_d2_cfg *cfg);

/** Forget the stream (history, positions, loop, acquisition); configuration and CFO are kept. */
void gfsk_d2_reset(struct gfsk_d2 *recv);

/** Change the carrier offset (on top of the IF) the rotator takes out, phase continuous. */
void gfsk_d2_set_cfo(struct gfsk_d2 *recv, int32_t cfo_hz);

/** The carrier offset the rotator takes out now (the estimate included), Hz. */
int32_t gfsk_d2_cfo_hz(const struct gfsk_d2 *recv);

/** A burst begins now: run the acquisition (CFO, then timing) on the alternating preamble. */
void gfsk_d2_acquire(struct gfsk_d2 *recv);

/** Acquired (past both stages and tracking). */
static inline bool gfsk_d2_tracking(const struct gfsk_d2 *recv)
{
	return recv->state == GFSK_D2_TRACK;
}

/** The sample clock offset the timing loop has found, in ppm of the bit rate (positive: the
 * transmitter's symbols are longer than the nominal). Division: for display and tests.
 */
int32_t gfsk_d2_clock_ppm(const struct gfsk_d2 *recv);

/** Symbols one gfsk_d2_push() of @p n_in samples emits at most. */
size_t gfsk_d2_out_cap(const struct gfsk_d2 *recv, size_t n_in);

/**
 * Run @p n input samples (planar int16) through the chain; the symbols written to @p out (at
 * most @p out_cap, the rest is dropped: size it with gfsk_d2_out_cap()). In IDLE the symbols
 * are not written. They trail the input by half the filter.
 */
size_t gfsk_d2_push(struct gfsk_d2 *recv, const int16_t *in_i, const int16_t *in_q, size_t count,
		    struct gfsk_d2_sym *out, size_t out_cap);

/** A symbol to the sync word search (gfsk_sync.h): the number of matches waiting, to be read with
 * `while (gfsk_sync_take(sync, &match))`. */
static inline unsigned int gfsk_d2_sync_push(struct gfsk_sync *sync, const struct gfsk_d2_sym *sym)
{
	return gfsk_sync_push_soft(sync, sym->bit, sym->soft, sym->t);
}

#endif /* GFSK_D2_H_ */
