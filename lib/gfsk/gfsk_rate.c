/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Rate front end of the generalised GFSK receiver, see gfsk_rate.h for the design.
 */

#include <zsdr/gfsk_rate.h>

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif

#define CUTOFF_Q8    243   /* 0.95 of the lower Nyquist frequency, Q8 */
#define STEP_FRAC    32U
#define ROW_ROUND    (1ULL << (STEP_FRAC - GFSK_RATE_PHB - 1U))
#define RATIO_MAX    8U  /* decimation refused above: 8 output samples of span in 64 taps */
#define SPAN_OUT     8U  /* output samples the filter spans */
#define NCO_FRAC     32U
#define FE_SLICE     64U /* input samples through the front end per call */

_Static_assert(GFSK_RATE_BLK % 16U == 0U, "the demodulator's vector unit takes aligned blocks");
_Static_assert((GFSK_IN_HIST % 16U) == 0U, "the history keeps the block aligned");
_Static_assert(GFSK_RATE_NT_MAX < 256U, "the tap count fits its byte");

static uint32_t nco_step(const struct gfsk_fe *front, int32_t cfo_hz)
{
	/* The carrier sits at +cfo: multiply by exp(-j 2 pi cfo t), conjugating the table's turn. */
	int64_t turns = ((int64_t)cfo_hz * ((int64_t)1 << NCO_FRAC)) / (int64_t)front->in_rate_hz;

	return (uint32_t)turns;
}

void gfsk_fe_set_cfo(struct gfsk_fe *front, int32_t cfo_hz)
{
	front->cfo_hz = cfo_hz;
	front->ph_step = nco_step(front, cfo_hz);
	front->mix = cfo_hz != 0 ? 1U : 0U;
}

void gfsk_fe_reset(struct gfsk_fe *front)
{
	front->ph = 0;
	front->dc_i = 0;
	front->dc_q = 0;
	front->dc_seed_n = 0;
	front->sum_i = 0;
	front->sum_q = 0;
}

int gfsk_fe_init(struct gfsk_fe *front, uint32_t in_rate_hz, uint8_t dc_shift, int32_t cfo_hz)
{
	if (in_rate_hz == 0U || (dc_shift != 0U && (dc_shift < GFSK_FE_DC_MIN || dc_shift > GFSK_FE_DC_MAX))) {
		return -EINVAL;
	}
	front->in_rate_hz = in_rate_hz;
	front->dc_shift = dc_shift;
	sdr_cos_init(front->cos_tab);
	gfsk_fe_set_cfo(front, cfo_hz);
	gfsk_fe_reset(front);
	return 0;
}

/* One plane through the single pole: acc holds the estimate times 2^shift, rounded when read. */
static inline int32_t dc_remove(int64_t *acc, int32_t value, uint32_t shift)
{
	int32_t est = (int32_t)((*acc + ((int64_t)1 << (shift - 1U))) >> shift);

	*acc += value - est;
	return value - est;
}

/* One plane while the mean of the first GFSK_FE_DC_SEED samples is built: it becomes the estimate. */
static inline int32_t seed_remove(const struct gfsk_fe *front, int32_t *sum, int64_t *acc, int32_t value,
				  uint32_t shift)
{
	int32_t est;

	*sum += value;
	*acc = ((int64_t)*sum * ((int64_t)1 << shift)) / (int64_t)(front->dc_seed_n + 1U);
	est = (int32_t)((*acc + ((int64_t)1 << (shift - 1U))) >> shift);
	return value - est;
}

void gfsk_fe_run(struct gfsk_fe *front, const int16_t *in_i, const int16_t *in_q, size_t count,
		 int16_t *out_i, int16_t *out_q)
{
	const uint32_t dc_sh = front->dc_shift;

	for (size_t idx = 0; idx < count; idx++) {
		int32_t val_i = in_i[idx], val_q = in_q[idx];

		if (dc_sh != 0U) {
			if (front->dc_seed_n < GFSK_FE_DC_SEED) {
				/* The first samples: the estimate is their running mean, not yet the pole. */
				val_i = sdr_sat16(seed_remove(front, &front->sum_i, &front->dc_i, val_i, dc_sh));
				val_q = sdr_sat16(seed_remove(front, &front->sum_q, &front->dc_q, val_q, dc_sh));
				front->dc_seed_n++;
			} else {
				val_i = sdr_sat16(dc_remove(&front->dc_i, val_i, dc_sh));
				val_q = sdr_sat16(dc_remove(&front->dc_q, val_q, dc_sh));
			}
		}
		if (front->mix) {
			int32_t cosv, sinv;

			sdr_cs(front->cos_tab, front->ph, &cosv, &sinv);
			front->ph += front->ph_step;
			/* |val| <= 2^15 and cos^2 + sin^2 = 1 (Q15): the sums stay below 2^31. */
			out_i[idx] = sdr_sat16((val_i * cosv + val_q * sinv + 16384) >> 15);
			out_q[idx] = sdr_sat16((val_q * cosv - val_i * sinv + 16384) >> 15);
		} else {
			out_i[idx] = (int16_t)val_i;
			out_q[idx] = (int16_t)val_q;
		}
	}
}

