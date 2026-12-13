/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Two samples per symbol GFSK / MSK receiver, see gfsk_d2.h for the design.
 */

#include <zsdr/gfsk_d2.h>
#include <zsdr/flrc_prof.h>
#include <zdsp/pow.h>
#include <zdsp/rs.h>

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef CONFIG_ZSDR_FLRC_PROF
struct flrc_prof flrc_prof;

void flrc_prof_reset(void)
{
	memset(&flrc_prof, 0, sizeof(flrc_prof));
}
#endif

/* The per sample code runs from IRAM, not through the flash cache (CONFIG_ZSDR_FLRC_IRAM, S3). */
#ifdef GFSK_D2_IRAM
#include <zsdr/zsdr_place.h>
#define D2_HOT(fn) ZSDR_HOT_WITH(NOCACHE, fn, noinline)
#define D2_PLACE(fn) ZSDR_CODE(NOCACHE, fn)
#else
#define D2_HOT(fn)
#define D2_PLACE(fn)
#endif

#define FE_SLICE     64U
/* The vector unit for the filter sums over a slice's events (interrupts off for that time). */
#ifdef GFSK_D2_PIE
#define D2_PIE_BEGIN(key) unsigned int key = zdsp_vec_begin()
#define D2_PIE_END(key)   zdsp_vec_end(key)
#else
#define D2_PIE_BEGIN(key)
#define D2_PIE_END(key)
#endif
#define DC_COMMON_SHIFT    14U /* the shift the FLRC phy sets: its single pole runs with a constant */
#define DC_INT32_MAX_SHIFT 14U /* the single pole's accumulator fits 32 bits up to here */
#define EV_MID       0U
#define EV_EDGE      1U
/* Filter outputs are limited so that the products of two of them (and two of those) fit int32. */
#define Y_LIM        16383
#define E_LIM        2048  /* limit of the normalised timing error, Q12 */
/* The measured slope of the timing detector (normalised error per symbol of lateness): about 2.2 on
 * the alternating preamble, where every symbol is a transition, and 1.1 on random data. */
#define TED_KD_ACQ   2.2
#define TED_KD_TRK   1.1
#define H_Q12_MAX    8192U /* h < 2: a half symbol step stays below pi */
#define H_HALF_DET   3277U /* h 0.8: from here the half symbol detector (sin(pi h) goes to 0 at h 1) */
#define ZETA         0.707
#define SETTLE_SYMS  48U /* symbols after the acquisition that run the medium loop bandwidth */
#define SETTLE_BL    4U  /* ... which is this many times the tracking one */
#define QUIET_SYMS   3U
#define TRIG_DELAY   8U  /* symbols between a power and its use in the noise floor */
#define TRIG_WARM    16U /* symbols that set the noise floor before the trigger may fire */
#define DEFAULT_ACQ_SYMS 10U
#define MAX_ACQ_SYMS 127U /* the counters of the acquisition are bytes and the window may double */
/* Symbols of the acquisition whose d stays out of the CFO sum: the start of the burst (the carrier
 * lead, the first half formed phase steps) and the timing loop still pulling in. Summed, they put a
 * bias of -0.015 Rb into the estimate at zero offset (0.4 dB at 13 dB Eb/N0). */
#define ACQ_SKIP     3U
/* GFSK_D2_ACQ_RETIME: the symbol after which the two timings are compared, and the ratio of their phase
 * movements that moves the instants. */
#define ACQ_RETIME_AT    3U
#define ACQ_RETIME_RATIO 4
#define CLK_AVG_LEN  256
/* The frequency term is limited to 3 * 2^-11 of the symbol step, 1465 ppm (2^-9, 1953 ppm, cost the BER guard a few errors). At 2^-11 (488 ppm) the integrator
 * saturated on a transmitter clock further off than that, and the proportional term carried the rest. */
#define FR_LIM_SHIFT 11
#define TAP_MAX      32767 /* a tap has to fit int16: a receive filter that narrow is refused */

/* ------------------------------------------------------------------ front end (see gfsk_rate.h) */

#define NCO_FRAC     32U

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
	zdsp_cos_init(front->cos_tab);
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

/*
 * The single pole alone (no mixer, the seed done): int32 accumulators, as acc stays below 2^(15 + shift).
 * Always inlined into the two callers below, so that the shift of the common setting is a constant (an
 * immediate shift, no SAR load a sample), and two samples go through per pass (one pointer step).
 */
static inline __attribute__((always_inline)) void dc_run_plain_n(struct gfsk_fe *front, const int16_t *in_i,
								const int16_t *in_q, size_t count,
								int16_t *out_i, int16_t *out_q,
								const uint32_t dc_sh)
{
	const int32_t half = (int32_t)(1U << (dc_sh - 1U));
	int32_t acc_i = (int32_t)front->dc_i, acc_q = (int32_t)front->dc_q;

	for (; count >= 2U; count -= 2U, in_i += 2, in_q += 2, out_i += 2, out_q += 2) {
		int32_t diff_i = in_i[0] - ((acc_i + half) >> dc_sh);
		int32_t diff_q = in_q[0] - ((acc_q + half) >> dc_sh);
		int32_t diff_i2, diff_q2;

		acc_i += diff_i;
		acc_q += diff_q;
		diff_i2 = in_i[1] - ((acc_i + half) >> dc_sh);
		diff_q2 = in_q[1] - ((acc_q + half) >> dc_sh);
		acc_i += diff_i2;
		acc_q += diff_q2;
		out_i[0] = (int16_t)zdsp_sat16(diff_i);
		out_q[0] = (int16_t)zdsp_sat16(diff_q);
		out_i[1] = (int16_t)zdsp_sat16(diff_i2);
		out_q[1] = (int16_t)zdsp_sat16(diff_q2);
	}
	if (count != 0U) {
		int32_t diff_i = in_i[0] - ((acc_i + half) >> dc_sh);
		int32_t diff_q = in_q[0] - ((acc_q + half) >> dc_sh);

		acc_i += diff_i;
		acc_q += diff_q;
		out_i[0] = (int16_t)zdsp_sat16(diff_i);
		out_q[0] = (int16_t)zdsp_sat16(diff_q);
	}
	front->dc_i = acc_i;
	front->dc_q = acc_q;
}

static inline void dc_run_plain(struct gfsk_fe *front, const int16_t *in_i, const int16_t *in_q, size_t count,
				int16_t *out_i, int16_t *out_q)
{
	if (front->dc_shift == DC_COMMON_SHIFT) {
		dc_run_plain_n(front, in_i, in_q, count, out_i, out_q, DC_COMMON_SHIFT);
	} else {
		dc_run_plain_n(front, in_i, in_q, count, out_i, out_q, front->dc_shift);
	}
}

D2_HOT(gfsk_fe_run) void gfsk_fe_run(struct gfsk_fe *front, const int16_t *in_i, const int16_t *in_q, size_t count,
		 int16_t *out_i, int16_t *out_q)
{
	const uint32_t dc_sh = front->dc_shift;

	for (size_t idx = 0; idx < count; idx++) {
		int32_t val_i = in_i[idx], val_q = in_q[idx];

		if (dc_sh != 0U && dc_sh <= DC_INT32_MAX_SHIFT && !front->mix && front->dc_seed_n >= GFSK_FE_DC_SEED) {
			dc_run_plain(front, &in_i[idx], &in_q[idx], count - idx, &out_i[idx], &out_q[idx]);
			return;
		}
		if (dc_sh != 0U) {
			if (front->dc_seed_n < GFSK_FE_DC_SEED) {
				/* The first samples: the estimate is their running mean, not yet the pole. */
				val_i = zdsp_sat16(seed_remove(front, &front->sum_i, &front->dc_i, val_i, dc_sh));
				val_q = zdsp_sat16(seed_remove(front, &front->sum_q, &front->dc_q, val_q, dc_sh));
				front->dc_seed_n++;
			} else {
				val_i = zdsp_sat16(dc_remove(&front->dc_i, val_i, dc_sh));
				val_q = zdsp_sat16(dc_remove(&front->dc_q, val_q, dc_sh));
			}
		}
		if (front->mix) {
			int32_t cosv, sinv;

			zdsp_cs(front->cos_tab, front->ph, &cosv, &sinv);
			front->ph += front->ph_step;
			/* |val| <= 2^15 and cos^2 + sin^2 = 1 (Q15): the sums stay below 2^31. */
			out_i[idx] = zdsp_sat16((val_i * cosv + val_q * sinv + 16384) >> 15);
			out_q[idx] = zdsp_sat16((val_q * cosv - val_i * sinv + 16384) >> 15);
		} else {
			out_i[idx] = (int16_t)val_i;
			out_q[idx] = (int16_t)val_q;
		}
	}
}

