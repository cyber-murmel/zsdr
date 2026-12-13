/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Two samples per symbol GFSK / MSK receiver, see gfsk_d2.h for the design.
 */

#include <zsdr/gfsk_d2.h>

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define FE_SLICE     64U
#define EV_MID       0U
#define EV_EDGE      1U
/* Filter outputs are limited so that the products of two of them (and two of those) fit int32. */
#define Y_LIM        16383
#define E_LIM        2048  /* limit of the normalised timing error, Q12 */
#define TED_KD       1.0   /* detector slope, normalised error per symbol of lateness */
#define ZETA         0.707
#define CFO_SKIP     1U    /* symbols of the timing stage the filter needs after an NCO retune */
#define QUIET_SYMS   8U

static uint32_t turns_per_sample(const struct gfsk_d2 *recv, int32_t freq_hz)
{
	return (uint32_t)(((int64_t)freq_hz * (1LL << 32)) / (int64_t)recv->cfg.in_rate_hz);
}

/* The rotator's phase at @p pos (input samples, Q32): pos * ps, exact over the whole stream. */
static inline uint32_t phase_at(const struct gfsk_d2 *recv, uint64_t pos)
{
	/* ps is a signed frequency (two's complement in the unsigned word). */
	return (uint32_t)(pos >> 32) * recv->ps +
	       (uint32_t)(((int64_t)(pos & 0xFFFFFFFFULL) * (int64_t)(int32_t)recv->ps) >> 32) +
	       recv->ph_off;
}

void gfsk_d2_set_cfo(struct gfsk_d2 *recv, int32_t cfo_hz)
{
	uint64_t now = (uint64_t)recv->nin << 32;
	uint32_t before = phase_at(recv, now);

	recv->cfg.cfo_hz = cfo_hz;
	recv->ps = turns_per_sample(recv, recv->cfg.if_hz + cfo_hz);
	recv->ph_off += before - phase_at(recv, now);
}

int32_t gfsk_d2_cfo_hz(const struct gfsk_d2 *recv)
{
	return recv->cfg.cfo_hz;
}

static void schedule(struct gfsk_d2 *recv, uint64_t pos)
{
	recv->due = (uint32_t)(pos >> 32) + recv->nt / 2U + 1U;
}

void gfsk_d2_reset(struct gfsk_d2 *recv)
{
	recv->nin = 0;
	gfsk_fe_reset(&recv->fe);
	recv->ph_off = 0;
	recv->fr = 0;
	recv->ym_i = recv->ym_q = recv->yp_i = recv->yp_q = 0;
	recv->dp_i = recv->dp_q = 0;
	recv->sum_i = recv->sum_q = 0;
	recv->pavg = 0;
	recv->nfloor = 0;
	recv->pseed = 1;
	recv->npow = 0;
	recv->quiet = 0;
	recv->cnt = 0;
	recv->have_prev = 0;
	recv->have_dp = 0;
	recv->state = recv->cfg.trig_db != 0U ? GFSK_D2_IDLE : GFSK_D2_TRACK;
	memset(recv->hi, 0, sizeof(recv->hi));
	memset(recv->hq, 0, sizeof(recv->hq));
	recv->edge_pos = (uint64_t)recv->nt << 32;
	recv->mid_pos = recv->edge_pos;
	recv->ev = EV_EDGE;
	schedule(recv, recv->edge_pos);
}

void gfsk_d2_acquire(struct gfsk_d2 *recv)
{
	recv->state = GFSK_D2_ACQ_CFO;
	recv->cnt = 0;
	recv->fr = 0;
	recv->sum_i = recv->sum_q = 0;
	recv->have_dp = 0;
	recv->pseed = 1;
	recv->quiet = 0;
}

int32_t gfsk_d2_clock_ppm(const struct gfsk_d2 *recv)
{
	return (int32_t)(((int64_t)recv->fr * 1000000) / (int64_t)recv->step);
}

size_t gfsk_d2_out_cap(const struct gfsk_d2 *recv, size_t n_in)
{
	return (size_t)(((uint64_t)n_in << 32) / recv->step) + 2U;
}

/* The receive filter's impulse response on a grid of 16 points a symbol, -2 to 2 symbols: a Gaussian
 * of bandwidth-time product @p bt (default 0.7: the one symbol differential detector wants a filter that
 * keeps the phase excursion of a symbol, which a matched (half sine) lowpass averages away). */
