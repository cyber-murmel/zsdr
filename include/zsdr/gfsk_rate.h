/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Rate front end of the generalised GFSK receiver (SX1280 FLRC and GFSK, BLE at any bit rate):
 * planar int16 IQ at the capture rate (2 or 4 MS/s, or any rate) to the 4 samples per symbol,
 * planar int8 stream the 1 Msym/s demodulator of gfsk_demod.h takes, at any bit rate from 125
 * kb/s to 2.6 Mb/s. The Ubertooth app does not use it (it feeds the demodulator from its ring).
 *
 * Per input sample: a DC remover (single pole, optional), the NCO that takes the carrier offset
 * out (set_cfo(), or from cfo_est_hz() after the preamble), and a polyphase resampler
 * (16 taps, 64 phases, Kaiser windowed sinc from sdr_taps_init() of sdrdsp.h with its cutoff at
 * 0.95 of the lower of the two Nyquist frequencies, so it decimates and interpolates alike). The
 * output instants run on a Q32 fractional position accumulator in input samples, advanced by
 * the exact ratio in_rate / (4 bit_rate) (the error of the ratio is 2^-32 relative: one sample
 * in 2^32 outputs), so the symbol clock does not drift against the transmitter's. The 16 taps
 * span 4 output samples when decimating by 4, which suffices for the 0.26 Mb/s from 4 MS/s case;
 * the demodulator's sum of 4 puts nulls at multiples of the bit rate on top of it.
 *
 * The demodulator sees blocks of GFSK_RATE_BLK output samples whatever the chunking of the
 * input was, so the symbols are identical for any split of the same samples (the demodulator's
 * decisions depend on its push boundaries, so the boundaries are the front end's, not the
 * caller's). The demodulator core is unchanged: its decisions do not depend on the modulation
 * index except through the CFO conversion, which gfsk_rate_cfo_est_hz() does with the configured
 * index. gfsk_sym.t counts output samples (4 per symbol, at the bit rate x 4).
 */

#ifndef GFSK_RATE_H_
#define GFSK_RATE_H_

#include <stddef.h>
#include <stdint.h>

#include <zsdr/gfsk_demod.h>
#include <zsdr/sdrdsp.h>

#define GFSK_RATE_NT   16U  /* resampler taps */
#define GFSK_RATE_PHB  6U   /* log2 of the phases */
#define GFSK_RATE_PH   (1U << GFSK_RATE_PHB)
#define GFSK_RATE_BLK  256U /* output samples per demodulator push (a multiple of 16) */
#define GFSK_RATE_RATE_MIN 125000U /* bit rates accepted */
#define GFSK_RATE_RATE_MAX 2600000U

/*
 * The DC remover and NCO stage on its own, shared with the other receive paths: int16 planar IQ
 * in, int16 planar IQ out (in place is fine). The DC remover is a single pole whose estimate is an
 * exact Q(dc_shift) accumulator with rounding (a constant input is removed to the last LSB, no dead
 * band): dc_shift 0 switches it off, otherwise it is GFSK_FE_DC_MIN..GFSK_FE_DC_MAX (time constant
 * 2^dc_shift samples; below 2^10 the notch eats the signal). The NCO takes the carrier offset out,
 * exp(-j 2 pi cfo t), phase continuous over set_cfo(); the DC-removed sample is saturated to 16 bit
 * before the Q15 rotation, so nothing overflows.
 */
#define GFSK_FE_DC_MIN 10U
#define GFSK_FE_DC_MAX 20U

struct gfsk_fe {
	uint32_t in_rate_hz;
	int32_t cfo_hz;
	uint32_t ph, ph_step; /* NCO phase and step, turns in Q32 */
	int64_t dc_i, dc_q;   /* DC estimates, Q(dc_shift) */
	uint8_t dc_shift, dc_seeded, mix;
	int16_t cos_tab[SDR_COS_N];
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
	uint16_t h_q12;       /* modulation index in Q12 (2048 = 0.5): the CFO estimate only */
	uint8_t sps;          /* output samples per symbol: 4 (default, 0) feeds the demodulator, 2 only
			       * through gfsk_rate_resample16() / 8() */
	uint16_t gain_q8;     /* gain before the >> 6 to int8, Q8 (0: 256, unity: int16 = int8 << 6) */
	uint8_t dc_shift;     /* DC remover: 0 (off) or GFSK_FE_DC_MIN..GFSK_FE_DC_MAX, see gfsk_fe */
};

struct gfsk_rate {
	struct gfsk_rate_cfg cfg;
	uint64_t step;     /* input samples per output sample, Q32 */
	uint64_t next;     /* position of the next output in input samples, Q32 (absolute) */
	uint64_t nin;      /* input samples consumed */
	struct gfsk_fe fe;
	uint8_t w;
	uint16_t fill;     /* output samples in the staging planes */
	struct gfsk_demod demod;
	int16_t taps[(GFSK_RATE_PH + 1U) * GFSK_RATE_NT];
	/* Resampler history, each plane mirrored so that the window is contiguous. */
	int16_t hi[2U * GFSK_RATE_NT], hq[2U * GFSK_RATE_NT];
	/* The demodulator's input: GFSK_IN_HIST of history, the block, GFSK_IN_TAIL of slack. */
	int8_t bi[GFSK_IN_HIST + GFSK_RATE_BLK + GFSK_IN_TAIL] __attribute__((aligned(16)));
	int8_t bq[GFSK_IN_HIST + GFSK_RATE_BLK + GFSK_IN_TAIL] __attribute__((aligned(16)));
};

/** Set up (tables, demodulator emitting always). 0, or -EINVAL for a rate outside the limits. */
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
 * Carrier offset from the two slicing levels the demodulator has learned (the preamble's mean
 * discriminator values), Hz, using the configured modulation index; 0 until it has levels. Feed
 * it to gfsk_rate_set_cfo() together with the offset already taken out. The levels are sines of the
 * deviation, so the estimate is linear (about 20 percent) up to an offset of 0.1 bit rates and
 * saturates beyond; take the rest out in a second step.
 */
int32_t gfsk_rate_cfo_est_hz(const struct gfsk_rate *rate);

#endif /* GFSK_RATE_H_ */
