/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Two samples per symbol GFSK / MSK receiver (SX1280 FLRC, GFSK, BLE at any bit rate), the
 * alternative to the 4 samples per symbol chain of gfsk_rate.h plus the Ubertooth core
 * (gfsk_demod.h): planar int16 IQ at the capture rate (any rate of at least 2 samples per
 * symbol, normally 4 or 2 MS/s) to bits with soft values for gfsk_sync.h. Not used by the
 * Ubertooth app.
 *
 * Samples per symbol window: 2 to about 21 (Fin / Rb; the filter has about 3 Fin / Rb taps and
 * the polyphase table is sized for that). 4 MS/s therefore covers 0.19 to 2 Mb/s, 2 MS/s 0.1 to
 * 1 Mb/s: a framer that wants 0.125 and 0.25 Mb/s runs them from a 2 MS/s ring (16 and 8
 * samples per symbol, tested), the FLRC rates 0.26 to 1.3 Mb/s from 4 MS/s. Not supported (and
 * not tested): 2 Mb/s at modulation index 1.0 from a 4 MS/s capture, where the signal's 2 Rb
 * wide spectrum has no room left in 2 samples per symbol.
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
 * its response at DC forced to exactly zero (the row's DC sum times a sine window over the taps
 * is subtracted from it; a boxcar would leave -16 dB of row dependent distortion in the signal
 * band, the sine window -27 dB), so a constant ADC offset or LO leakage is removed whatever its
 * size. That is not an infinitely deep notch: the notch is about -26 dB at 50 kHz, -18 dB at
 * 100 kHz and -12 dB at +-200 kHz (1.3 Mb/s, 10 taps; much narrower at lower rates, -58 dB at
 * 200 kHz for 0.26 Mb/s), so the 1/f noise and a drifting offset near DC are attenuated only
 * that much. The signal's main lobe (+-0.5 Rb around if_hz + cfo_hz) should stay out of it: keep
 * if_hz + cfo_hz - 0.5 Rb above about 200 kHz at 1.3 Mb/s (IF 1 MHz: a carrier offset down to
 * -0.1 Rb; the placement rule below only keeps the 99 percent edge from DC), and above a few tens
 * of kHz at the lower rates. The cost of complex taps: 4 real MACs a tap
 * instead of 2, about 12 MAC per input sample more at 1.3 Mb/s (10 taps) than a per-sample mixer
 * (4 MAC), so the benefit of translating inside the filter is the exact DC null, not cycles
 * (test_op_counts prints the numbers). With if_hz = 0 the same code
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
 * Modulation index (cfg.h_q12, 0: 0.5): the one symbol detector's metric is sin(pi h), which
 * vanishes at h 1.0, so from h 0.8 the half symbol detector is selected automatically (its
 * metric is 2 sin(pi h / 2), still full size at h 1.0) when cfg.det is left at its default;
 * h >= 2 is refused with -EINVAL. The soft value is scaled by the detector's own nominal metric,
 * so a clean symbol is about +-512 at any h. Acquisition, the CFO estimate and the timing loop
 * work at h 1.0 (round trips with noise and carrier offset at 0.25, 1 and 1.3 Mb/s, BT 0.5 to
 * 1.0). Between h 1 and 2 nothing is tested, and h > 1 waits for later work.
 *
 * Fallback without the estimator: GFSK_D2_NO_CFO_EST with cfg.cfo_hz holds a fixed offset and is
 * tested for both signs at h 0.5 and 1.0.
 *
 * Acquisition (gfsk_d2_acquire(), or the optional power trigger): on the alternating preamble
 * the products d[n] d[n+1] are all exp(j 2 pi 2 cfo / Rb) (the data terms cancel), whatever the
 * sampling phase, so one stage of cfg.acq_syms symbols (10) closes the timing loop with a wide
 * bandwidth and sums the products at once (not those of the first 3 symbols: the burst start and
 * the loop pulling in biased the estimate by -0.015 Rb); one arctangent turns the sum into the
 * offset, which goes to the output rotator; then the loop narrows for the data. The offset the estimator can
 * take is below Rb / 4. The carrier offset starts from the nominal cfg.cfo_hz at every
 * acquisition. After the sync word is found, gfsk_d2_refine_cfo() refines it on the known bits (the
 * acquisition's estimate reaches into the non alternating part when the preamble is short).
 *
 * The timing loop is frozen when the power falls 12 dB below its peak (end of burst), so the
 * clock estimate (gfsk_d2_clock_ppm(): the mean of the loop's frequency term since tracking began, then a
 * running average over 256 symbols; the term is limited to 3 * 2^-11 of the symbol step, so at most 1465 ppm
 * is reported) can be read after the packet.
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
/* Symbols of d kept for the data aided CFO refinement, and the longest pattern it fits. A sync match is
 * found up to a block (66 symbols) and a run of the search (64) after its end, so the window has to hold
 * the 52 bit FLRC marker on top of that. */
#define GFSK_D2_DH     256U
#define GFSK_D2_RF_LEN 64U
#define GFSK_D2_RATE_MIN 125000U
#define GFSK_D2_RATE_MAX 2600000U

enum gfsk_d2_det {
	GFSK_D2_DET_SYMBOL = 0, /* one symbol differential detector (default) */
	GFSK_D2_DET_HALF = 1,   /* two half symbol products summed */
};

/* gfsk_d2_cfg.flags */
#define GFSK_D2_NO_CFO_EST 0x01U /* acquire() closes the timing loop only, the NCO stays */
/* The burst does not start with a clean alternating preamble (FLRC's is not, and the trigger may fire
 * inside the ramp): the offset is estimated from the pairs of differing bits, taken from the angle
 * between consecutive d (the offset cancels in it), the window extended until two pairs differ, and
 * the sum of all pairs kept when a third of the pairs differ (its noise is lowest). The extension ends
 * at the latest when the framer has found a sync word (gfsk_d2_hold()) or fitted the offset itself
 * (gfsk_d2_refine_cfo()), so it does not run on into the frame. The clean
 * alternating preamble (default) always uses all pairs. */
#define GFSK_D2_ACQ_MIXED 0x02U
/* While idle, a slice of 64 input samples whose raw power is below 1.5 times the raw floor is skipped
 * without its symbol events (the trigger sees the noise floor unchanged). Not bit-exact with the
 * per symbol path: a burst loses at most the symbols of the slice before the one that raises the power. */
#define GFSK_D2_IDLE_GATE 0x04U
/* The timing loop of the acquisition can hang half a symbol off the preamble: the detector then measures
 * from the middle of one symbol to the middle of the next, an alternating preamble cancels and every d looks
 * like the bare carrier, with no pair of differing symbols. The loop's error is zero there too, so it takes
 * a dozen symbols to leave (the sync word of a short preamble is gone by then). With this flag the
 * acquisition moves the instants by half a symbol once when ACQ_RETIME_PAIRS pairs have shown no difference,
 * and starts its sums again. A preamble of equal bits would be moved for nothing, harmlessly. */
#define GFSK_D2_ACQ_RETIME 0x08U

/** Counters of the bursts the trigger started (see gfsk_d2_get_stats()), samples in input samples. */
struct gfsk_d2_stats {
	uint32_t bursts;        /* bursts started by the trigger */
	uint32_t false_starts;  /* released after fewer than GFSK_D2_FALSE_SYMS symbols, no frame ended in them */
	uint32_t false_samples; /* samples the false starts held the receiver, trigger to release */
	uint32_t frame_ends; /* trigger bursts with gfsk_d2_frame_end() called, ended by the release
			      * or by a reset (the stream broke off) after it, so also those not
			      * released yet */
	uint32_t tail_samples;  /* samples from gfsk_d2_frame_end() to the release, summed over those bursts */
};

/** A burst released with fewer symbols than this (and no frame end) was a false start. */
#define GFSK_D2_FALSE_SYMS 32U

struct gfsk_d2_cfg {
	uint32_t in_rate_hz;  /* input sample rate, Hz: 2 to about 21 samples per symbol */
	uint32_t bit_rate_hz; /* symbol rate, Hz */
	int32_t if_hz;        /* intermediate frequency the signal sits at (0: baseband), Hz; the filter
			       * translates it to DC, see the IF placement rule above */
	int32_t cfo_hz;       /* carrier offset on top of the IF, Hz (the signal sits at if_hz + cfo_hz) */
	uint16_t bt_q8;       /* receive filter BT in Q8 (0: 0.7; not the transmitter's BT) */
	uint16_t h_q12;       /* modulation index in Q12 (2048 = 0.5), 0 means 2048; below 8192 (h < 2) */
	uint8_t dc_shift;     /* DC remover before the filter: 0 (off, with an IF the filter's exact null
			       * at DC does it) or GFSK_FE_DC_MIN..GFSK_FE_DC_MAX */
	uint8_t det;          /* enum gfsk_d2_det; the symbol detector is replaced by the half symbol one
			       * at h >= 0.8 (see the detection paragraph) */
	uint8_t flags;
	uint8_t trig_db;      /* 0: always in tracking mode, the caller calls gfsk_d2_acquire();
			       * else: acquire by itself when the running mean (about 7 symbols) of the power is
			       * trig_db dB above the noise floor (set over the first 16 symbols), and fall back to idle
			       * when the burst ends. At 12 to 14 dB Eb/N0 the filtered signal is only about 8 to
			       * 10 dB above the filter output noise, so use 5 (a 9 dB threshold never fires there).
			       * After acquisition a medium bandwidth timing loop settles the first 48 symbols
			       * before the tracking one takes over. */
	uint8_t acq_syms;     /* symbols of the acquisition: wide timing loop and CFO sum (0: 10, at most 127: more is clamped) */
	uint16_t bl_acq_q12;  /* loop noise bandwidth x symbol time while acquiring, Q12 (0: 0.3) */
	uint16_t bl_track_q12; /* ... while tracking, Q12 (0: 0.011) */
};

/* gfsk_d2_sym.flags */
#define GFSK_D2_SYM_FIRST  0x01U /* the first symbol of a burst (since gfsk_d2_acquire() or the reset) */
#define GFSK_D2_SYM_RETUNE 0x02U /* the acquisition has just changed the carrier offset: the symbols before this one were
				  * decided with the old one (gfsk_d2_ring_sym() decides them again) */

/* One symbol: the decision about the symbol that ended at input sample t. */
struct gfsk_d2_sym {
	uint32_t t;    /* input sample index of the symbol's end instant (wraps at 2^32) */
	int16_t soft;  /* signed, positive: a 1; |soft| 512 is a clean symbol */
	uint8_t bit;
	uint8_t flags; /* GFSK_D2_SYM_* */
};

enum gfsk_d2_state {
	GFSK_D2_IDLE = 0, /* waiting for the trigger (trig_db != 0 only) */
	GFSK_D2_ACQ,      /* wide timing loop and CFO sum on the alternating preamble */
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
	int32_t fr_avg;       /* its slow average (the clock estimate), same unit */
	int32_t cfo_now;      /* the carrier offset the rotator takes out now, Hz (cfg.cfo_hz: nominal) */
	uint64_t last_pos;    /* position of the last filter output, input samples Q32 */
	int32_t ppk;          /* peak of the symbol power, decaying (end of burst detection) */
	uint32_t nsym;        /* symbols emitted */
	uint8_t fresh;        /* GFSK_D2_SYM_FIRST for the next symbol emitted */
	uint8_t retune;       /* GFSK_D2_SYM_RETUNE for the next symbol emitted */
	int32_t rt_ym_i, rt_ym_q, rt_de_i, rt_de_q, rt_dm_i, rt_dm_q; /* the last mid, edge d and mid d (ACQ_RETIME) */
	int64_t rt_edge, rt_mid; /* the sums of the phase movements of the edge and the mid d */
	uint8_t retimed;      /* the instants have been moved by ACQ_RETIME in this burst */
	int64_t jump;         /* the half symbol move of ACQ_RETIME, Q32 samples, applied with the next step's correction */
	struct gfsk_d2_stats stats;
	uint32_t t_start, t_end; /* the time of the trigger, and of the end of the frame (gfsk_d2_frame_end()) */
	uint32_t t_release;   /* the time the last burst was released */
	uint8_t released;     /* a burst was released and no frame end was given for it */
	uint8_t frame_ended;  /* gfsk_d2_frame_end() was called in this burst */
	uint8_t held;         /* gfsk_d2_hold(): a sync candidate is in, the acquisition's extension ends at its window */
	uint8_t locked;       /* gfsk_d2_refine_cfo() applied an estimate: the acquisition's must not replace it */
	uint32_t nsym0;       /* ... before this burst's acquisition began */
	uint32_t dropped;     /* symbols that did not fit the output */
	int16_t dh_i[GFSK_D2_DH], dh_q[GFSK_D2_DH]; /* d of the last symbols, normalised */
	int32_t kp_acq, ki_acq, kp_mid, ki_mid, kp_trk, ki_trk; /* loop gains, Q32 samples per unit of Q12 error */
	int32_t ym_i, ym_q, yp_i, yp_q; /* the midpoint, the previous symbol instant */
	int32_t dp_i, dp_q;   /* the previous symbol's d, normalised (CFO stages) */
	int64_t sum_i, sum_q; /* sum of d[n] d[n+1] over the pairs of differing bits */
	int64_t all_i, all_q; /* the same over all pairs */
	int16_t diff_thr;     /* Q15: cos of the angle between d of equal and differing bits is below it */
	uint8_t ndiff, npair;
	int32_t pavg;         /* running power at the symbol instants */
	int32_t nfloor;       /* noise floor of that power (trigger) */
	uint32_t rawfloor;    /* mean raw power of a quiet slice (GFSK_D2_IDLE_GATE), 0: not yet seeded */
	int32_t pfast;        /* fast running mean of the symbol power (trigger) */
	int32_t pd[8];        /* the last symbol powers while idle (the floor takes them 8 symbols late) */
	uint8_t pdi;
	uint8_t warm;         /* symbols that have set the noise floor */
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
	int16_t taps_i[(GFSK_D2_PH + 1U) * GFSK_D2_NT_MAX] __attribute__((aligned(16))); /* vector kernel: 16 byte rows, zero past nt */
	int16_t taps_q[(GFSK_D2_PH + 1U) * GFSK_D2_NT_MAX];
	uint32_t ps;          /* (if_hz + cfo_hz) / in_rate, turns per input sample, Q32 */
	uint32_t ps_tab[GFSK_D2_PH]; /* the fraction of the phase at each row of the grid: (row << (32 - PHB)) * ps >> 32 */
	uint32_t ph_off;      /* the output rotator's phase offset, turns Q32 (keeps it continuous) */
	uint32_t rssi;        /* running mean of the filter output power at the symbol instants, before
			       * the magnitude limiter (so linear up to the input's own saturation) */
	uint16_t soft_q12;    /* soft value gain, Q12: a clean symbol is +-512 at any index */
	uint8_t lowif;        /* complex taps (if_hz != 0) */
	/* History, each plane mirrored so that the window is contiguous. */
	int16_t hi[2U * GFSK_D2_RS], hq[2U * GFSK_D2_RS];
};

/** Set up. 0, or -EINVAL for a rate outside the limits or a filter beyond GFSK_D2_NT_MAX taps. */
int gfsk_d2_init(struct gfsk_d2 *recv, const struct gfsk_d2_cfg *cfg);

/** Forget the stream (history, positions, loop, acquisition); configuration and CFO are kept. */
void gfsk_d2_reset(struct gfsk_d2 *recv);

/** Set the nominal carrier offset (on top of the IF) and take it out now, phase continuous at the
 * last filter output. */
void gfsk_d2_set_cfo(struct gfsk_d2 *recv, int32_t cfo_hz);

/** The carrier offset the rotator takes out now (the estimate included), Hz. */
int32_t gfsk_d2_cfo_hz(const struct gfsk_d2 *recv);

/** Whether gfsk_d2_refine_cfo() applied an estimate in this burst. */
static inline bool gfsk_d2_cfo_locked(const struct gfsk_d2 *recv)
{
	return recv->locked != 0U;
}

/** Take the offset back to @p cfo_hz (phase continuous) and set the lock as it was: undoes an
 * applied gfsk_d2_refine_cfo() whose match the framer rejected. */
void gfsk_d2_restore_cfo(struct gfsk_d2 *recv, int32_t cfo_hz, bool locked);

/** A burst begins now: run the acquisition (timing and CFO together) on the alternating preamble.
 * The carrier offset goes back to the nominal cfg.cfo_hz first: no packet inherits the last one's. */
void gfsk_d2_acquire(struct gfsk_d2 *recv);

/** Acquired: the acquisition stage is over, the loop is in tracking. */
static inline bool gfsk_d2_tracking(const struct gfsk_d2 *recv)
{
	return recv->state == GFSK_D2_TRACK;
}

/** Signal power at the filter output, a running mean (1/8) over the symbol instants, in input
 * LSB squared (|y|^2 of the complex int16 samples; the filter has unit gain at DC and the signal
 * band). Taken before the magnitude limiter, so it stays linear for any input level up to the
 * int16 saturation, whatever the loop's own scaling. Runs in every state (the noise power while
 * idle). 0 until the first symbol instant. */
uint32_t gfsk_d2_power(const struct gfsk_d2 *recv);

/** The same in 1/100 dB (10 log10 of gfsk_d2_power(), relative to 1 LSB^2, error below 0.05 dB),
 * INT32_MIN while there is no power. For display and tests, no float. */
int32_t gfsk_d2_power_db(const struct gfsk_d2 *recv);

/** The sample clock offset the timing loop has found, in ppm of the bit rate (positive: the
 * transmitter's symbols are longer than the nominal). Division: for display and tests.
 */
int32_t gfsk_d2_clock_ppm(const struct gfsk_d2 *recv);

/** Symbols one gfsk_d2_push() of @p n_in samples emits at most (the timing loop cannot step below
 * half a symbol, so this is twice the nominal count: no symbol is ever dropped with this size). */
size_t gfsk_d2_out_cap(const struct gfsk_d2 *recv, size_t n_in);

/** The framer has delivered a frame that ended at @p end_sample (the t of the symbols): the samples from there to the release of the burst are counted. */
void gfsk_d2_frame_end(struct gfsk_d2 *recv, uint32_t end_sample);

/** The counters since gfsk_d2_init(). */
void gfsk_d2_get_stats(const struct gfsk_d2 *recv, struct gfsk_d2_stats *out);

/** Symbols dropped because the output was full (0 with out_cap sized by gfsk_d2_out_cap()). */
uint32_t gfsk_d2_dropped(const struct gfsk_d2 *recv);

/**
 * Data aided refinement of the carrier offset on a known pattern (the sync word, or the marker in
 * front of it) that was just found: @p pattern (bit 0 sent first, in the bit domain of the emitted
 * symbols, @p len bits, 3 to GFSK_D2_RF_LEN) ended @p back symbols before the newest emitted one (of this
 * burst). The phase steps d of its interior symbols are fitted to c + s th0 + (s_prev + s_next) th1
 * (s = +-1 the symbol's bit): c is the offset left, th0 the symbol's own step, th1 the leakage of the
 * neighbours (the filters' ISI). The fit makes no assumption on the data and is unbiased by the ISI,
 * where the product of the ones' and the zeros' sums is not; with 20 bits it holds to about 1 % of Rb
 * at 12 dB Eb/N0. Returns the refined carrier offset in Hz (on top of the IF), or INT32_MIN when the
 * pattern is out of the ring or has only ones or only zeros. With @p apply the rotator takes it over
 * (phase continuous) and the ring of d is rotated with it (gfsk_d2_ring_sym() sees the new offset); the
 * acquisition's own estimate no longer replaces it for the rest of the burst.
 * The ring holds the d of the burst's symbols as if the current offset had been in force all along
 * (every change of the offset rotates it).
 */
int32_t gfsk_d2_refine_cfo(struct gfsk_d2 *recv, uint32_t back, uint64_t pattern, unsigned int len,
			   bool apply);

/** The decision (0 or 1) and soft value of the symbol that ended @p back symbols before the newest one
 * (of this burst), redone from the ring of d with the offset now in force (after a change of the
 * offset); -1 when the symbol is out of the ring or the half symbol detector is selected (no d to
 * redo it from). */
int gfsk_d2_ring_sym(const struct gfsk_d2 *recv, uint32_t back, int16_t *soft);

/**
 * The framer has a sync candidate (it is not sure yet which one is the word): the acquisition's
 * extension (GFSK_D2_ACQ_MIXED) ends with its window of cfg.acq_syms symbols instead of running on into
 * the frame. The offset estimate of that window is applied as usual; refining it from the chosen
 * candidate (gfsk_d2_refine_cfo()) follows. Lasts until the next acquisition.
 */
void gfsk_d2_hold(struct gfsk_d2 *recv);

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