#define GRID_PER_SYM 16
#define GRID_N (4 * GRID_PER_SYM + 1)
#define RX_BT_DEFAULT 0.7f

static void pulse_grid(float *grid, float bt_value)
{
	/* sigma = sqrt(ln 2) / (2 pi BT) symbols. */
	float sigma = 0.13251f / (bt_value > 0.0f ? bt_value : RX_BT_DEFAULT) * GRID_PER_SYM;

	for (int j = 0; j < GRID_N; j++) {
		float dtime = (float)(j - 2 * GRID_PER_SYM);

		grid[j] = expf(-0.5f * dtime * dtime / (sigma * sigma));
	}
}

static float pulse_at(const float *grid, float tsym)
{
	float pos = (tsym + 2.0f) * GRID_PER_SYM;
	int j;
	float frac;

	if (pos <= 0.0f || pos >= (float)(GRID_N - 1) || fabsf(tsym) > 1.5f) {
		return 0.0f;
	}
	j = (int)pos;
	frac = pos - (float)j;
	return grid[j] * (1.0f - frac) + grid[j + 1] * frac;
}

static void loop_gains(const struct gfsk_d2 *recv, uint32_t bandwidth_q12, int32_t *gain_p, int32_t *gain_i)
{
	double bandwidth = (double)bandwidth_q12 / 4096.0;
	double theta = bandwidth / (ZETA + 0.25 / ZETA);
	double den = 1.0 + 2.0 * ZETA * theta + theta * theta;
	double sps = (double)recv->step / 4294967296.0;
	/* Symbols per unit of normalised error, then Q32 samples per Q12 unit. */
	double gain_p_sym = 4.0 * ZETA * theta / den / TED_KD;
	double gain_i_sym = 4.0 * theta * theta / den / TED_KD;

	*gain_p = (int32_t)(gain_p_sym * sps * 1048576.0);
	*gain_i = (int32_t)(gain_i_sym * sps * 1048576.0);
}

/* One row of the polyphase table: the prototype at the row's fractional delay, times the IF rotation,
 * quantised to Q15 with the DC response exactly nulled (IF) or exactly one (baseband). */
static void build_row(struct gfsk_d2 *recv, const float *grid, uint32_t row_idx)
{
	const uint32_t ntaps = recv->nt;
	int16_t *tap_i = &recv->taps_i[row_idx * GFSK_D2_NT_MAX];
	int16_t *tap_q = &recv->taps_q[row_idx * GFSK_D2_NT_MAX];
	float proto[GFSK_D2_NT_MAX], cre[GFSK_D2_NT_MAX], cim[GFSK_D2_NT_MAX];
	float sum = 0.0f, sre = 0.0f, sim = 0.0f;
	int32_t isre = 0, isim = 0, kmax = 0, vmax = -1;
	float frac = (float)row_idx / (float)GFSK_D2_PH;
	float omega = 6.2831853f * (float)recv->cfg.if_hz / (float)recv->cfg.in_rate_hz;

	for (uint32_t k = 0; k < ntaps; k++) {
		float tau = (float)k - (float)(ntaps / 2U) + 1.0f - frac;

		proto[k] = pulse_at(grid, tau * (float)recv->cfg.bit_rate_hz / (float)recv->cfg.in_rate_hz);
		sum += proto[k];
	}
	for (uint32_t k = 0; k < ntaps; k++) {
		float tau = (float)k - (float)(ntaps / 2U) + 1.0f - frac;

		cre[k] = proto[k] / sum * cosf(omega * tau);
		cim[k] = -proto[k] / sum * sinf(omega * tau);
		sre += cre[k];
		sim += cim[k];
	}
	for (uint32_t k = 0; k < ntaps; k++) {
		float vre = cre[k], vim = cim[k];
		int32_t qre, qim;

		if (recv->lowif) {
			/* Zero response at DC: subtract the same constant from every tap. Its
			 * baseband equivalent is a boxcar, 1/ntaps of the sum high, whose response
			 * at the signal is small (a Dirichlet kernel off by the IF), where
			 * subtracting a multiple of the prototype would cost its gain there. */
			vre -= sre / (float)ntaps;
			vim -= sim / (float)ntaps;
		}
		qre = (int32_t)lrintf(vre * 32768.0f);
		qim = (int32_t)lrintf(vim * 32768.0f);
		tap_i[k] = (int16_t)qre;
		tap_q[k] = (int16_t)qim;
		isre += qre;
		isim += qim;
		if (abs(qre) + abs(qim) > vmax) {
			vmax = abs(qre) + abs(qim);
			kmax = (int32_t)k;
		}
	}
	if (recv->lowif) {
		/* The rounding error of the sum goes to the largest tap: DC is exactly nulled. */
		tap_i[kmax] -= (int16_t)isre;
		tap_q[kmax] -= (int16_t)isim;
	} else {
		/* Unity DC gain exactly. */
		tap_i[kmax] += (int16_t)(32768 - isre);
	}
}