void gfsk_rate_set_cfo(struct gfsk_rate *rate, int32_t cfo_hz)
{
	rate->cfg.cfo_hz = cfo_hz;
	gfsk_fe_set_cfo(&rate->fe, cfo_hz);
}

void gfsk_rate_reset(struct gfsk_rate *rate)
{
	rate->rel = 0;
	rate->nin = 0;
	rate->cfo_on = 0;
	rate->prev_valid = 0;
	rate->cfo_re = 0;
	rate->cfo_im = 0;
	rate->w = 0;
	rate->fill = 0;
	gfsk_fe_reset(&rate->fe);
	memset(rate->hi, 0, sizeof(rate->hi));
	memset(rate->hq, 0, sizeof(rate->hq));
	memset(rate->bi, 0, sizeof(rate->bi));
	memset(rate->bq, 0, sizeof(rate->bq));
	gfsk_demod_reset(&rate->demod);
}

int gfsk_rate_init(struct gfsk_rate *rate, const struct gfsk_rate_cfg *cfg)
{
	uint32_t in_hz, out_hz, lo_hz, ratio;

	if (cfg->bit_rate_hz < GFSK_RATE_RATE_MIN || cfg->bit_rate_hz > GFSK_RATE_RATE_MAX ||
	    cfg->in_rate_hz < 1000000U || cfg->in_rate_hz > 20000000U) {
		return -EINVAL;
	}
	if (cfg->sps != 0U && cfg->sps != 2U && cfg->sps != 4U) {
		return -EINVAL;
	}
	rate->cfg = *cfg;
	if (rate->cfg.sps == 0U) {
		rate->cfg.sps = 4U;
	}
	if (rate->cfg.gain_q8 == 0U) {
		rate->cfg.gain_q8 = 256U;
	}
	in_hz = cfg->in_rate_hz;
	out_hz = rate->cfg.sps * cfg->bit_rate_hz;
	if (rate->cfg.h_q12 == 0U) {
		rate->cfg.h_q12 = 2048U;
	}
	ratio = (in_hz + out_hz - 1U) / out_hz;
	if (ratio > RATIO_MAX) {
		return -EINVAL;
	}
	rate->nt = (uint8_t)(ratio <= 2U ? GFSK_RATE_NT_MIN : MIN(SPAN_OUT * ratio, GFSK_RATE_NT_MAX));
	rate->step = ((uint64_t)in_hz << STEP_FRAC) / out_hz;
	lo_hz = in_hz < out_hz ? in_hz : out_hz;
	/* Cutoff in cycles per input sample: 0.5 x 0.95 x min(1, out / in). */
	sdr_taps_init(rate->taps, 1.0, rate->nt, rate->nt, GFSK_RATE_PH, (double)rate->nt / 2.0,
		      0.5 * ((double)CUTOFF_Q8 / 256.0) * (double)lo_hz / (double)in_hz,
		      (double)(rate->nt / 2U - 1U));
	if (gfsk_fe_init(&rate->fe, in_hz, cfg->dc_shift, cfg->cfo_hz) != 0) {
		return -EINVAL;
	}
	gfsk_demod_init(&rate->demod, GFSK_BLE);
	gfsk_demod_set_squelch(&rate->demod, 0, 1, true);
	gfsk_rate_reset(rate);
	return 0;
}

size_t gfsk_rate_out_cap(const struct gfsk_rate *rate, size_t n_in)
{
	uint64_t outs = ((uint64_t)n_in << STEP_FRAC) / rate->step + GFSK_RATE_BLK + 2U;

	if (rate->cfg.sps != 4U) {
		return 0;
	}
	uint64_t blocks = outs / GFSK_RATE_BLK + 1U;

	return (size_t)(blocks * GFSK_OUT_CAP(GFSK_RATE_BLK));
}

/* One block (or the last, partial one) of staged output samples through the demodulator. */
static size_t run_block(struct gfsk_rate *rate, size_t count, struct gfsk_sym *out, size_t cap)
{
	size_t got = gfsk_demod_push(&rate->demod, &rate->bi[GFSK_IN_HIST], &rate->bq[GFSK_IN_HIST], count,
				     out, cap);

	/* The next block's history: the last GFSK_IN_HIST samples of this one. */
	memmove(rate->bi, &rate->bi[count], GFSK_IN_HIST);
	memmove(rate->bq, &rate->bq[count], GFSK_IN_HIST);
	return got;
}