static uint32_t turns_per_sample(const struct gfsk_d2 *recv, int32_t freq_hz)
{
	return (uint32_t)(((int64_t)freq_hz * (1LL << 32)) / (int64_t)recv->cfg.in_rate_hz);
}

/* A position rounded to the grid of the filter's rows: the instant the taps of filt() are for. */
static inline uint64_t row_pos(uint64_t pos)
{
	return ((pos + (1ULL << (31U - GFSK_D2_PHB))) >> (32U - GFSK_D2_PHB)) << (32U - GFSK_D2_PHB);
}

/* The rotator's frequency, and the table of the phase it adds within a sample at each row of the grid. */
static void set_ps(struct gfsk_d2 *recv, uint32_t phase_step)
{
	recv->ps = phase_step;
	for (uint32_t row = 0; row < GFSK_D2_PH; row++) {
		recv->ps_tab[row] = (uint32_t)(((int64_t)((uint64_t)row << (32U - GFSK_D2_PHB)) *
						(int64_t)(int32_t)phase_step) >> 32);
	}
}

/* The rotator's phase at @p pos (input samples, Q32): pos * ps, exact over the whole stream. */
static inline uint32_t phase_at(const struct gfsk_d2 *recv, uint64_t pos)
{
	/* ps is a signed frequency (two's complement in the unsigned word). */
	return (uint32_t)(pos >> 32) * recv->ps +
	       (uint32_t)(((int64_t)(pos & 0xFFFFFFFFULL) * (int64_t)(int32_t)recv->ps) >> 32) +
	       recv->ph_off;
}

/* The d ring (the data aided refinement's input) as if the offset had been @p delta_hz higher all along. */
static void dh_rotate(struct gfsk_d2 *recv, int32_t delta_hz)
{
	uint32_t valid = recv->nsym - recv->nsym0;
	uint32_t phase = (uint32_t)(((int64_t)delta_hz * (int64_t)(1LL << 32)) / (int64_t)recv->cfg.bit_rate_hz);

	if (valid > GFSK_D2_DH) {
		valid = GFSK_D2_DH;
	}
	if (delta_hz == 0 || valid == 0U) {
		return;
	}
	for (uint32_t k = 1; k <= valid; k++) {
		uint32_t slot = (recv->nsym - k) % GFSK_D2_DH;
		int32_t cosv, sinv, cur_i = recv->dh_i[slot], cur_q = recv->dh_q[slot];

		zdsp_cs(recv->fe.cos_tab, phase, &cosv, &sinv);
		recv->dh_i[slot] = (int16_t)((cur_i * cosv + cur_q * sinv) >> 15);
		recv->dh_q[slot] = (int16_t)((cur_q * cosv - cur_i * sinv) >> 15);
	}
}

/* The rotator at @p cfo_hz from the filter output at @p pos on, with the phase continuous there. */
D2_PLACE(set_cfo_at) static void set_cfo_at(struct gfsk_d2 *recv, int32_t cfo_hz, uint64_t pos)
{
	uint32_t before = phase_at(recv, row_pos(pos));
	int32_t delta = cfo_hz - recv->cfo_now;

	recv->cfo_now = cfo_hz;
	set_ps(recv, turns_per_sample(recv, recv->cfg.if_hz + cfo_hz));
	recv->ph_off += before - phase_at(recv, row_pos(pos));
	dh_rotate(recv, delta);
}

void gfsk_d2_set_cfo(struct gfsk_d2 *recv, int32_t cfo_hz)
{
	recv->cfg.cfo_hz = cfo_hz;
	set_cfo_at(recv, cfo_hz, recv->last_pos);
}

void gfsk_d2_restore_cfo(struct gfsk_d2 *recv, int32_t cfo_hz, bool locked)
{
	set_cfo_at(recv, cfo_hz, recv->last_pos);
	recv->locked = locked ? 1U : 0U;
}

int32_t gfsk_d2_cfo_hz(const struct gfsk_d2 *recv)
{
	return recv->cfo_now;
}

static void schedule(struct gfsk_d2 *recv, uint64_t pos)
{
	recv->due = (uint32_t)(pos >> 32) + recv->nt / 2U + 1U;
}