static int check_cfg(const struct gfsk_d2_cfg *cfg, uint32_t *ntaps_out)
{
	double sps;
	uint32_t ntaps;

	if (cfg->bit_rate_hz < GFSK_D2_RATE_MIN || cfg->bit_rate_hz > GFSK_D2_RATE_MAX ||
	    cfg->in_rate_hz < 2U * cfg->bit_rate_hz || cfg->in_rate_hz > 20000000U ||
	    cfg->det > GFSK_D2_DET_HALF || cfg->bt_q8 > 1024U) {
		return -EINVAL;
	}
	sps = (double)cfg->in_rate_hz / (double)cfg->bit_rate_hz;
	ntaps = 2U * (uint32_t)ceil(1.5 * sps);
	if (ntaps > GFSK_D2_NT_MAX) {
		return -EINVAL;
	}
	*ntaps_out = ntaps;
	return 0;
}

static void apply_defaults(struct gfsk_d2_cfg *cfg)
{
	if (cfg->acq_cfo_syms == 0U) {
		cfg->acq_cfo_syms = 9U;
	}
	if (cfg->acq_time_syms == 0U) {
		cfg->acq_time_syms = 8U;
	}
	if (cfg->bl_acq_q12 == 0U) {
		cfg->bl_acq_q12 = 410U;
	}
	if (cfg->bl_track_q12 == 0U) {
		cfg->bl_track_q12 = 41U;
	}
}

int gfsk_d2_init(struct gfsk_d2 *recv, const struct gfsk_d2_cfg *cfg)
{
	float grid[GRID_N];
	uint32_t ntaps;
	double thr;

	if (check_cfg(cfg, &ntaps) != 0 || gfsk_fe_init(&recv->fe, cfg->in_rate_hz, cfg->dc_shift, 0) != 0) {
		return -EINVAL;
	}
	recv->cfg = *cfg;
	apply_defaults(&recv->cfg);
	recv->nt = ntaps;
	recv->step = (((uint64_t)cfg->in_rate_hz << 32) + cfg->bit_rate_hz / 2U) / cfg->bit_rate_hz;
	thr = 4.0 * pow(10.0, (double)cfg->trig_db / 10.0);
	recv->trig_thr = (uint16_t)(thr > 65535.0 ? 65535.0 : thr);
	loop_gains(recv, recv->cfg.bl_acq_q12, &recv->kp_acq, &recv->ki_acq);
	loop_gains(recv, recv->cfg.bl_track_q12, &recv->kp_trk, &recv->ki_trk);
	recv->lowif = cfg->if_hz != 0 ? 1U : 0U;
	recv->ps = turns_per_sample(recv, cfg->if_hz + cfg->cfo_hz);
	pulse_grid(grid, (float)cfg->bt_q8 / 256.0f);
	for (uint32_t row_idx = 0; row_idx <= GFSK_D2_PH; row_idx++) {
		build_row(recv, grid, row_idx);
	}
	gfsk_d2_reset(recv);
	return 0;
}

/* One input sample (already through the front end) into the history. */
static inline void history_put(struct gfsk_d2 *recv, int16_t in_i, int16_t in_q)
{
	uint32_t slot = recv->nin & (GFSK_D2_RS - 1U);

	recv->hi[slot] = recv->hi[slot + GFSK_D2_RS] = in_i;
	recv->hq[slot] = recv->hq[slot + GFSK_D2_RS] = in_q;
	recv->nin++;
}

static inline int32_t clampy(int32_t value)
{
	return value > Y_LIM ? Y_LIM : (value < -Y_LIM ? -Y_LIM : value);
}