/* Where the resampler's outputs go: the demodulator's blocks (both null), 16 bit or 8 bit planes. */
struct sink {
	struct gfsk_sym *syms;
	int16_t *out16_i, *out16_q;
	int8_t *out8_i, *out8_q;
	size_t cap;   /* of the planes or of the symbols */
	size_t count; /* samples (planes) or symbols (blocks) produced */
	size_t nout;  /* samples produced, written or not */
};

/* One front end output sample into the resampler's history. */
static inline void front_sample(struct gfsk_rate *rate, int16_t in_i, int16_t in_q)
{
	uint32_t write_idx = rate->w;

	rate->hi[write_idx] = rate->hi[write_idx + rate->nt] = in_i;
	rate->hq[write_idx] = rate->hq[write_idx + rate->nt] = in_q;
	rate->w = (uint8_t)(write_idx + 1U == rate->nt ? 0U : write_idx + 1U);
	rate->nin++;
	rate->rel -= (int64_t)1 << STEP_FRAC;
}

static inline int8_t sat8(int32_t value)
{
	return (int8_t)(value > 127 ? 127 : (value < -128 ? -128 : value));
}

/* Sum of z[n] conj(z[n - 1]) of the resampled samples while the CFO is being estimated. */
static inline void cfo_accumulate(struct gfsk_rate *rate, int32_t cur_i, int32_t cur_q)
{
	if (rate->prev_valid) {
		rate->cfo_re += (int64_t)cur_i * rate->prev_i + (int64_t)cur_q * rate->prev_q;
		rate->cfo_im += (int64_t)cur_q * rate->prev_i - (int64_t)cur_i * rate->prev_q;
	}
	rate->prev_i = (int16_t)cur_i;
	rate->prev_q = (int16_t)cur_q;
	rate->prev_valid = 1;
}

/* The output at the position rate->rel from the history window; advances the position. */
static inline void emit_output(struct gfsk_rate *rate, struct sink *sink)
{
	/* Nearest of the 64 phases, rounding up into the 65th row (the next sample's phase 0). */
	const uint32_t row = (uint32_t)((((uint64_t)rate->rel & 0xFFFFFFFFULL) + ROW_ROUND) >>
					(STEP_FRAC - GFSK_RATE_PHB));
	const int16_t *taps = &rate->taps[row * rate->nt];
	const int16_t *win_i = &rate->hi[rate->w], *win_q = &rate->hq[rate->w];
	const int32_t gain = rate->cfg.gain_q8;
	int32_t acc_i = 0, acc_q = 0;

	/* The taps sum to about 1 (below 2 in magnitude): the Q15 products fit 32 bits. */
	for (uint32_t tap = 0; tap < rate->nt; tap++) {
		acc_i += taps[tap] * (int32_t)win_i[tap];
		acc_q += taps[tap] * (int32_t)win_q[tap];
	}
	/* Saturated to 16 bit, so that the gain (below 2^16) cannot overflow the product. */
	acc_i = sdr_sat16(acc_i >> 15);
	acc_q = sdr_sat16(acc_q >> 15);
	rate->rel += (int64_t)rate->step;
	if (rate->cfo_on) {
		cfo_accumulate(rate, acc_i, acc_q);
	}
	if (sink->out16_i != NULL) {
		if (sink->nout < sink->cap) {
			sink->out16_i[sink->nout] = sdr_sat16((acc_i * gain) >> 8);
			sink->out16_q[sink->nout] = sdr_sat16((acc_q * gain) >> 8);
		}
		sink->nout++;
		return;
	}
	acc_i = (acc_i * gain) >> 14;
	acc_q = (acc_q * gain) >> 14;
	if (sink->out8_i != NULL) {
		if (sink->nout < sink->cap) {
			sink->out8_i[sink->nout] = sat8(acc_i);
			sink->out8_q[sink->nout] = sat8(acc_q);
		}
		sink->nout++;
		return;
	}
	rate->bi[GFSK_IN_HIST + rate->fill] = sat8(acc_i);
	rate->bq[GFSK_IN_HIST + rate->fill] = sat8(acc_q);
	if (++rate->fill == GFSK_RATE_BLK) {
		sink->count += run_block(rate, GFSK_RATE_BLK, sink->syms + sink->count,
					 sink->cap > sink->count ? sink->cap - sink->count : 0U);
		rate->fill = 0;
	}
}