void gfsk_d2_reset(struct gfsk_d2 *recv)
{
	if (recv->state != GFSK_D2_IDLE && recv->cfg.trig_db != 0U && recv->frame_ended != 0U) {
		/* the stream broke off (a gate gap) before the burst's release */
		recv->stats.frame_ends++;
	}
	recv->nin = 0;
	gfsk_fe_reset(&recv->fe);
	recv->ph_off = 0;
	recv->cfo_now = recv->cfg.cfo_hz;
	set_ps(recv, turns_per_sample(recv, recv->cfg.if_hz + recv->cfg.cfo_hz));
	recv->last_pos = 0;
	recv->fr = 0;
	recv->fr_avg = 0;
	recv->ppk = 0;
	recv->nsym = 0;
	recv->nsym0 = 0;
	recv->fresh = GFSK_D2_SYM_FIRST;
	recv->retune = 0;
	recv->locked = 0;
	recv->held = 0;
	recv->dropped = 0;
	recv->frame_ended = 0;
	recv->released = 0;
	recv->ym_i = recv->ym_q = recv->yp_i = recv->yp_q = 0;
	recv->dp_i = recv->dp_q = 0;
	recv->sum_i = recv->sum_q = recv->all_i = recv->all_q = 0;
	recv->ndiff = recv->npair = 0;
	recv->pavg = 0;
	recv->rssi = 0;
	recv->nfloor = 0;
	recv->warm = 0;
	recv->pfast = 0;
	recv->rawfloor = 0;
	recv->pdi = 0;
	memset(recv->pd, 0, sizeof(recv->pd));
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

/* The time of the symbol instant under way, in input samples (the t of the symbols). */
static inline uint32_t burst_time(const struct gfsk_d2 *recv)
{
	return (uint32_t)(recv->edge_pos >> 32);
}

D2_PLACE(acquire_state) static void acquire_state(struct gfsk_d2 *recv)
{
	/* The carrier offset of a packet before is no knowledge about this one: back to the nominal. */
	recv->nsym0 = recv->nsym; /* the ring of d starts again */
	recv->fresh = GFSK_D2_SYM_FIRST;
	recv->retune = 0;
	recv->locked = 0;
	recv->held = 0;
	set_cfo_at(recv, recv->cfg.cfo_hz, recv->last_pos);
	recv->ppk = 0;
	recv->state = GFSK_D2_ACQ;
	recv->cnt = 0;
	recv->fr = 0;
	recv->fr_avg = 0;
	recv->sum_i = recv->sum_q = recv->all_i = recv->all_q = 0;
	recv->ndiff = recv->npair = 0;
	recv->have_dp = 0;
	recv->rt_edge = recv->rt_mid = 0;
	recv->retimed = 0;
	recv->jump = 0;
	recv->pseed = 1;
	recv->quiet = 0;
}

int32_t gfsk_d2_clock_ppm(const struct gfsk_d2 *recv)
{
	return (int32_t)(((int64_t)recv->fr_avg * 1000000) / (int64_t)recv->step);
}

size_t gfsk_d2_out_cap(const struct gfsk_d2 *recv, size_t n_in)
{
	/* The loop never steps below half a symbol (the clamp in edge_event()). */
	return (size_t)(((uint64_t)n_in << 32) / (recv->step >> 1)) + 2U;
}

uint32_t gfsk_d2_dropped(const struct gfsk_d2 *recv)
{
	return recv->dropped;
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

static void loop_gains(const struct gfsk_d2 *recv, uint32_t bandwidth_q12, double slope,
		       int32_t *gain_p, int32_t *gain_i)
{
	double bandwidth = (double)bandwidth_q12 / 4096.0;
	double theta = bandwidth / (ZETA + 0.25 / ZETA);
	double den = 1.0 + 2.0 * ZETA * theta + theta * theta;
	double sps = (double)recv->step / 4294967296.0;
	/* Symbols per unit of normalised error, then Q32 samples per Q12 unit. */
	double gain_p_sym = 4.0 * ZETA * theta / den / slope;
	double gain_i_sym = 4.0 * theta * theta / den / slope;

	*gain_p = (int32_t)(gain_p_sym * sps * 1048576.0);
	*gain_i = (int32_t)(gain_i_sym * sps * 1048576.0);
}

/* One row of the polyphase table: the prototype at the row's fractional delay, times the IF rotation,
 * quantised to Q15 with the DC response exactly nulled (IF) or exactly one (baseband). */
static int build_row(struct gfsk_d2 *recv, const float *grid, uint32_t row_idx)
{
	const uint32_t ntaps = recv->nt;
	int16_t *tap_i = &recv->taps_i[row_idx * GFSK_D2_NT_MAX];
	int16_t *tap_q = &recv->taps_q[row_idx * GFSK_D2_NT_MAX];
	float proto[GFSK_D2_NT_MAX], cre[GFSK_D2_NT_MAX], cim[GFSK_D2_NT_MAX];
	float sum = 0.0f, sre = 0.0f, sim = 0.0f, wsum = 0.0f;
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
		wsum += sinf(3.14159265f * ((float)k + 0.5f) / (float)ntaps);
	}
	for (uint32_t k = 0; k < ntaps; k++) {
		float vre = cre[k], vim = cim[k];
		int32_t qre, qim;

		if (recv->lowif) {
			/* Zero response at DC: subtract the same sine window from every row, scaled by
			 * the row's DC sum. A boxcar leaves -16 dB of row dependent distortion in the
			 * signal band (its sidelobe at the IF); a sine window -27 dB, with a slightly
			 * deeper notch; a multiple of the prototype costs 5 dB of gain there. */
			float wgt = sinf(3.14159265f * ((float)k + 0.5f) / (float)ntaps) / wsum;

			vre -= sre * wgt;
			vim -= sim * wgt;
		}
		qre = (int32_t)lrintf(vre * 32768.0f);
		qim = (int32_t)lrintf(vim * 32768.0f);
		if (qre > TAP_MAX || qre < -TAP_MAX || qim > TAP_MAX || qim < -TAP_MAX) {
			return -EINVAL;
		}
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
		isre = tap_i[kmax] - isre;
		isim = tap_q[kmax] - isim;
	} else {
		/* Unity DC gain exactly. */
		isre = tap_i[kmax] + 32768 - isre;
		isim = tap_q[kmax];
	}
	if (isre > TAP_MAX || isre < -TAP_MAX || isim > TAP_MAX || isim < -TAP_MAX) {
		return -EINVAL;
	}
	tap_i[kmax] = (int16_t)isre;
	tap_q[kmax] = (int16_t)isim;
	return 0;
}

static int check_cfg(const struct gfsk_d2_cfg *cfg, uint32_t *ntaps_out)
{
	double sps;
	uint32_t ntaps;

	if (cfg->bit_rate_hz < GFSK_D2_RATE_MIN || cfg->bit_rate_hz > GFSK_D2_RATE_MAX ||
	    cfg->in_rate_hz < 2U * cfg->bit_rate_hz || cfg->in_rate_hz > 20000000U ||
	    cfg->det > GFSK_D2_DET_HALF || cfg->bt_q8 > 1024U || cfg->h_q12 >= H_Q12_MAX) {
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
	if (cfg->acq_syms == 0U) {
		cfg->acq_syms = DEFAULT_ACQ_SYMS;
	}
	if (cfg->acq_syms > MAX_ACQ_SYMS) { /* cnt, ndiff and npair are bytes, and the window may double */
		cfg->acq_syms = MAX_ACQ_SYMS;
	}
	if (cfg->h_q12 == 0U) {
		cfg->h_q12 = 2048U;
	}
	if (cfg->det == GFSK_D2_DET_SYMBOL && cfg->h_q12 >= H_HALF_DET) {
		cfg->det = GFSK_D2_DET_HALF;
	}
	if (cfg->bl_acq_q12 == 0U) {
		cfg->bl_acq_q12 = 1230U;
	}
	if (cfg->bl_track_q12 == 0U) {
		cfg->bl_track_q12 = 45U;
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
	memset(&recv->stats, 0, sizeof(recv->stats));
	recv->frame_ended = 0; /* gfsk_d2_reset() reads it */
	recv->state = GFSK_D2_IDLE;
	memset(recv->taps_i, 0, sizeof(recv->taps_i));
	memset(recv->taps_q, 0, sizeof(recv->taps_q));
	recv->cfg = *cfg;
	apply_defaults(&recv->cfg);
	recv->nt = ntaps;
	/* The metric of a clean symbol: sin(pi h) for the symbol step, 2 sin(pi h / 2) for the two half steps. */
	{
		double index = (double)recv->cfg.h_q12 / 4096.0;
		double full = recv->cfg.det == GFSK_D2_DET_HALF ? 2.0 * sin(1.5707963268 * index) : sin(3.14159265359 * index);

		recv->soft_q12 = (uint16_t)fmin(65535.0, lrint(4096.0 / full));
		/* a quarter of the way from the pair angle 0 (equal bits) to 2 pi h (differing) in cos */
		recv->diff_thr = (int16_t)lrint(8192.0 * (3.0 + cos(6.28318530718 * index)));
	}
	recv->step = (((uint64_t)cfg->in_rate_hz << 32) + cfg->bit_rate_hz / 2U) / cfg->bit_rate_hz;
	thr = 4.0 * pow(10.0, (double)cfg->trig_db / 10.0);
	recv->trig_thr = (uint16_t)(thr > 65535.0 ? 65535.0 : thr);
	loop_gains(recv, recv->cfg.bl_acq_q12, TED_KD_ACQ, &recv->kp_acq, &recv->ki_acq);
	loop_gains(recv, recv->cfg.bl_track_q12, TED_KD_TRK, &recv->kp_trk, &recv->ki_trk);
	loop_gains(recv, SETTLE_BL * recv->cfg.bl_track_q12, TED_KD_TRK, &recv->kp_mid, &recv->ki_mid);
	recv->lowif = cfg->if_hz != 0 ? 1U : 0U;
	set_ps(recv, turns_per_sample(recv, cfg->if_hz + cfg->cfo_hz));
	pulse_grid(grid, (float)cfg->bt_q8 / 256.0f);
	for (uint32_t row_idx = 0; row_idx <= GFSK_D2_PH; row_idx++) {
		if (build_row(recv, grid, row_idx) != 0) {
			return -EINVAL;
		}
	}
	gfsk_d2_reset(recv);
	return 0;
}

/* @p count input samples (already through the front end) into the history, each plane mirrored. */
static inline void history_put(struct gfsk_d2 *recv, const int16_t *in_i, const int16_t *in_q, size_t count)
{
	uint32_t slot = recv->nin & (GFSK_D2_RS - 1U);

	for (size_t idx = 0; idx < count; idx++) {
		recv->hi[slot] = recv->hi[slot + GFSK_D2_RS] = in_i[idx];
		recv->hq[slot] = recv->hq[slot + GFSK_D2_RS] = in_q[idx];
		slot = (slot + 1U) & (GFSK_D2_RS - 1U);
	}
	recv->nin += (uint32_t)count;
}

/* Both components down by the same shift when one is above Y_LIM: the angle is kept. */
static inline void limit_magnitude(int32_t *out_i, int32_t *out_q)
{
	int32_t peak = abs(*out_i) | abs(*out_q);
	int32_t shift = (32 - __builtin_clz((uint32_t)peak | 1U)) - 14;

	if (shift > 0) {
		*out_i >>= shift;
		*out_q >>= shift;
	}
}

/* The filter's sums for an IF (complex taps), Q15 results saturated to 16 bits. */
static inline void taps_complex(const struct gfsk_d2 *recv, const int16_t *tap_i, const int16_t *tap_q,
				const int16_t *win_i, const int16_t *win_q, int32_t *raw_i, int32_t *raw_q)
{
	int32_t acc_i = 0, acc_q = 0;

	for (uint32_t k = 0; k < recv->nt; k++) {
		acc_i += tap_i[k] * (int32_t)win_i[k] - tap_q[k] * (int32_t)win_q[k];
		acc_q += tap_i[k] * (int32_t)win_q[k] + tap_q[k] * (int32_t)win_i[k];
	}
	*raw_i = zdsp_sat16(acc_i >> 15);
	*raw_q = zdsp_sat16(acc_q >> 15);
}

/* The same for real taps: the vector kernel (taps 16 byte aligned and zero past nt; the caller has the
 * vector unit, gfsk_d2_push()) or its C loop. */
static inline void taps_real(const struct gfsk_d2 *recv, const int16_t *tap_i, const int16_t *win_i,
			     const int16_t *win_q, int32_t *raw_i, int32_t *raw_q)
{
#ifdef GFSK_D2_PIE
	int16_t out_i, out_q;

	zdsp_rs_vec(win_i, win_q, tap_i, (recv->nt + 7U) / 8U, &out_i, &out_q);
	*raw_i = out_i;
	*raw_q = out_q;
#else
	int32_t acc_i = 0, acc_q = 0;

	for (uint32_t k = 0; k < recv->nt; k++) {
		acc_i += tap_i[k] * (int32_t)win_i[k];
		acc_q += tap_i[k] * (int32_t)win_q[k];
	}
	*raw_i = zdsp_sat16(acc_i >> 15);
	*raw_q = zdsp_sat16(acc_q >> 15);
#endif
}

/* The filter output at @p pos (input samples, Q32), rotated to baseband. */
D2_PLACE(filt) static inline void filt(const struct gfsk_d2 *recv, uint64_t pos, int32_t *out_i, int32_t *out_q,
			uint32_t *pwr)
{
	/* row_pos() and the rounding of the position on 32 bit words: the carry of the half row goes to the high word */
	const uint32_t low = (uint32_t)pos + (1U << (31U - GFSK_D2_PHB));
	const uint32_t high = (uint32_t)(pos >> 32) + (low < (uint32_t)pos ? 1U : 0U);
	uint32_t row = low >> (32U - GFSK_D2_PHB);
	uint32_t first = high - recv->nt / 2U + 1U;
	uint32_t start = first & (GFSK_D2_RS - 1U);
	const int16_t *tap_i = &recv->taps_i[row * GFSK_D2_NT_MAX];
	const int16_t *tap_q = &recv->taps_q[row * GFSK_D2_NT_MAX];
	const int16_t *win_i = &recv->hi[start], *win_q = &recv->hq[start];
	int32_t raw_i, raw_q;

	FLRC_PROF_BEGIN(t_taps);
	if (recv->lowif) {
		taps_complex(recv, tap_i, tap_q, win_i, win_q, &raw_i, &raw_q);
	} else {
		taps_real(recv, tap_i, win_i, win_q, &raw_i, &raw_q);
	}
	FLRC_PROF_END(t_taps, FLRC_PROF_FILT_TAPS);
	FLRC_PROF_BEGIN(t_rot);
	if (recv->ps != 0U) {
		int32_t cosv, sinv;

		zdsp_cs(recv->fe.cos_tab, high * recv->ps + recv->ps_tab[row] + recv->ph_off, &cosv, &sinv);
		*out_i = (raw_i * cosv + raw_q * sinv) >> 15;
		*out_q = (raw_q * cosv - raw_i * sinv) >> 15;
	} else {
		*out_i = raw_i;
		*out_q = raw_q;
	}
	if (pwr != NULL) {
		/* before the limiter: linear in the input power up to the 16 bit saturation */
		*pwr = (uint32_t)((int64_t)*out_i * *out_i + (int64_t)*out_q * *out_q);
	}
	limit_magnitude(out_i, out_q);
	FLRC_PROF_END(t_rot, FLRC_PROF_FILT_ROT);
}

/* The caller's trigger (trig_db != 0, idle): the midpoint that the idle events skip is read by the first
 * symbol step, so it is filtered here. */
D2_PLACE(gfsk_d2_acquire) void gfsk_d2_acquire(struct gfsk_d2 *recv)
{
	if (recv->state == GFSK_D2_IDLE && recv->ev == EV_EDGE && recv->have_prev) {
		filt(recv, recv->mid_pos, &recv->ym_i, &recv->ym_q, NULL);
	}
	acquire_state(recv);
}

/* Reciprocal of the running power: x / pavg is ((x >> psh) * prec) >> (24 - q) in Qq. */
D2_HOT(pow_refresh) static void pow_refresh(struct gfsk_d2 *recv)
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
D2_HOT(atan2_q16) static int32_t atan2_q16(int64_t imag, int64_t real)
{
	uint64_t abs_x = (uint64_t)(real < 0 ? -real : real), abs_y = (uint64_t)(imag < 0 ? -imag : imag);
	bool swap = abs_y > abs_x;
	uint64_t num = swap ? abs_x : abs_y, den = swap ? abs_y : abs_x;
	int64_t ratio, poly, turns;

	if (den == 0U) {
		return 0;
	}
	/* The ratio is at most 1: below 2^17 the quotient is one 32 bit division (no libgcc call). */
	ratio = den < (1ULL << 17) ? (int64_t)(((uint32_t)num << 15) / (uint32_t)den)
				   : (int64_t)((num << 15) / den);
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
D2_HOT(cfo_apply) static void cfo_apply(struct gfsk_d2 *recv)
{
	int32_t angle;
	int64_t delta;

	if ((recv->cfg.flags & GFSK_D2_NO_CFO_EST) != 0U || recv->locked) {
		return;
	}
	/* All pairs when not mixed, or when at least a third of them differ (the best estimate on a clean
	 * preamble, where the classification of the first symbols is poor), or none does. */
	if ((recv->cfg.flags & GFSK_D2_ACQ_MIXED) == 0U || recv->ndiff < 1U || 3U * recv->ndiff >= recv->npair) {
		angle = atan2_q16(recv->all_q, recv->all_i);
	} else {
		angle = atan2_q16(recv->sum_q, recv->sum_i);
	}
	delta = ((int64_t)angle * (int64_t)recv->cfg.bit_rate_hz) >> 17;
	set_cfo_at(recv, recv->cfg.cfo_hz + (int32_t)delta, recv->last_pos);
	recv->retune = GFSK_D2_SYM_RETUNE;
}

/* d, normalised to about 12 bits. */
static inline void normalise_d(int32_t *diff_i, int32_t *diff_q)
{
	int32_t peak = (*diff_i < 0 ? -*diff_i : *diff_i) | (*diff_q < 0 ? -*diff_q : *diff_q);
	int32_t shift = peak != 0 ? (31 - __builtin_clz((uint32_t)peak)) - 12 : 0;

	if (shift > 0) {
		*diff_i >>= shift;
		*diff_q >>= shift;
	}
}

/*
 * Its product with the previous one into the sums. On the alternating preamble every product is
 * exp(j 2 cfo 2 pi / Rb); on other data a pair of equal bits has the phase 2 pi h more or less and
 * would bias the sum (a short preamble ends inside the acquisition's window, and the marker after it is
 * not alternating). So with the symbol detector the pairs of differing bits are summed apart: their
 * modulation phases cancel (+theta and -theta). Whether a pair differs is read from the angle between
 * the two d (about 2 pi h for differing bits, 0 for equal ones: the carrier offset cancels, which
 * the decisions' sign does not at an offset near the deviation). The half symbol detector (h near 1)
 * has the same phase for both, so every pair counts. cfo_apply() falls back to the sum of all pairs
 * when none differs.
 */
static inline void cfo_accumulate(struct gfsk_d2 *recv, int32_t diff_i, int32_t diff_q)
{
	if (recv->have_dp) {
		int64_t prod_i = (int64_t)diff_i * recv->dp_i - (int64_t)diff_q * recv->dp_q;
		int64_t prod_q = (int64_t)diff_i * recv->dp_q + (int64_t)diff_q * recv->dp_i;
		int64_t cj_i = (int64_t)diff_i * recv->dp_i + (int64_t)diff_q * recv->dp_q; /* d[n+1] conj d[n] */
		int64_t cj_q = (int64_t)diff_q * recv->dp_i - (int64_t)diff_i * recv->dp_q;
		int64_t abs_i = cj_i < 0 ? -cj_i : cj_i, abs_q = cj_q < 0 ? -cj_q : cj_q;
		int64_t mag = abs_i > abs_q ? abs_i + (abs_q * 3 >> 3) : abs_q + (abs_i * 3 >> 3);

		recv->npair++;
		recv->all_i += prod_i;
		recv->all_q += prod_q;
		if (recv->cfg.det == GFSK_D2_DET_HALF || (cj_i >> 8) * 32768 < (int64_t)recv->diff_thr * (mag >> 8)) {
			recv->sum_i += prod_i;
			recv->sum_q += prod_q;
			recv->ndiff++;
		}
	}
	recv->dp_i = diff_i;
	recv->dp_q = diff_q;
	recv->have_dp = 1U;
}

/*
 * Power trigger while idle. The noise floor is the mean of the first TRIG_WARM symbols and then
 * a running mean (1/16) of the powers TRIG_DELAY symbols ago, so that the front of a burst is
 * not in it by the time the fast mean has seen it: the update is skipped while the fast mean is
 * 3 dB above the floor, and a symbol counts at most 4 times the floor. The trigger is a fast
 * running mean of the symbol power (1/4, about 7 symbols) above the threshold: at 12 to 14 dB
 * Eb/N0 the filtered signal is only 8 to 10 dB above the noise, a single symbol or two in a row
 * would need a threshold the burst does not reach, and a mean of 7 has so little spread that a
 * threshold of 5 dB false-triggers about once in 10^4 symbols.
 */
D2_HOT(idle_step) static void idle_step(struct gfsk_d2 *recv, int32_t power)
{
	int32_t old = recv->pd[recv->pdi];

	recv->pd[recv->pdi] = power;
	recv->pdi = (recv->pdi + 1U) % TRIG_DELAY;
	if (recv->warm < TRIG_WARM) {
		recv->nfloor += (power - recv->nfloor) / (int32_t)(recv->warm + 1U);
		recv->pfast = recv->nfloor;
		recv->warm++;
		return;
	}
	recv->pfast += (power - recv->pfast) >> 2;
	if ((int64_t)recv->pfast * 4 > (int64_t)recv->nfloor * recv->trig_thr) {
		acquire_state(recv);
		recv->stats.bursts++;
		recv->t_start = burst_time(recv);
		recv->frame_ended = 0;
		recv->released = 0;
		recv->pavg = power;
		pow_refresh(recv);
		recv->pseed = 0;
	} else if (recv->pfast < 2 * recv->nfloor) {
		int32_t capped = old > 4 * recv->nfloor ? 4 * recv->nfloor : old;

		recv->nfloor += (capped - recv->nfloor) >> 4;
	}
}

/* The timing loop: the correction of this symbol's step, and the clock frequency term. */
D2_HOT(timing_loop) static int64_t timing_loop(struct gfsk_d2 *recv, int32_t err)
{
	bool acq = recv->state != GFSK_D2_TRACK;
	int32_t norm_err = norm(recv, err, 12);
	bool settle = !acq && recv->cnt < SETTLE_SYMS;
	int32_t gain_p = acq ? recv->kp_acq : (settle ? recv->kp_mid : recv->kp_trk);
	int32_t gain_i = acq ? recv->ki_acq : (settle ? recv->ki_mid : recv->ki_trk);
	int64_t freq;
	int64_t freq_max = (int64_t)((recv->step * 3) >> FR_LIM_SHIFT);

	norm_err = norm_err > E_LIM ? E_LIM : (norm_err < -E_LIM ? -E_LIM : norm_err);
	freq = (int64_t)recv->fr - (int64_t)gain_i * norm_err;
	recv->fr = (int32_t)(freq > freq_max ? freq_max : (freq < -freq_max ? -freq_max : freq));
	if (!acq) {
		/* the mean of the first symbols, then the running average */
		int32_t span = (int32_t)recv->cnt + 1;
		int32_t delta = recv->fr - recv->fr_avg;

		/* a constant divisor is a shift and a bias, not a division */
		recv->fr_avg += span < CLK_AVG_LEN ? delta / span : delta / CLK_AVG_LEN;
	}
	/* A positive error is a late instant: move it earlier. */
	return -(int64_t)gain_p * norm_err;
}

/* The squared distance of two d (the movement of their phase when their magnitudes are alike). */
static inline int64_t dist2(int32_t first_i, int32_t first_q, int32_t second_i, int32_t second_q)
{
	int64_t diff_i = first_i - second_i;
	int64_t diff_q = first_q - second_q;

	return diff_i * diff_i + diff_q * diff_q;
}

/*
 * GFSK_D2_ACQ_RETIME. The d of the instants (edges) of the loop and of the half way instants (mids) are
 * both followed for the first symbols: with the instants on the symbol boundaries an alternating preamble
 * moves the phase of d by 2 theta from one to the next, with the mids it does not (they are on the
 * symbol centres), and the other way round when the loop hangs half a symbol off. Where the mids move
 * much more, the instants jump by half a symbol, and the sums of the acquisition start again.
 */
static void retime_watch(struct gfsk_d2 *recv, int32_t diff_i, int32_t diff_q)
{
	int32_t mid_i = recv->ym_i * recv->rt_ym_i + recv->ym_q * recv->rt_ym_q; /* d of the mids */
	int32_t mid_q = recv->ym_q * recv->rt_ym_i - recv->ym_i * recv->rt_ym_q;

	if (recv->cnt >= 2U) {
		recv->rt_edge += dist2(diff_i, diff_q, recv->rt_de_i, recv->rt_de_q);
		recv->rt_mid += dist2(mid_i, mid_q, recv->rt_dm_i, recv->rt_dm_q);
	}
	recv->rt_de_i = diff_i;
	recv->rt_de_q = diff_q;
	recv->rt_dm_i = mid_i;
	recv->rt_dm_q = mid_q;
	recv->rt_ym_i = recv->ym_i;
	recv->rt_ym_q = recv->ym_q;
	if (recv->cnt != ACQ_RETIME_AT || recv->rt_mid <= ACQ_RETIME_RATIO * recv->rt_edge) {
		return;
	}
	recv->jump = (int64_t)(recv->step >> 1);
	recv->retimed = 1U;
	recv->cnt = 0;
	recv->have_dp = 0;
	recv->sum_i = recv->sum_q = recv->all_i = recv->all_q = 0;
	recv->ndiff = recv->npair = 0;
}

/* The acquisition: the wide timing loop runs and the products of the alternating preamble are summed
 * together (their angle does not depend on where the symbol is sampled). */
D2_HOT(acquisition_step) static void acquisition_step(struct gfsk_d2 *recv, int32_t diff_i, int32_t diff_q)
{
	if (recv->cnt >= ACQ_SKIP) {
		cfo_accumulate(recv, diff_i, diff_q);
	}
	/* With fewer than three differing pairs (decisions mostly alike: the preamble is shorter than the window,
	 * or the offset hides them) two of them can mislead the sum: the window is extended up to twice its length,
	 * or until the framer has found the sync word (gfsk_d2_hold(), held) or fitted the offset itself (locked): the
	 * extension must not run on into the frame, where it would reset the clock estimate and the loop gains. */
	if ((recv->cfg.flags & GFSK_D2_ACQ_RETIME) != 0U && recv->retimed == 0U &&
	    recv->cnt <= ACQ_RETIME_AT) {
		retime_watch(recv, diff_i, diff_q);
		if (recv->jump != 0) {
			return;
		}
	}
	if (++recv->cnt >= recv->cfg.acq_syms &&
	    ((recv->cfg.flags & GFSK_D2_ACQ_MIXED) == 0U || recv->ndiff >= 3U ||
	     recv->locked != 0U || recv->held != 0U ||
	     recv->cnt >= 2U * recv->cfg.acq_syms)) {
		cfo_apply(recv);
		recv->fr = 0; /* the symbols of the wide loop say nothing of the clock */
		recv->fr_avg = 0;
		recv->state = GFSK_D2_TRACK;
		recv->cnt = 0;
	}
}

/*
 * With the trigger on, a quiet channel ends the packet, or drops a false start: the fast mean of
 * the power (the trigger's) below the middle between the floor and the trigger level for
 * QUIET_SYMS symbols in a row. A burst, even at 8 dB over the noise, is far above that; noise
 * alone stays below the trigger level and is released within a few symbols, so a false trigger
 * does not hold the receiver for the length of a burst.
 */
/* The counters of a burst that has just ended. */
static void count_release(struct gfsk_d2 *recv)
{
	uint32_t now = burst_time(recv);

	recv->t_release = now;
	recv->released = 1U;
	if (recv->frame_ended != 0U) {
		recv->stats.frame_ends++;
		recv->stats.tail_samples += now - recv->t_end;
	} else if (recv->nsym - recv->nsym0 < GFSK_D2_FALSE_SYMS) {
		recv->stats.false_starts++;
		recv->stats.false_samples += now - recv->t_start;
	}
}

D2_HOT(release_step) static void release_step(struct gfsk_d2 *recv, int32_t power)
{
	recv->pfast += (power - recv->pfast) >> 2;
	if ((int64_t)recv->pfast * 8 >= (int64_t)recv->nfloor * (recv->trig_thr + 4U)) {
		recv->quiet = 0;
	} else if (++recv->quiet >= QUIET_SYMS) {
		recv->state = GFSK_D2_IDLE;
		recv->cnt = 0;
		recv->quiet = 0;
		count_release(recv);
	}
}

/* Decision and soft value of one symbol, when not idle; its d goes to the ring of the refinement. */
D2_HOT(emit_symbol) static void emit_symbol(struct gfsk_d2 *recv, struct gfsk_d2_sym *out, size_t cap, size_t *nout,
			int32_t metric, int32_t diff_i, int32_t diff_q)
{
	int32_t soft;

	if (recv->state == GFSK_D2_IDLE) {
		return;
	}
	if (*nout >= cap) {
		recv->dropped++;
		return;
	}
	soft = (int32_t)(((int64_t)norm(recv, metric, 9) * recv->soft_q12) >> 12);
	out[*nout].t = (uint32_t)(recv->edge_pos >> 32);
	out[*nout].soft = (int16_t)(soft > 32767 ? 32767 : (soft < -32767 ? -32767 : soft));
	out[*nout].bit = metric > 0 ? 1U : 0U;
	out[*nout].flags = (uint8_t)(recv->fresh | recv->retune);
	recv->fresh = 0;
	recv->retune = 0;
	(*nout)++;
	normalise_d(&diff_i, &diff_q);
	recv->dh_i[recv->nsym % GFSK_D2_DH] = (int16_t)diff_i;
	recv->dh_q[recv->nsym % GFSK_D2_DH] = (int16_t)diff_q;
	recv->nsym++;
}

/* The detector, the power average and the state machine for the symbol that has a predecessor.
 * Returns the correction of the next step. */
D2_HOT(symbol_step) static int64_t symbol_step(struct gfsk_d2 *recv, struct gfsk_d2_sym *out, size_t cap, size_t *nout,
			   int32_t cur_i, int32_t cur_q, int32_t power)
{
	int32_t err, diff_i, diff_q, metric;
	int64_t corr = 0;

	if (recv->state == GFSK_D2_IDLE) {
		/* Nothing of the symbol is used: the power average is seeded when the trigger fires. */
		FLRC_PROF_BEGIN(t_step);
		FLRC_PROF_BEGIN(t_idle);
		idle_step(recv, power);
		FLRC_PROF_END(t_idle, FLRC_PROF_IDLE);
		FLRC_PROF_END(t_step, FLRC_PROF_STEP_IDLE);
		return 0;
	}
	err = recv->ym_i * (cur_i - recv->yp_i) + recv->ym_q * (cur_q - recv->yp_q);
	diff_i = cur_i * recv->yp_i + cur_q * recv->yp_q;
	diff_q = cur_q * recv->yp_i - cur_i * recv->yp_q;
	metric = diff_q;
	FLRC_PROF_BEGIN(t_step);
	FLRC_PROF_DO(const enum flrc_prof_id step_id = FLRC_PROF_STEP_BURST;)
	if (recv->cfg.det == GFSK_D2_DET_HALF) {
		metric = (recv->ym_q * recv->yp_i - recv->ym_i * recv->yp_q) +
			 (cur_q * recv->ym_i - cur_i * recv->ym_q);
	}
	recv->pavg += (power - recv->pavg) >> (recv->state == GFSK_D2_TRACK ? 4 : 1);
	if (++recv->npow >= (recv->state == GFSK_D2_TRACK ? 16U : 1U)) {
		pow_refresh(recv);
	}
	FLRC_PROF_BEGIN(t_emit);
	emit_symbol(recv, out, cap, nout, metric, diff_i, diff_q);
	FLRC_PROF_END(t_emit, FLRC_PROF_EMIT);
	/* The clock is not followed once the burst is over (the power fell 12 dB below its peak). */
	recv->ppk = power > recv->ppk ? power : recv->ppk - (recv->ppk >> 8);
	if ((int64_t)power * 16 >= (int64_t)recv->ppk) {
		FLRC_PROF_BEGIN(t_timing);
		corr = timing_loop(recv, err);
		FLRC_PROF_END(t_timing, FLRC_PROF_TIMING);
	}
	if (recv->state != GFSK_D2_TRACK) {
		FLRC_PROF_BEGIN(t_acq);
		acquisition_step(recv, diff_i, diff_q);
		FLRC_PROF_END(t_acq, FLRC_PROF_ACQ);
		corr += recv->jump;
		recv->jump = 0;
	} else {
		recv->cnt = recv->cnt < 255U ? recv->cnt + 1U : 255U;
	}
	if (recv->cfg.trig_db != 0U) {
		release_step(recv, power);
	}
	FLRC_PROF_END(t_step, step_id);
	return corr;
}

/* One symbol instant: detector, timing loop, acquisition; schedules the next two events. */
D2_HOT(edge_event) static void edge_event(struct gfsk_d2 *recv, struct gfsk_d2_sym *out, size_t cap, size_t *nout)
{
	int32_t cur_i, cur_q, power;
	uint32_t raw_pw;
	int64_t corr = 0;
	int64_t inc;

	FLRC_PROF_BEGIN(t_filt);
	filt(recv, recv->edge_pos, &cur_i, &cur_q, &raw_pw);
	FLRC_PROF_END(t_filt, FLRC_PROF_FILT_EDGE);
	FLRC_PROF_DO(flrc_prof.edge_events++;)
	recv->rssi = recv->have_prev ? recv->rssi + (int32_t)((raw_pw >> 3) - (recv->rssi >> 3)) : raw_pw;
	recv->last_pos = recv->edge_pos;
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
D2_HOT(run_events) static void run_events(struct gfsk_d2 *recv, struct gfsk_d2_sym *out, size_t cap, size_t *nout)
{
	while ((int32_t)(recv->nin - recv->due) >= 0) {
		if (recv->ev == EV_MID) {
			/* The midpoint is read only by the symbol steps of a burst (and the trigger of the
			 * idle one starts a burst before its next midpoint). */
			if (recv->state != GFSK_D2_IDLE) {
				FLRC_PROF_BEGIN(t_filt);
				filt(recv, recv->mid_pos, &recv->ym_i, &recv->ym_q, NULL);
				FLRC_PROF_END(t_filt, FLRC_PROF_FILT_MID);
			}
			FLRC_PROF_DO(flrc_prof.mid_events++;)
			recv->last_pos = recv->mid_pos;
			recv->ev = EV_EDGE;
			schedule(recv, recv->edge_pos);
		} else {
			edge_event(recv, out, cap, nout);
		}
	}
}

/* The power of a slice of FE_SLICE samples (both planes; 16 byte aligned): the vector sum or its C loop. */
static inline uint32_t slice_power(const int16_t *pl_i, const int16_t *pl_q)
{
#ifdef GFSK_D2_PIE
	uint64_t sum = (uint64_t)zdsp_pow_sum(pl_i, FE_SLICE / 2U) + zdsp_pow_sum(pl_q, FE_SLICE / 2U);

	return sum > 0x7FFFFFFFULL ? 0x7FFFFFFFU : (uint32_t)sum;
#else
	uint64_t sum = 0;

	for (uint32_t k = 0; k < FE_SLICE; k++) {
		sum += (uint64_t)((int32_t)pl_i[k] * pl_i[k] + (int32_t)pl_q[k] * pl_q[k]);
	}
	return sum > 0x7FFFFFFFULL ? 0x7FFFFFFFU : (uint32_t)sum;
#endif
}

/*
 * ceil(span / inc) for the idle gate's span (a few slices of symbols, so a quotient of at most about
 * a hundred): one 32 bit division of the operands shifted down, then exact corrections, in place of
 * the 64 bit libgcc division. A span beyond 2^40 (never seen) takes the exact division.
 */
D2_HOT(ceil_div_span) static inline uint64_t ceil_div_span(uint64_t span, uint64_t inc)
{
	uint64_t quot;

	if ((span >> 40) != 0U || (inc >> 8) == 0U) {
		return (span + inc - 1U) / inc;
	}
	quot = (uint32_t)(span >> 8) / (uint32_t)(inc >> 8);
	while (quot * inc < span) {
		quot++;
	}
	while (quot > 0U && (quot - 1U) * inc >= span) {
		quot--;
	}
	return quot;
}

/*
 * The idle power gate: true when the slice (already in the history) is as quiet as the noise, so that
 * its symbol events are not run. The raw floor follows the quiet slices (1/16, slices up to twice the
 * floor count as quiet), the gate holds below 1.5 times it. The events that fell due are stepped over
 * in one division, the trigger's fast mean is parked at the noise floor.
 */
D2_HOT(idle_gate) static bool idle_gate(struct gfsk_d2 *recv, uint32_t power)
{
	uint32_t delta;
	uint64_t span, inc;
	int32_t lim;

	if (recv->rawfloor == 0U) {
		recv->rawfloor = power | 1U;
		return false;
	}
	if ((uint64_t)power >= 2ULL * recv->rawfloor) {
		return false;
	}
	recv->rawfloor += (uint32_t)((int32_t)(power - recv->rawfloor) >> 4);
	if (2U * power >= 3U * recv->rawfloor) {
		return false;
	}
	recv->pfast = recv->nfloor;
	recv->have_prev = 0; /* the previous instant's filter output is not the symbol before the next */
	lim = (int32_t)(recv->nin - recv->nt / 2U - 1U);
	delta = (uint32_t)(lim - (int32_t)(recv->edge_pos >> 32));
	if ((int32_t)delta < 0) {
		return true; /* no symbol instant fell due in the slice */
	}
	inc = (uint64_t)recv->step + (uint64_t)(int64_t)recv->fr;
	if (inc < (recv->step >> 1)) {
		inc = recv->step >> 1;
	}
	span = ((uint64_t)delta + 1U) << 32;
	span -= recv->edge_pos & 0xFFFFFFFFULL;
	recv->last_pos = recv->edge_pos;
	recv->edge_pos += ceil_div_span(span, inc) * inc;
	recv->mid_pos = recv->edge_pos - (inc >> 1);
	recv->ev = EV_EDGE;
	schedule(recv, recv->edge_pos);
	return true;
}

D2_HOT(gfsk_d2_push) size_t gfsk_d2_push(struct gfsk_d2 *recv, const int16_t *in_i, const int16_t *in_q, size_t count,
		    struct gfsk_d2_sym *out, size_t out_cap)
{
	int16_t tmp_i[FE_SLICE] __attribute__((aligned(16))), tmp_q[FE_SLICE] __attribute__((aligned(16)));
	size_t nout = 0;

	FLRC_PROF_BEGIN(t_push);
	FLRC_PROF_DO(flrc_prof.samples += count;)
	for (size_t pos = 0; pos < count; pos += FE_SLICE) {
		size_t len = count - pos < FE_SLICE ? count - pos : FE_SLICE;
		const int16_t *src_i = &in_i[pos], *src_q = &in_q[pos];

		if (recv->cfg.dc_shift != 0U) {
			FLRC_PROF_BEGIN(t_fe);
			gfsk_fe_run(&recv->fe, src_i, src_q, len, tmp_i, tmp_q);
			FLRC_PROF_END(t_fe, FLRC_PROF_FE_RUN);
			src_i = tmp_i;
			src_q = tmp_q;
		}
		/* The events fall due at known sample counts: the samples up to one go in as a run. */
		FLRC_PROF_DO(uint32_t cyc_hist = 0, cyc_ev = 0;)
		D2_PIE_BEGIN(key);
		if (recv->state == GFSK_D2_IDLE && recv->warm >= TRIG_WARM && len == FE_SLICE && src_i == tmp_i &&
		    (recv->cfg.flags & GFSK_D2_IDLE_GATE) != 0U) {
			uint32_t spow = slice_power(tmp_i, tmp_q);

			history_put(recv, src_i, src_q, len);
			FLRC_PROF_DO(flrc_prof.gate_slices++;)
			if (idle_gate(recv, spow)) {
				FLRC_PROF_DO(flrc_prof.gated_slices++;)
				D2_PIE_END(key);
				continue;
			}
			recv->nin -= (uint32_t)len;
		}
		for (size_t idx = 0; idx < len;) {
			int32_t gap = (int32_t)(recv->due - recv->nin);
			size_t run = gap < 1 ? 1U : (size_t)gap;

			run = run > len - idx ? len - idx : run;
			FLRC_PROF_BEGIN(t_hist);
			history_put(recv, &src_i[idx], &src_q[idx], run);
			FLRC_PROF_BEGIN(t_ev);
			FLRC_PROF_DO(cyc_hist += t_ev - t_hist;)
			run_events(recv, out, out_cap, &nout);
			FLRC_PROF_DO(cyc_ev += flrc_prof_now() - t_ev;)
			idx += run;
		}
		D2_PIE_END(key);
		FLRC_PROF_DO(flrc_prof_add(FLRC_PROF_HIST_PUT, cyc_hist, (uint32_t)len);)
		FLRC_PROF_DO(flrc_prof_add(FLRC_PROF_RUN_EVENTS, cyc_ev, (uint32_t)len);)
	}
	FLRC_PROF_END(t_push, FLRC_PROF_D2_PUSH);
	return nout;
}

/* Wrap to +-0.5 turn (Q16). */
static inline int32_t wrap_q16(int32_t angle)
{
	return ((angle + 32768) & 0xFFFF) - 32768;
}

#define RF_SWEEPS 16
#define RF_PRIOR  2 /* weight (in symbols) of the prior on the main phase step */

D2_PLACE(gfsk_d2_refine_cfo) int32_t gfsk_d2_refine_cfo(struct gfsk_d2 *recv, uint32_t back, uint64_t pattern, unsigned int len,
			   bool apply)
{
	int32_t phi[GFSK_D2_RF_LEN], err[GFSK_D2_RF_LEN];
	int8_t sgn[GFSK_D2_RF_LEN], nbr[GFSK_D2_RF_LEN];
	int32_t cmn = 0, th0, th1 = 0, prior, nused = 0, nbr_sq = 0;
	unsigned int ones = 0;

	if (len < 3U || len > GFSK_D2_RF_LEN || back + len > GFSK_D2_DH || back + len > recv->nsym - recv->nsym0) {
		return INT32_MIN;
	}
	for (unsigned int idx = 0; idx < len; idx++) {
		uint32_t slot = (recv->nsym - 1U - back - (len - 1U - idx)) % GFSK_D2_DH;

		ones += (unsigned int)((pattern >> idx) & 1U);
		sgn[idx] = ((pattern >> idx) & 1U) != 0U ? 1 : -1;
		phi[idx] = atan2_q16(recv->dh_q[slot], recv->dh_i[slot]);
	}
	if (ones == 0U || ones == len) {
		return INT32_MIN;
	}
	/*
	 * The phase step of symbol i is c + s_i th0 + (s_(i-1) + s_(i+1)) th1: c the carrier offset's
	 * (2 pi cfo / Rb), th0 the symbol's own modulation, th1 the first neighbours' leakage through
	 * the transmit and receive filters. A short or lopsided pattern cannot tell c from th0, so th0 has
	 * a weak prior (the ideal pi h, the filter takes part of it) and th1 one at 0. Coordinate descent
	 * on the wrapped residuals of the interior symbols (the ones with both neighbours known); no
	 * assumption on the data, unlike the product of the ones' and the zeros' sums, which is biased
	 * by an ISI the two classes do not share.
	 */
	for (unsigned int idx = 1; idx + 1U < len; idx++) {
		nbr[idx] = (int8_t)(sgn[idx - 1U] + sgn[idx + 1U]);
		nbr_sq += nbr[idx] * nbr[idx];
		nused++;
	}
	prior = (int32_t)((recv->cfg.h_q12 != 0U ? recv->cfg.h_q12 : 2048U) * 8U);
	th0 = prior;
	for (unsigned int sweep = 0; sweep < RF_SWEEPS; sweep++) {
		int32_t acc = 0;

		for (unsigned int idx = 1; idx + 1U < len; idx++) {
			err[idx] = wrap_q16(phi[idx] - cmn - sgn[idx] * th0 - nbr[idx] * th1);
			acc += err[idx];
		}
		cmn += acc / nused;
		acc = 0;
		for (unsigned int idx = 1; idx + 1U < len; idx++) {
			err[idx] = wrap_q16(phi[idx] - cmn - sgn[idx] * th0 - nbr[idx] * th1);
			acc += sgn[idx] * err[idx];
		}
		th0 += (acc + RF_PRIOR * (prior - th0)) / (nused + RF_PRIOR);
		acc = 0;
		for (unsigned int idx = 1; idx + 1U < len; idx++) {
			err[idx] = wrap_q16(phi[idx] - cmn - sgn[idx] * th0 - nbr[idx] * th1);
			acc += nbr[idx] * err[idx];
		}
		th1 += (acc - RF_PRIOR * th1) / (nbr_sq + RF_PRIOR);
	}
	cmn = wrap_q16(cmn);
	{
		int32_t total = recv->cfo_now + (int32_t)(((int64_t)cmn * (int64_t)recv->cfg.bit_rate_hz) >> 16);

		if (apply) {
			set_cfo_at(recv, total, recv->last_pos);
			recv->locked = 1;
		}
		return total;
	}
}

void gfsk_d2_frame_end(struct gfsk_d2 *recv, uint32_t end_sample)
{
	if (recv->state != GFSK_D2_IDLE) {
		if (recv->frame_ended == 0U) {
			recv->frame_ended = 1U;
			recv->t_end = end_sample;
		}
	} else if (recv->released != 0U) {
		/* the framer works through the symbols of a slice after the receiver has released the burst in it */
		recv->released = 0U;
		recv->stats.frame_ends++;
		recv->stats.tail_samples += recv->t_release - end_sample;
	}
}

void gfsk_d2_get_stats(const struct gfsk_d2 *recv, struct gfsk_d2_stats *out)
{
	*out = recv->stats;
}

void gfsk_d2_hold(struct gfsk_d2 *recv)
{
	recv->held = 1;
}

D2_PLACE(gfsk_d2_ring_sym) int gfsk_d2_ring_sym(const struct gfsk_d2 *recv, uint32_t back, int16_t *soft)
{
	uint32_t slot;

	if (recv->cfg.det != GFSK_D2_DET_SYMBOL || back >= GFSK_D2_DH || back >= recv->nsym - recv->nsym0) {
		return -1;
	}
	slot = (recv->nsym - 1U - back) % GFSK_D2_DH;
	if (soft != NULL) { /* d is normalised to 12 bits: Im(d) is about 4095 at a clean symbol, the soft value 512 */
		*soft = (int16_t)(((int32_t)recv->dh_q[slot] * (int32_t)recv->soft_q12) >> 15);
	}
	return recv->dh_q[slot] > 0 ? 1 : 0;
}

uint32_t gfsk_d2_power(const struct gfsk_d2 *recv)
{
	return recv->rssi;
}

int32_t gfsk_d2_power_db(const struct gfsk_d2 *recv)
{
	/* 10 log10(p) = 3.0103 log2(p): the exponent by clz, the mantissa's log2 by a 16 entry table
	 * with linear interpolation (error a few 0.01 dB), in 1/100 dB; INT32_MIN for no power. */
	static const uint16_t log_tab[17] = {0, 87, 170, 248, 322, 392, 459, 524, 585,
					644, 700, 755, 807, 858, 907, 954, 1000}; /* 1000 log2(1 + k/16), rounded */
	uint32_t power = recv->rssi;
	uint32_t expo, frac, idx, rem;
	int64_t lg2;

	if (power == 0U) {
		return INT32_MIN;
	}
	expo = 31U - (uint32_t)__builtin_clz(power);
	frac = expo >= 12U ? (power >> (expo - 12U)) & 0xFFFU : (power << (12U - expo)) & 0xFFFU;
	idx = frac >> 8;
	rem = frac & 0xFFU;
	lg2 = (int64_t)expo * 1000 + log_tab[idx] + (((int64_t)log_tab[idx + 1U] - log_tab[idx]) * rem >> 8);
	return (int32_t)(lg2 * 30103 / 100000);
}