/* The filter output at @p pos (input samples, Q32), rotated to baseband. */
static inline void filt(const struct gfsk_d2 *recv, uint64_t pos, int32_t *out_i, int32_t *out_q)
{
	uint32_t row = (uint32_t)(((pos & 0xFFFFFFFFULL) + (1ULL << (31U - GFSK_D2_PHB))) >>
				  (32U - GFSK_D2_PHB));
	uint32_t first = (uint32_t)(pos >> 32) - recv->nt / 2U + 1U;
	uint32_t start = first & (GFSK_D2_RS - 1U);
	const int16_t *tap_i = &recv->taps_i[row * GFSK_D2_NT_MAX];
	const int16_t *tap_q = &recv->taps_q[row * GFSK_D2_NT_MAX];
	const int16_t *win_i = &recv->hi[start], *win_q = &recv->hq[start];
	int32_t acc_i = 0, acc_q = 0, raw_i, raw_q;

	if (recv->lowif) {
		for (uint32_t k = 0; k < recv->nt; k++) {
			acc_i += tap_i[k] * (int32_t)win_i[k] - tap_q[k] * (int32_t)win_q[k];
			acc_q += tap_i[k] * (int32_t)win_q[k] + tap_q[k] * (int32_t)win_i[k];
		}
	} else {
		for (uint32_t k = 0; k < recv->nt; k++) {
			acc_i += tap_i[k] * (int32_t)win_i[k];
			acc_q += tap_i[k] * (int32_t)win_q[k];
		}
	}
	raw_i = sdr_sat16(acc_i >> 15);
	raw_q = sdr_sat16(acc_q >> 15);
	if (recv->ps != 0U) {
		int32_t cosv, sinv;

		sdr_cs(recv->fe.cos_tab, phase_at(recv, pos), &cosv, &sinv);
		*out_i = clampy((raw_i * cosv + raw_q * sinv) >> 15);
		*out_q = clampy((raw_q * cosv - raw_i * sinv) >> 15);
	} else {
		*out_i = clampy(raw_i);
		*out_q = clampy(raw_q);
	}
}

/* Reciprocal of the running power: x / pavg is ((x >> psh) * prec) >> (24 - q) in Qq. */
static void pow_refresh(struct gfsk_d2 *recv)
{
	uint32_t power = recv->pavg < 2048 ? 2048U : (uint32_t)recv->pavg;
	uint32_t shift = (31U - (uint32_t)__builtin_clz(power)) - 11U;

	recv->psh = (uint8_t)shift;
	recv->prec = (1U << 24) / (power >> shift);
	recv->npow = 0;
}

static inline int32_t norm(const struct gfsk_d2 *recv, int32_t value, uint32_t qbits)
{
	int32_t scaled = value >> recv->psh;

	scaled = scaled > 200000 ? 200000 : (scaled < -200000 ? -200000 : scaled);
	return (int32_t)(((int64_t)scaled * (int32_t)recv->prec) >> (24U - qbits));
}

/* Turns (Q16, +-0.5) of the angle of real + j imag, to 0.0015 rad. */
static int32_t atan2_q16(int64_t imag, int64_t real)
{
	uint64_t abs_x = (uint64_t)(real < 0 ? -real : real), abs_y = (uint64_t)(imag < 0 ? -imag : imag);
	bool swap = abs_y > abs_x;
	uint64_t num = swap ? abs_x : abs_y, den = swap ? abs_y : abs_x;
	int64_t ratio, poly, turns;

	if (den == 0U) {
		return 0;
	}
	ratio = (int64_t)((num << 15) / den);
	poly = ((25736 * ratio) >> 15) +
	       ((((ratio * (32768 - ratio)) >> 15) * (8018 + ((2172 * ratio) >> 15))) >> 15);
	turns = (poly * 20861) >> 16;
	if (swap) {
		turns = 16384 - turns;
	}
	if (real < 0) {
		turns = 32768 - turns;
	}
	return (int32_t)(imag < 0 ? -turns : turns);
}

/* The sum of d[n] d[n+1] is exp(j 2 cfo 2 pi / Rb): its angle is twice the offset in turns a symbol. */
static void cfo_apply(struct gfsk_d2 *recv)
{
	int32_t angle;
	int64_t delta;

	if ((recv->cfg.flags & GFSK_D2_NO_CFO_EST) != 0U) {
		return;
	}
	angle = atan2_q16(recv->sum_q, recv->sum_i);
	delta = ((int64_t)angle * (int64_t)recv->cfg.bit_rate_hz) >> 17;
	gfsk_d2_set_cfo(recv, recv->cfg.cfo_hz + (int32_t)delta);
}

