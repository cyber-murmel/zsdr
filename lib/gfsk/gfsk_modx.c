/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Generalised GFSK / CPFSK modulator, see include/zsdr/gfsk_modx.h.
 */

#include <errno.h>
#include <math.h>
#include <string.h>

#include <zsdr/gfsk_modx.h>

#define GRID GFSK_MODX_GRID
#define TURN_Q32 4294967296.0
#define SQRT1_2 0.70710678118654752440
#define BT_MIN 0.5
#define BIT_RATE_MIN_HZ 1000U
#define RAMP_HALF_TURN (ZDSP_COS_N / 2U)
#define Q15_ONE 32768
#define FRAC_Q16_MAX 0xFFFFU

static inline uint64_t min_u64(uint64_t left, uint64_t right)
{
	return left < right ? left : right;
}

/* Standard normal CDF. */
static double cdf(double zscore)
{
	return 0.5 * erfc(-zscore * SQRT1_2);
}

/* Antiderivative of the Gaussian CDF of unit sigma scaled by sigma: v cdf(v / s) + s pdf(v / s). */
static double cdf_int(double level, double sigma)
{
	double zscore = level / sigma;

	return level * cdf(zscore) + sigma * exp(-0.5 * zscore * zscore) / sqrt(ZSDR_TAU);
}

/* The Gaussian's scale and the truncated pulse's end values, found once per frame. */
struct pulse_shape {
	double sigma;
	double floor_q;
	double span;
};

/* Integral of the untruncated frequency pulse up to centred symbols from its centre. */
static double pulse_raw(double centred, double sigma)
{
	return cdf_int(centred + 0.5, sigma) - cdf_int(centred - 0.5, sigma);
}

static struct pulse_shape pulse_shape_of(double bt_product)
{
	struct pulse_shape shape = {0.0, 0.0, 1.0};

	if (bt_product > 0.0) {
		shape.sigma = sqrt(log(2.0)) / (ZSDR_TAU * bt_product);
		shape.floor_q = pulse_raw(-1.5, shape.sigma);
		shape.span = pulse_raw(1.5, shape.sigma) - shape.floor_q;
	}
	return shape;
}

/* Phase pulse q(x) of the symbol starting at x = 0: 0 at x = -1 and 1 at x = 2. */
static double phase_pulse(double pos, const struct pulse_shape *shape)
{
	if (shape->sigma <= 0.0) {
		return pos < 0.0 ? 0.0 : (pos > 1.0 ? 1.0 : pos);
	}
	return (pulse_raw(pos - 0.5, shape->sigma) - shape->floor_q) / shape->span;
}

/* One cosine table for all instances, filled by the first init (every writer stores the same). */
static int16_t cos_tab[ZDSP_COS_N];
static bool cos_ready;

static void cos_table_init(void)
{
	if (!__atomic_load_n(&cos_ready, __ATOMIC_ACQUIRE)) {
		zdsp_cos_init(cos_tab);
		__atomic_store_n(&cos_ready, true, __ATOMIC_RELEASE);
	}
}

static int32_t bit_at(const struct gfsk_modx *mod, int32_t j)
{
	uint32_t shift;
	uint32_t byte;

	if (j < 0 || (uint32_t)j >= mod->nbits) {
		return 0;
	}
	byte = mod->payload[(uint32_t)j >> 3];
	shift = (uint32_t)j & 7U;
	if (!mod->lsb_first) {
		shift = 7U - shift;
	}
	return ((byte >> shift) & 1U) != 0U ? 1 : -1;
}

int gfsk_modx_init(struct gfsk_modx *mod, const struct gfsk_modx_cfg *cfg, const uint8_t *payload,
		   size_t len)
{
	struct pulse_shape shape;
	double half_h;
	uint64_t nbits;
	uint64_t pad;
	uint64_t total;

	if (mod == NULL || cfg == NULL || (payload == NULL && len > 0U)) {
		return -EINVAL;
	}
	if (cfg->bit_rate_hz < BIT_RATE_MIN_HZ || cfg->bit_rate_hz > cfg->sample_rate_hz / 2U ||
	    cfg->sample_rate_hz > UINT32_MAX - cfg->bit_rate_hz ||
	    !(cfg->h > 0.0f && cfg->h <= GFSK_MODX_H_MAX) ||
	    !(cfg->bt == 0.0f || cfg->bt >= (float)BT_MIN) || cfg->amp < 1) {
		return -EINVAL;
	}
	nbits = cfg->nbits != 0U ? cfg->nbits : (uint64_t)len * 8U;
	if (nbits > (uint64_t)len * 8U || nbits > 0x7FFFFFF0ULL) {
		return -EINVAL;
	}
	/* Lead and tail of the frame: carrier symbols that hold the ramps, at least the pulse's one. */
	pad = ((uint64_t)cfg->ramp_samples * cfg->bit_rate_hz + cfg->sample_rate_hz - 1U) /
	      cfg->sample_rate_hz;
	pad = pad > 1U ? pad : 1U;
	total = ((nbits + 2U * pad) * cfg->sample_rate_hz + cfg->bit_rate_hz - 1U) /
		cfg->bit_rate_hz;
	if (total > INT32_MAX) {
		return -E2BIG;
	}
	memset(mod, 0, sizeof(*mod));
	cos_table_init();
	shape = pulse_shape_of((double)cfg->bt);
	half_h = 0.5 * (double)cfg->h;
	for (uint32_t i = 0; i < GFSK_MODX_TABLE_N; i++) {
		double pos = -1.0 + (double)i / (double)GRID;
		double turns = half_h * phase_pulse(pos, &shape);

		mod->pulse[i] = (uint32_t)(int64_t)llround(turns * TURN_Q32);
	}
	mod->payload = payload;
	mod->nbits = (uint32_t)nbits;
	mod->lsb_first = cfg->lsb_first;
	mod->rate = cfg->bit_rate_hz;
	mod->fs = cfg->sample_rate_hz;
	mod->total = total;
	mod->ramp = cfg->ramp_samples;
	if ((uint64_t)mod->ramp * 2U > mod->total) {
		mod->ramp = (uint32_t)(mod->total / 2U);
	}
	mod->amp = cfg->amp;
	mod->fq_step = (((uint64_t)cfg->bit_rate_hz << 32) + cfg->sample_rate_hz / 2U) /
		     cfg->sample_rate_hz;
	mod->if_step = (uint32_t)(int64_t)llround((double)cfg->if_hz * TURN_Q32 /
						(double)cfg->sample_rate_hz);
	mod->sym = -(int32_t)pad;
	mod->b_next = bit_at(mod, mod->sym + 1);
	return (int)total;
}

