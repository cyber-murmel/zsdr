/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Rate front end of the generalised GFSK receiver (SX1280 FLRC and GFSK, BLE at any bit rate):
 * planar int16 IQ at the capture rate (2 or 4 MS/s, or any rate) to the 4 samples per symbol,
 * planar int8 stream the 1 Msym/s demodulator of gfsk_demod.h takes, at any bit rate from 125
 * kb/s to 2.6 Mb/s. The Ubertooth app does not use it (it feeds the demodulator from its ring).
 *
 * Per input sample: the gfsk_fe stage (DC remover, NCO that takes the carrier offset out, set_cfo()
 * or gfsk_rate_cfo_est_hz() after the preamble), then a polyphase resampler (64 phases, nearest phase
 * with a 65th row for the round up, Kaiser windowed sinc from zdsp_rs_taps_init() of zdsp/rs.h, its cutoff at
 * 0.95 of the lower of the two Nyquist frequencies, so it decimates and interpolates alike). The
 * tap count follows the decimation ratio, 8 output samples of span: 16 taps up to a ratio of 2, then
 * 8 x ratio, 64 at most: a ratio above 8 is refused with -EINVAL (125 kb/s from 4 MS/s at 4 samples per
 * symbol is the largest accepted). With them the noise that folds into +-1 bit rate at 125 kb/s from 4 MS/s costs
 * below 0.01 dB (16 fixed taps cost 0.4 dB), and the in-band droop is 0.15 dB. The output instants run on
 * a Q32 fractional position accumulator in input samples, advanced by the exact ratio in_rate / (sps x
 * bit_rate) (relative to the input count, so it never grows: any number of samples is fine; the error
 * of the ratio is 2^-32 relative, a sample in 2^32 outputs), so the symbol clock does not drift against
 * the transmitter's.
 *
 * Cost, plain C on the ESP32-S3 (no zero overhead loop, 2 loads and 2 MACs per tap and plane, about
 * 3 cycles per tap and plane): 6 x nt + 25 cycles per output sample, so per input sample
 * (6 x nt + 25) / ratio with ratio = in rate / out rate (at least 1 for the cost; an interpolating
 * ratio below 1 pays per output). Examples at 240 MHz: 1 Mb/s from 4 MS/s (ratio 1, 16 taps) 121
 * cycles per input sample, 484 Mcycles/s; 125 kb/s from 4 MS/s (ratio 8, 64 taps) 51 cycles, 204
 * Mcycles/s; 325 kb/s from 4 MS/s (ratio 3.08, 32 taps) 70 cycles, 282 Mcycles/s. Plus the DC remover and
 * NCO (about 30 cycles per input sample) and the demodulator: plain C does not run real time at any
 * bit rate from 4 MS/s (from 2 MS/s only the lowest rates). Plan, not done: the PIE kernel zdsp_rs_run
 * (the S3 kernel) is not a drop-in for emit_output(): it needs the history as a mirrored
 * ZDSP_RS_HBUF = 512 sample buffer (not nt), an absolute Q22 position instead of rel, and the tap rows
 * and buffers aligned(16); the history and position bookkeeping of front_sample() change with it.
 *
 * The demodulator sees blocks of GFSK_RATE_BLK output samples whatever the chunking of the
 * input was, so the symbols are identical for any split of the same samples (the demodulator's
 * decisions depend on its push boundaries, so the boundaries are the front end's, not the
 * caller's). The demodulator core is unchanged. gfsk_sym.t counts output samples (4 per symbol, at the bit rate x 4).
 */

#ifndef GFSK_RATE_H_
#define GFSK_RATE_H_

#include <stddef.h>
#include <stdint.h>

#include <zsdr/gfsk_demod.h>
#include <zdsp/rs.h>
#include <zdsp/zdsp.h>

#define GFSK_RATE_NT_MIN 16U /* resampler taps at least */
#define GFSK_RATE_NT_MAX 64U /* and at most */
#define GFSK_RATE_PHB  6U   /* log2 of the phases */
#define GFSK_RATE_PH   (1U << GFSK_RATE_PHB)
#define GFSK_RATE_BLK  256U /* output samples per demodulator push (a multiple of 16) */
#define GFSK_RATE_RATE_MIN 125000U /* bit rates accepted */
#define GFSK_RATE_RATE_MAX 2600000U

/*
 * The DC remover and NCO stage on its own, shared with the other receive paths: int16 planar IQ
 * in, int16 planar IQ out (in place is fine). The DC remover is a single pole whose estimate is an
 * exact Q(dc_shift) accumulator with rounding (a constant input is removed to the last LSB, no dead
 * band), started as the mean of the first GFSK_FE_DC_SEED samples (a stream that starts on a burst
 * does not leave its first samples as the offset): dc_shift 0 switches it off, otherwise it is GFSK_FE_DC_MIN..GFSK_FE_DC_MAX (time constant
 * 2^dc_shift samples; below 2^10 the notch eats the signal). The NCO takes the carrier offset out,
 * exp(-j 2 pi cfo t), phase continuous over set_cfo(); the DC-removed sample is saturated to 16 bit
 * before the Q15 rotation, so nothing overflows.
 */
#define GFSK_FE_DC_MIN 10U
#define GFSK_FE_DC_MAX 20U
#define GFSK_FE_DC_SEED 32U /* the DC estimate starts as the mean of this many samples */

struct gfsk_fe {
	uint32_t in_rate_hz;
	int32_t cfo_hz;
	uint32_t ph, ph_step; /* NCO phase and step, turns in Q32 */
	int64_t dc_i, dc_q;   /* DC estimates, Q(dc_shift) */
	int32_t sum_i, sum_q; /* sums of the first GFSK_FE_DC_SEED samples */
	uint8_t dc_shift, dc_seed_n, mix;
	int16_t cos_tab[ZDSP_COS_N];
};

/** 0, or -EINVAL for in_rate_hz 0 or a dc_shift outside 0 and GFSK_FE_DC_MIN..GFSK_FE_DC_MAX. */
int gfsk_fe_init(struct gfsk_fe *front, uint32_t in_rate_hz, uint8_t dc_shift, int32_t cfo_hz);

/** Forget the stream (DC estimate, NCO phase); the configuration is kept. */
void gfsk_fe_reset(struct gfsk_fe *front);

/** Change the carrier offset taken out, effective from the next sample, phase continuous. */
void gfsk_fe_set_cfo(struct gfsk_fe *front, int32_t cfo_hz);

/** @p count samples through DC remover and NCO; @p out_i may be @p in_i (likewise q). */
void gfsk_fe_run(struct gfsk_fe *front, const int16_t *in_i, const int16_t *in_q, size_t count,
		 int16_t *out_i, int16_t *out_q);

struct gfsk_rate_cfg {
	uint32_t in_rate_hz;  /* sample rate of the input, Hz */
	uint32_t bit_rate_hz; /* symbol rate, Hz */
	int32_t cfo_hz;       /* carrier offset to take out (the signal sits at +cfo_hz), Hz */
	uint16_t h_q12;       /* modulation index in Q12 (2048 = 0.5), 0 means 2048: for the callers (the
			       * estimator needs none); informational */
	uint8_t sps;          /* output samples per symbol: 4 (default, 0) feeds the demodulator, 2 only
			       * through gfsk_rate_resample16() / 8() */
	uint16_t gain_q8;     /* gain before the >> 6 to int8, Q8 (0: 256, unity: int16 = int8 << 6) */
	uint8_t dc_shift;     /* DC remover: 0 (off) or GFSK_FE_DC_MIN..GFSK_FE_DC_MAX, see gfsk_fe */
};

struct gfsk_rate {
	struct gfsk_rate_cfg cfg;
	uint64_t step;     /* input samples per output sample, Q32 */
	int64_t rel;       /* position of the next output relative to the input count, Q32 */
	uint64_t nin;      /* input samples consumed (a statistic: the logic never reads it) */
	int64_t cfo_re, cfo_im; /* sum of z[n] conj(z[n-1]) of the output while estimating the CFO */
	int16_t prev_i, prev_q;
	uint8_t cfo_on, prev_valid;
	uint8_t nt;        /* taps in use */
	struct gfsk_fe fe;
	uint8_t w;
	uint16_t fill;     /* output samples in the staging planes */
	struct gfsk_demod demod;
	int16_t taps[(GFSK_RATE_PH + 1U) * GFSK_RATE_NT_MAX];
	/* Resampler history, each plane mirrored so that the window is contiguous. */
	int16_t hi[2U * GFSK_RATE_NT_MAX], hq[2U * GFSK_RATE_NT_MAX];
	/* The demodulator's input: GFSK_IN_HIST of history, the block, GFSK_IN_TAIL of slack. */
	int8_t bi[GFSK_IN_HIST + GFSK_RATE_BLK + GFSK_IN_TAIL] __attribute__((aligned(16)));
	int8_t bq[GFSK_IN_HIST + GFSK_RATE_BLK + GFSK_IN_TAIL] __attribute__((aligned(16)));
};

/**
 * Set up (tables, demodulator emitting always). 0, or -EINVAL for a rate outside the limits, a
 * decimation by more than 8, or a bad dc_shift.
 */
int gfsk_rate_init(struct gfsk_rate *rate, const struct gfsk_rate_cfg *cfg);

/** Forget the stream (history, positions, demodulator); the configuration and CFO are kept. */
void gfsk_rate_reset(struct gfsk_rate *rate);

/** Change the carrier offset taken out, effective from the next input sample, phase continuous. */
void gfsk_rate_set_cfo(struct gfsk_rate *rate, int32_t cfo_hz);

/** Output sample rate, cfg.sps times the bit rate. */
static inline uint32_t gfsk_rate_out_hz(const struct gfsk_rate *rate)
{
	return rate->cfg.sps * rate->cfg.bit_rate_hz;
}

/** Symbols one gfsk_rate_push() of @p n_in samples can emit at most (size of the caller's out). */
size_t gfsk_rate_out_cap(const struct gfsk_rate *rate, size_t n_in);

/**
 * @brief Run @p n input samples (planar int16, DC at the carrier minus cfo_hz) through the chain.
 * @return Symbols written to @p out (at most out_cap: the rest is dropped, size it with
 *         gfsk_rate_out_cap()). They trail the input by the demodulator's look-ahead.
 */
size_t gfsk_rate_push(struct gfsk_rate *rate, const int16_t *i, const int16_t *q, size_t n,
		      struct gfsk_sym *out, size_t out_cap);

/*
 * The resampled stream itself, for a receive path of its own (the 2 samples per symbol one):
 * the same chain (DC, NCO, resampler at cfg.sps x bit rate) without the demodulator. 16 bit
 * planes keep the input's scale (times gain_q8), 8 bit planes are the int16 value >> 6 as the
 * demodulator takes them. At most @p cap samples are written (size it with
 * gfsk_rate_resample_cap()); the count is returned. Chunk-split invariant. Do not mix with
 * gfsk_rate_push() on one stream.
 */
size_t gfsk_rate_resample16(struct gfsk_rate *rate, const int16_t *i, const int16_t *q, size_t n,
			    int16_t *oi, int16_t *oq, size_t cap);
size_t gfsk_rate_resample8(struct gfsk_rate *rate, const int16_t *i, const int16_t *q, size_t n,
			   int8_t *oi, int8_t *oq, size_t cap);
size_t gfsk_rate_resample_cap(const struct gfsk_rate *rate, size_t n_in);

/** End of a stream: the samples staged and the symbols still in the look-ahead. */
size_t gfsk_rate_flush(struct gfsk_rate *rate, struct gfsk_sym *out, size_t out_cap);

/**
 * Carrier offset estimate over a preamble: gfsk_rate_cfo_start() before it, gfsk_rate_cfo_stop() after
 * it, gfsk_rate_cfo_est_hz() the offset left in the resampled stream, Hz (new cfo_hz is the offset
 * already taken out plus this one, to be given to gfsk_rate_set_cfo(); 0 before any product).
 * It is the argument of the sum of z[n] conj(z[n - 1]) over the output samples: over an alternating
 * preamble (or any balanced data) the mean frequency is the offset whatever the modulation index
 * and the Gaussian filter, and the sum is weighted by the amplitude, so noise only blurs it. The
 * range is set by the resampler's passband, not by the phase wrap: the signal at the offset plus
 * and minus half its occupied band, Rb (1 + h) / 2, must stay below the cutoff 0.475 min(in rate, out
 * rate), so |offset| < 0.475 min(in, 4 Rb) - Rb (1 + h) / 2 (4 sps; for example 1.15 Rb at 325 kb/s
 * from 4 MS/s with h 0.5, 0.2 Rb at 1 Mb/s from 2 MS/s); the phase step itself is unambiguous up
 * to half the output rate. Beyond it the signal is attenuated and the estimate biased towards zero. Chunk-split invariant; works for sps 2 too.
 */
void gfsk_rate_cfo_start(struct gfsk_rate *rate);
void gfsk_rate_cfo_stop(struct gfsk_rate *rate);
int32_t gfsk_rate_cfo_est_hz(const struct gfsk_rate *rate);

#endif /* GFSK_RATE_H_ */