/* d, normalised to about 12 bits, and its product with the previous one into the sum. */
static inline void cfo_accumulate(struct gfsk_d2 *recv, int32_t diff_i, int32_t diff_q, bool use)
{
	int32_t peak = (diff_i < 0 ? -diff_i : diff_i) | (diff_q < 0 ? -diff_q : diff_q);
	int32_t shift = peak != 0 ? (31 - __builtin_clz((uint32_t)peak)) - 12 : 0;

	if (shift > 0) {
		diff_i >>= shift;
		diff_q >>= shift;
	}
	if (use && recv->have_dp) {
		recv->sum_i += (int64_t)diff_i * recv->dp_i - (int64_t)diff_q * recv->dp_q;
		recv->sum_q += (int64_t)diff_i * recv->dp_q + (int64_t)diff_q * recv->dp_i;
	}
	recv->dp_i = diff_i;
	recv->dp_q = diff_q;
	recv->have_dp = use ? 1U : 0U;
}

/* Power trigger while idle: the noise floor, and two symbols above the threshold start the acquisition. */
static void idle_step(struct gfsk_d2 *recv, int32_t power)
{
	if (recv->nfloor == 0) {
		recv->nfloor = power;
	}
	if ((int64_t)power * 4 > (int64_t)recv->nfloor * recv->trig_thr) {
		if (++recv->cnt >= 2U) {
			gfsk_d2_acquire(recv);
			recv->pavg = power;
			pow_refresh(recv);
			recv->pseed = 0;
		}
	} else {
		recv->cnt = 0;
		recv->nfloor += (power - recv->nfloor) >> 4;
	}
}

/* The timing loop: the correction of this symbol's step, and the clock frequency term. */
static int64_t timing_loop(struct gfsk_d2 *recv, int32_t err)
{
	bool acq = recv->state != GFSK_D2_TRACK;
	int32_t norm_err = norm(recv, err, 12);
	int32_t gain_p = acq ? recv->kp_acq : recv->kp_trk;
	int32_t gain_i = acq ? recv->ki_acq : recv->ki_trk;
	int64_t freq;
	int64_t freq_max = (int64_t)(recv->step >> 11);

	norm_err = norm_err > E_LIM ? E_LIM : (norm_err < -E_LIM ? -E_LIM : norm_err);
	freq = (int64_t)recv->fr - (int64_t)gain_i * norm_err;
	recv->fr = (int32_t)(freq > freq_max ? freq_max : (freq < -freq_max ? -freq_max : freq));
	/* A positive error is a late instant: move it earlier. */
	return -(int64_t)gain_p * norm_err;
}

/* The two acquisition stages, one symbol each. */
static void acquisition_step(struct gfsk_d2 *recv, int32_t diff_i, int32_t diff_q)
{
	if (recv->state == GFSK_D2_ACQ_CFO) {
		/* The timing loop settles first (the offset estimate is biased by a wrong
		 * instant: the two products of an alternating preamble differ then). */
		if (++recv->cnt >= recv->cfg.acq_cfo_syms) {
			recv->state = GFSK_D2_ACQ_TIME;
			recv->cnt = 0;
			recv->sum_i = recv->sum_q = 0;
			recv->have_dp = 0;
		}
		return;
	}
	cfo_accumulate(recv, diff_i, diff_q, recv->cnt >= CFO_SKIP);
	if (++recv->cnt >= recv->cfg.acq_time_syms) {
		cfo_apply(recv);
		recv->state = GFSK_D2_TRACK;
		recv->cnt = 0;
	}
}

/* With the trigger on, a quiet channel for QUIET_SYMS symbols ends the packet. */
static void release_step(struct gfsk_d2 *recv, int32_t power)
{
	if ((int64_t)power * 8 >= (int64_t)recv->nfloor * recv->trig_thr) {
		recv->quiet = 0;
	} else if (++recv->quiet >= QUIET_SYMS) {
		recv->state = GFSK_D2_IDLE;
		recv->cnt = 0;
		recv->quiet = 0;
	}
}

/* Decision and soft value of one symbol, when not idle. */
static void emit_symbol(struct gfsk_d2 *recv, struct gfsk_d2_sym *out, size_t cap, size_t *nout,
			int32_t metric)
{
	int32_t soft;

	if (recv->state == GFSK_D2_IDLE || *nout >= cap) {
		return;
	}
	soft = norm(recv, metric, 9);
	out[*nout].t = (uint32_t)(recv->edge_pos >> 32);
	out[*nout].soft = (int16_t)(soft > 32767 ? 32767 : (soft < -32767 ? -32767 : soft));
	out[*nout].bit = metric > 0 ? 1U : 0U;
	(*nout)++;
}