/* The pulse table at grid position base + (f16 >> 9) with the rest of f16 as the interpolation. */
static uint32_t tap(const uint32_t *tab, uint32_t base, uint32_t f16)
{
	uint32_t i = base + (f16 >> 9);
	uint32_t frac = (f16 & 0x1FFU) << 7;
	int32_t diff = (int32_t)(tab[i + 1U] - tab[i]);

	return tab[i] + (uint32_t)(int32_t)(((int64_t)diff * (int64_t)frac) >> 16);
}

static uint32_t signed_add(uint32_t acc, int32_t sign, uint32_t value)
{
	return sign > 0 ? acc + value : (sign < 0 ? acc - value : acc);
}

/* Ramp weight (Q15) of the i-th of ramp samples from the frame edge. */
static int32_t ramp_weight(const struct gfsk_modx *mod, uint32_t i)
{
	uint32_t idx = (uint32_t)(((uint64_t)i * RAMP_HALF_TURN) / mod->ramp);

	return (Q15_ONE - cos_tab[idx & (ZDSP_COS_N - 1U)]) >> 1;
}

/*
 * Per sample: 3 table taps (a load pair, a 64-bit multiply and an add each), a table lookup for
 * cos and sin, 2 multiplies for the amplitude, and the symbol clock (2 adds, a compare; a 64-bit
 * division and a bit fetch once per symbol).
 *
 * Placement: not marked with ZSDR_CODE(), which stops the build of an app whose place.h has no
 * rule for its category. It does not need a place: the apps that use it (apps/flrc) render every
 * frame ahead of the transmission, so it runs from flash and its speed only sets the time to
 * prepare a frame, not the pacing of the DAC.
 */
size_t gfsk_modx_render(struct gfsk_modx *mod, struct zsdr_iq16 *out, size_t want)
{
	size_t count = want;

	if (mod->total - mod->done < count) {
		count = (size_t)(mod->total - mod->done);
	}
	for (size_t k = 0; k < count; k++) {
		uint32_t f16 = (uint32_t)min_u64(mod->fq >> 16, FRAC_Q16_MAX);
		uint32_t phase = mod->if_acc + mod->past;
		int32_t cos_v;
		int32_t sin_v;
		int32_t amp = mod->amp;
		uint64_t index = mod->done;

		phase = signed_add(phase, mod->b_prev, tap(mod->pulse, 2U * GRID, f16));
		phase = signed_add(phase, mod->b_cur, tap(mod->pulse, GRID, f16));
		phase = signed_add(phase, mod->b_next, tap(mod->pulse, 0U, f16));
		zdsp_cs(cos_tab, phase, &cos_v, &sin_v);
		if (index < mod->ramp) {
			amp = (amp * ramp_weight(mod, (uint32_t)index)) >> 15;
		} else if (index >= mod->total - mod->ramp) {
			amp = (amp * ramp_weight(mod, (uint32_t)(mod->total - 1U - index))) >> 15;
		}
		out[k].i = (int16_t)((cos_v * amp + (Q15_ONE >> 1)) >> 15);
		out[k].q = (int16_t)((sin_v * amp + (Q15_ONE >> 1)) >> 15);

		mod->done++;
		mod->if_acc += mod->if_step;
		mod->fq += mod->fq_step;
		mod->r += mod->rate;
		if (mod->r >= mod->fs) {
			mod->r -= mod->fs;
			mod->sym++;
			mod->fq = ((uint64_t)mod->r << 32) / mod->fs;
			mod->past = signed_add(mod->past, mod->b_prev, mod->pulse[3U * GRID]);
			mod->b_prev = mod->b_cur;
			mod->b_cur = mod->b_next;
			mod->b_next = bit_at(mod, mod->sym + 1);
		}
	}
	return count;
}

int gfsk_modx_source_init(void *state, const void *cfg, const uint8_t *payload, size_t len)
{
	return gfsk_modx_init(state, cfg, payload, len);
}

size_t gfsk_modx_source_render(void *state, struct zsdr_iq16 *out, size_t want)
{
	return gfsk_modx_render(state, out, want);
}