/* The resampler over @p count front end output samples into @p sink. */
static void resample_slice(struct gfsk_rate *rate, const int16_t *in_i, const int16_t *in_q,
			   size_t count, struct sink *sink)
{
	for (size_t idx = 0; idx < count; idx++) {
		front_sample(rate, in_i[idx], in_q[idx]);
		/* Outputs whose window's newest sample (centre + nt / 2) is this one: the position
		 * relative to the input count, floored, plus nt / 2 is below zero. */
		while (rate->rel < -((int64_t)(rate->nt / 2U) << STEP_FRAC)) {
			emit_output(rate, sink);
		}
	}
}

/* The chain over @p count input samples into @p sink; the samples (or symbols) written. */
static size_t run(struct gfsk_rate *rate, const int16_t *in_i, const int16_t *in_q, size_t count,
		  struct sink *sink)
{
	int16_t tmp_i[FE_SLICE], tmp_q[FE_SLICE];

	for (size_t pos = 0; pos < count; pos += FE_SLICE) {
		size_t len = count - pos < FE_SLICE ? count - pos : FE_SLICE;

		gfsk_fe_run(&rate->fe, &in_i[pos], &in_q[pos], len, tmp_i, tmp_q);
		resample_slice(rate, tmp_i, tmp_q, len, sink);
	}
	if (sink->syms != NULL) {
		return sink->count;
	}
	return sink->nout < sink->cap ? sink->nout : sink->cap;
}

size_t gfsk_rate_push(struct gfsk_rate *rate, const int16_t *in_i, const int16_t *in_q, size_t count,
		      struct gfsk_sym *out, size_t out_cap)
{
	struct sink sink = {.syms = out, .cap = out_cap};

	return rate->cfg.sps == 4U ? run(rate, in_i, in_q, count, &sink) : 0U;
}

size_t gfsk_rate_resample16(struct gfsk_rate *rate, const int16_t *in_i, const int16_t *in_q,
			    size_t count, int16_t *out_i, int16_t *out_q, size_t cap)
{
	struct sink sink = {.out16_i = out_i, .out16_q = out_q, .cap = cap};

	return run(rate, in_i, in_q, count, &sink);
}

size_t gfsk_rate_resample8(struct gfsk_rate *rate, const int16_t *in_i, const int16_t *in_q,
			   size_t count, int8_t *out_i, int8_t *out_q, size_t cap)
{
	struct sink sink = {.out8_i = out_i, .out8_q = out_q, .cap = cap};

	return run(rate, in_i, in_q, count, &sink);
}

size_t gfsk_rate_resample_cap(const struct gfsk_rate *rate, size_t n_in)
{
	return (size_t)(((uint64_t)n_in << STEP_FRAC) / rate->step + 2U);
}

size_t gfsk_rate_flush(struct gfsk_rate *rate, struct gfsk_sym *out, size_t out_cap)
{
	size_t nsym = 0;

	if (rate->fill != 0U) {
		nsym = run_block(rate, rate->fill, out, out_cap);
		rate->fill = 0;
	}
	nsym += gfsk_demod_flush(&rate->demod, out + nsym, out_cap > nsym ? out_cap - nsym : 0U);
	return nsym;
}

void gfsk_rate_cfo_start(struct gfsk_rate *rate)
{
	rate->cfo_re = 0;
	rate->cfo_im = 0;
	rate->prev_valid = 0;
	rate->cfo_on = 1;
}

void gfsk_rate_cfo_stop(struct gfsk_rate *rate)
{
	rate->cfo_on = 0;
}

/* atan(x) for |x| <= 1, error below 1e-5 rad (the 5 term odd minimax polynomial). */
static float atan_unit(float arg)
{
	float sqr = arg * arg;

	return arg * (0.99986600f + sqr * (-0.33029950f + sqr * (0.18014100f + sqr * (-0.08513300f +
		      sqr * 0.02083510f))));
}

/* atan2(im, re) in radians, once per estimate. */
static float atan2_rad(float imag, float real)
{
	const float half_pi = 1.5707963f;
	float abs_re = real < 0.0f ? -real : real, abs_im = imag < 0.0f ? -imag : imag, ang;

	if (abs_re == 0.0f && abs_im == 0.0f) {
		return 0.0f;
	}
	ang = abs_im <= abs_re ? atan_unit(abs_im / abs_re) : half_pi - atan_unit(abs_re / abs_im);
	if (real < 0.0f) {
		ang = 2.0f * half_pi - ang;
	}
	return imag < 0.0f ? -ang : ang;
}

int32_t gfsk_rate_cfo_est_hz(const struct gfsk_rate *rate)
{
	float ang = atan2_rad((float)rate->cfo_im, (float)rate->cfo_re);
	float freq = ang * (float)gfsk_rate_out_hz(rate) / 6.2831853f;

	return (int32_t)(freq < 0.0f ? freq - 0.5f : freq + 0.5f);
}