/* The detector, the power average and the state machine for the symbol that has a predecessor.
 * Returns the correction of the next step. */
static int64_t symbol_step(struct gfsk_d2 *recv, struct gfsk_d2_sym *out, size_t cap, size_t *nout,
			   int32_t cur_i, int32_t cur_q, int32_t power)
{
	int32_t err = recv->ym_i * (cur_i - recv->yp_i) + recv->ym_q * (cur_q - recv->yp_q);
	int32_t diff_i = cur_i * recv->yp_i + cur_q * recv->yp_q;
	int32_t diff_q = cur_q * recv->yp_i - cur_i * recv->yp_q;
	int32_t metric = diff_q;
	int64_t corr = 0;

	if (recv->cfg.det == GFSK_D2_DET_HALF) {
		metric = (recv->ym_q * recv->yp_i - recv->ym_i * recv->yp_q) +
			 (cur_q * recv->ym_i - cur_i * recv->ym_q);
	}
	recv->pavg += (power - recv->pavg) >> (recv->state == GFSK_D2_TRACK ? 4 : 1);
	if (++recv->npow >= (recv->state == GFSK_D2_TRACK ? 16U : 1U)) {
		pow_refresh(recv);
	}
	emit_symbol(recv, out, cap, nout, metric);
	if (recv->state == GFSK_D2_IDLE) {
		idle_step(recv, power);
		return 0;
	}
	corr = timing_loop(recv, err);
	if (recv->state != GFSK_D2_TRACK) {
		acquisition_step(recv, diff_i, diff_q);
	} else if (recv->cfg.trig_db != 0U) {
		release_step(recv, power);
	}
	return corr;
}

/* One symbol instant: detector, timing loop, acquisition; schedules the next two events. */
static void edge_event(struct gfsk_d2 *recv, struct gfsk_d2_sym *out, size_t cap, size_t *nout)
{
	int32_t cur_i, cur_q, power;
	int64_t corr = 0;
	int64_t inc;

	filt(recv, recv->edge_pos, &cur_i, &cur_q);
	power = cur_i * cur_i + cur_q * cur_q;
	if (recv->pseed) {
		recv->pavg = power;
		recv->pseed = 0;
		pow_refresh(recv);
	}
	if (recv->have_prev) {
		corr = symbol_step(recv, out, cap, nout, cur_i, cur_q, power);
	} else if (recv->nfloor == 0) {
		recv->nfloor = power;
	}
	recv->yp_i = cur_i;
	recv->yp_q = cur_q;
	recv->have_prev = 1;
	inc = (int64_t)recv->step + recv->fr + corr;
	if (inc < (int64_t)(recv->step >> 1)) {
		inc = (int64_t)(recv->step >> 1);
	}
	recv->mid_pos = recv->edge_pos + (uint64_t)(inc >> 1);
	recv->edge_pos += (uint64_t)inc;
	recv->ev = EV_MID;
	schedule(recv, recv->mid_pos);
}

/* The events that fell due with the samples pushed so far. */
static void run_events(struct gfsk_d2 *recv, struct gfsk_d2_sym *out, size_t cap, size_t *nout)
{
	while ((int32_t)(recv->nin - recv->due) >= 0) {
		if (recv->ev == EV_MID) {
			filt(recv, recv->mid_pos, &recv->ym_i, &recv->ym_q);
			recv->ev = EV_EDGE;
			schedule(recv, recv->edge_pos);
		} else {
			edge_event(recv, out, cap, nout);
		}
	}
}

size_t gfsk_d2_push(struct gfsk_d2 *recv, const int16_t *in_i, const int16_t *in_q, size_t count,
		    struct gfsk_d2_sym *out, size_t out_cap)
{
	int16_t tmp_i[FE_SLICE], tmp_q[FE_SLICE];
	size_t nout = 0;

	for (size_t pos = 0; pos < count; pos += FE_SLICE) {
		size_t len = count - pos < FE_SLICE ? count - pos : FE_SLICE;
		const int16_t *src_i = &in_i[pos], *src_q = &in_q[pos];

		if (recv->cfg.dc_shift != 0U) {
			gfsk_fe_run(&recv->fe, src_i, src_q, len, tmp_i, tmp_q);
			src_i = tmp_i;
			src_q = tmp_q;
		}
		for (size_t idx = 0; idx < len; idx++) {
			history_put(recv, src_i[idx], src_q[idx]);
			run_events(recv, out, out_cap, &nout);
		}
	}
	return nout;
}
