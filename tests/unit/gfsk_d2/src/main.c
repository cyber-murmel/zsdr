/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of the 2 samples per symbol receiver (lib/gfsk/gfsk_d2.c) on bursts of the generalised
 * modulator (gfsk_modx.c): the FLRC bit rates and 1 and 2 Mb/s, modulation index, Gaussian BT, timing
 * offset, sample clock offset, carrier offset, noise, chunk-split invariance and the sync word search
 * behind it. With CONFIG_GFSK_D2_SWEEP an Eb/N0 sweep prints the bit error rate of the one symbol
 * detector, the half symbol detector and the 4 samples per symbol chain (gfsk_rate.c and the Ubertooth
 * core) side by side.
 */

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/ztest.h>

#include <test_rng.h>

#include <zsdr/gfsk_d2.h>
#include <zsdr/gfsk_modx.h>
#include <zsdr/gfsk_rate.h>

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

#define LEAD     40U   /* symbols of noise before the burst */
#define NPRE     64U   /* alternating bits before the data */
#define NDATA    1000U
#define NTAIL    40U   /* symbols of noise after it */
#define AMP      3000

#ifdef CONFIG_GFSK_D2_SWEEP
#define MAXBITS  60000U
#define MAXN     1000000U
#else
#define MAXBITS  (NPRE + NDATA + 64U)
#define MAXN     ((MAXBITS + LEAD + NTAIL) * 16U)
#endif

static struct zsdr_iq16 frame[MAXN];
static int16_t xi[MAXN], xq[MAXN];
static uint8_t txbits[MAXBITS];
static uint8_t payload[MAXBITS / 8U + 1U];
static struct gfsk_d2_sym syms[MAXBITS + 64U], syms2[MAXBITS + 64U];
static struct gfsk_sym rsyms[MAXBITS + 4096U];
static struct gfsk_d2 d2;
static struct gfsk_rate rate4;

static unsigned int fails;

static void before_each(void *fixture)
{
	ARG_UNUSED(fixture);
	test_rng_seed(0x9e3779b97f4a7c15ULL);
	fails = 0;
}

ZTEST_SUITE(gfsk_d2, NULL, NULL, before_each, NULL, NULL);

/* One burst: what to render. */
struct scen {
	double rb, fs, h, bt;
	double cfo, ppm;
	double if_hz;       /* intermediate frequency of the burst (the receiver's if_hz too) */
	double amp;         /* signal amplitude, 0: AMP */
	double dc;          /* DC offset on I and Q */
	double img_dbc;     /* mirror image level in dBc, 0: none */
	double ebn0_db;     /* above 90: no noise */
	unsigned int ndata;
	unsigned int lead_extra; /* input samples added to the lead */
};

static size_t lead_n;   /* input samples before the burst */
static size_t total_n;  /* input samples */

/* The bits: NPRE alternating, then ndata random. Returns the count. */
static unsigned int make_bits(unsigned int ndata)
{
	for (unsigned int k = 0; k < NPRE + ndata; k++) {
		txbits[k] = k < NPRE ? (uint8_t)(k & 1U) : (uint8_t)(test_rng_u32() >> 31);
	}
	return NPRE + ndata;
}

static void pack_bits(unsigned int nbits)
{
	memset(payload, 0, sizeof(payload));
	for (unsigned int k = 0; k < nbits; k++) {
		payload[k / 8U] |= (uint8_t)(txbits[k] << (7U - (k & 7U)));
	}
}

static double sigma_for(double amp, double ebn0_db, double rb, double fs)
{
	return sqrt(amp * amp * fs / (2.0 * pow(10.0, ebn0_db / 10.0) * rb));
}

/* Render txbits[0..nbits) at s->fs with the clock offset, between noise; sets lead_n, total_n. */
static void render(const struct scen *s, unsigned int nbits)
{
	struct gfsk_modx_cfg cfg = {
		.bit_rate_hz = (uint32_t)s->rb,
		.sample_rate_hz = (uint32_t)lrint(s->fs * (1.0 + s->ppm * 1e-6)),
		.h = (float)s->h, .bt = (float)s->bt, .if_hz = (int32_t)lrint(s->if_hz + s->cfo),
		.amp = (uint16_t)(s->amp != 0.0 ? s->amp : AMP), .nbits = nbits,
	};
	struct gfsk_modx mod;
	double sigma = s->ebn0_db > 90.0 ? 0.0 : sigma_for(s->amp != 0.0 ? s->amp : (double)AMP, s->ebn0_db, s->rb, s->fs);
	double img = s->img_dbc != 0.0 ? pow(10.0, s->img_dbc / 20.0) : 0.0;
	size_t nfr;
	int ret;

	pack_bits(nbits);
	ret = gfsk_modx_init(&mod, &cfg, payload, (nbits + 7U) / 8U);
	zassert_true(ret > 0, "modx init %d", ret);
	nfr = gfsk_modx_render(&mod, frame, MAXN);
	lead_n = (size_t)(LEAD * s->fs / s->rb) + s->lead_extra;
	total_n = lead_n + nfr + (size_t)(NTAIL * s->fs / s->rb);
	zassert_true(total_n <= MAXN, "buffer: %zu", total_n);
	for (size_t m = 0; m < total_n; m++) {
		double vi = 0, vq = 0;

		if (m >= lead_n && m - lead_n < nfr) {
			vi = frame[m - lead_n].i;
			vq = frame[m - lead_n].q;
			vi += img * frame[m - lead_n].i;
			vq -= img * frame[m - lead_n].q;
		}
		vi += s->dc;
		vq += s->dc;
		if (sigma > 0.0) {
			vi += sigma * test_rng_gauss();
			vq += sigma * test_rng_gauss();
		}
		zassert_true(fabs(vi) < 32767.0 && fabs(vq) < 32767.0, "int16 overflow");
		xi[m] = (int16_t)lrint(vi);
		xq[m] = (int16_t)lrint(vq);
	}
}

/*
 * Run the receiver over xi/xq in chunks; with @p acquire the acquisition starts at the burst. The
 * symbols go to @p out. Returns their count.
 */
static size_t run_d2(const struct gfsk_d2_cfg *cfg, size_t chunk, bool acquire,
		     struct gfsk_d2_sym *out)
{
	size_t got = 0, at = 0;

	zassert_equal(gfsk_d2_init(&d2, cfg), 0);
	while (at < total_n) {
		size_t c = total_n - at < chunk ? total_n - at : chunk;

		if (acquire && at < lead_n && at + c > lead_n) {
			c = lead_n - at;
		}
		if (acquire && at == lead_n) {
			gfsk_d2_acquire(&d2);
		}
		got += gfsk_d2_push(&d2, &xi[at], &xq[at], c, out + got,
				    MAXBITS + 64U - got);
		at += c;
	}
	return got;
}

static size_t run_rate4(const struct scen *s, struct gfsk_sym *out)
{
	struct gfsk_rate_cfg cfg = {
		.in_rate_hz = (uint32_t)s->fs, .bit_rate_hz = (uint32_t)s->rb,
		.h_q12 = (uint16_t)lrint(s->h * 4096.0), .dc_shift = 14,
		.cfo_hz = (int32_t)lrint(s->if_hz + s->cfo),
	};
	size_t got = 0;

	zassert_equal(gfsk_rate_init(&rate4, &cfg), 0);
	for (size_t at = 0; at < total_n; at += 4000U) {
		size_t c = total_n - at < 4000U ? total_n - at : 4000U;

		got += gfsk_rate_push(&rate4, &xi[at], &xq[at], c, out + got,
				      gfsk_rate_out_cap(&rate4, c));
	}
	got += gfsk_rate_flush(&rate4, out + got, 256);
	return got;
}

/*
 * Data bit errors against the best alignment of the decisions (they trail the burst by a constant
 * number of symbols); the data are the bits after the preamble's first 24.
 */
static unsigned int errors_of(const uint8_t *bits, size_t ns, unsigned int nbits, int *shift)
{
	unsigned int best = nbits;
	int best_d = 0;

	for (int d = -10; d <= 70; d++) {
		unsigned int e = 0;

		for (unsigned int k = 24; k < nbits - 4U; k++) {
			int idx = (int)k + d;

			if (idx < 0 || idx >= (int)ns || bits[idx] != txbits[k]) {
				e++;
			}
		}
		if (e < best) {
			best = e;
			best_d = d;
		}
	}
	if (shift != NULL) {
		*shift = best_d;
	}
	return best;
}

static unsigned int errors_d2(const struct gfsk_d2_sym *s, size_t ns, unsigned int nbits)
{
	static uint8_t bits[MAXBITS + 64U];

	for (size_t k = 0; k < ns; k++) {
		bits[k] = s[k].bit;
	}
	return errors_of(bits, ns, nbits, NULL);
}

static unsigned int errors_rate4(const struct gfsk_sym *s, size_t ns, unsigned int nbits)
{
	static uint8_t bits[MAXBITS + 4096U];

	for (size_t k = 0; k < ns; k++) {
		bits[k] = s[k].bit;
	}
	return errors_of(bits, ns, nbits, NULL);
}

static struct gfsk_d2_cfg cfg_of(const struct scen *s, uint8_t det)
{
	struct gfsk_d2_cfg cfg = {
		.in_rate_hz = (uint32_t)s->fs, .bit_rate_hz = (uint32_t)s->rb,
		.dc_shift = s->if_hz != 0.0 ? 0 : 14, .det = det, .if_hz = (int32_t)lrint(s->if_hz),
	};

	return cfg;
}

/* One round trip of the one symbol detector; the data bit errors. */
static unsigned int trip(const struct scen *s, uint8_t det, unsigned int tol)
{
	unsigned int nbits = make_bits(s->ndata);
	struct gfsk_d2_cfg cfg = cfg_of(s, det);
	unsigned int e;
	size_t ns;

	render(s, nbits);
	ns = run_d2(&cfg, 1000, true, syms);
	e = errors_d2(syms, ns, nbits);
	if (e > tol) {
		printk("FAIL if %d rb %d fs %d h %d bt %d cfo %d ppm %d ebn0 %d det %d: %u errors of %u\n",
		       (int)s->if_hz, (int)s->rb, (int)s->fs, (int)(s->h * 100), (int)(s->bt * 10), (int)s->cfo,
		       (int)s->ppm, (int)s->ebn0_db, det, e, nbits - 24U);
		fails++;
	}
	return e;
}

static const double rates[] = {0.26e6, 0.325e6, 0.52e6, 0.65e6, 1.0e6, 1.04e6, 1.3e6, 2.0e6};
static const double bts[] = {0.0, 0.5, 1.0};

ZTEST(gfsk_d2, test_round_trip_rates_bt)
{
	for (unsigned int k = 0; k < ARRAY_LEN(rates); k++) {
		for (unsigned int b = 0; b < ARRAY_LEN(bts); b++) {
			struct scen s = {.rb = rates[k], .fs = 4e6, .h = 0.5, .bt = bts[b],
					 .ebn0_db = 99, .ndata = NDATA};

			(void)trip(&s, GFSK_D2_DET_SYMBOL, 0);
			(void)trip(&s, GFSK_D2_DET_HALF, 0);
			if (rates[k] <= 1.0e6) {
				s.fs = 2e6;
				(void)trip(&s, GFSK_D2_DET_SYMBOL, 0);
			}
		}
	}
	zassert_equal(fails, 0U, "%u failed cases", fails);
}

ZTEST(gfsk_d2, test_round_trip_index)
{
	static const double hs[] = {0.35, 0.7};

	for (unsigned int a = 0; a < ARRAY_LEN(hs); a++) {
		for (unsigned int k = 0; k < ARRAY_LEN(rates); k++) {
			for (unsigned int b = 0; b < 2U; b++) {
				struct scen s = {.rb = rates[k], .fs = 4e6, .h = hs[a],
						 .bt = bts[b], .ebn0_db = 99, .ndata = NDATA};

				(void)trip(&s, GFSK_D2_DET_SYMBOL, 0);
			}
		}
	}
	zassert_equal(fails, 0U, "%u failed cases", fails);
}

/* Any fraction of a symbol of burst position: the timing loop finds the boundary. */
ZTEST(gfsk_d2, test_timing_offset)
{
	for (unsigned int b = 0; b < 2U; b++) {
		for (unsigned int k = 0; k < 16U; k++) {
			struct scen s = {.rb = 1.3e6, .fs = 4e6, .h = 0.5, .bt = bts[b],
					 .ebn0_db = 99, .ndata = NDATA};

			s.lead_extra = (unsigned int)lrint(4e6 / 1.3e6 * k / 16.0);
			(void)trip(&s, GFSK_D2_DET_SYMBOL, 0);
			s.rb = 0.26e6;
			s.lead_extra = (unsigned int)lrint(4e6 / 0.26e6 * k / 16.0);
			(void)trip(&s, GFSK_D2_DET_SYMBOL, 0);
		}
	}
	zassert_equal(fails, 0U, "%u failed cases", fails);
}

ZTEST(gfsk_d2, test_clock_offset)
{
	static const double ppms[] = {-50.0, 50.0};

	for (unsigned int p = 0; p < 2U; p++) {
		for (unsigned int k = 0; k < ARRAY_LEN(rates); k++) {
			struct scen s = {.rb = rates[k], .fs = 4e6, .h = 0.5, .bt = 0.5,
					 .ppm = ppms[p], .ebn0_db = 99, .ndata = NDATA};

			if (s.fs * (1.0 + s.ppm * 1e-6) < 2.0 * s.rb) {
				continue; /* the transmitter wants two samples a symbol at least */
			}
			(void)trip(&s, GFSK_D2_DET_SYMBOL, 0);
			s.ebn0_db = 18.0;
			(void)trip(&s, GFSK_D2_DET_SYMBOL, 2);
		}
	}
	zassert_equal(fails, 0U, "%u failed cases", fails);
}

/* The loop finds the clock offset itself (a larger one, so the term is well above the noise). */
ZTEST(gfsk_d2, test_clock_estimate)
{
	struct scen s = {.rb = 1.3e6, .fs = 4e6, .h = 0.5, .bt = 0.5, .ppm = 150.0, .ebn0_db = 99,
			 .ndata = NDATA};
	struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
	unsigned int nbits = make_bits(s.ndata);
	size_t ns;
	int32_t est;

	render(&s, nbits);
	ns = run_d2(&cfg, 1000, true, syms);
	zassert_true(ns > nbits - 40U);
	est = gfsk_d2_clock_ppm(&d2);
	/* The transmitter's sample clock is fast: its symbols are shorter in input samples. */
	zassert_true(abs(est) > 50 && abs(est) < 500, "clock estimate %d ppm", est);
}

/* Carrier offsets: the acquisition takes them out. */
ZTEST(gfsk_d2, test_cfo)
{
	static const double frac[] = {-0.2, -0.1, 0.1, 0.2};

	for (unsigned int c = 0; c < ARRAY_LEN(frac); c++) {
		for (unsigned int k = 0; k < ARRAY_LEN(rates); k++) {
			for (unsigned int b = 0; b < 2U; b++) {
				struct scen s = {.rb = rates[k], .fs = 4e6, .h = 0.5, .bt = bts[b],
						 .cfo = frac[c] * rates[k], .ebn0_db = 99,
						 .ndata = NDATA};
				struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
				unsigned int nbits = make_bits(s.ndata);
				size_t ns;
				unsigned int e;

				render(&s, nbits);
				ns = run_d2(&cfg, 1000, true, syms);
				e = errors_d2(syms, ns, nbits);
				if (e != 0U || fabs((double)gfsk_d2_cfo_hz(&d2) - s.cfo) >
							 0.02 * rates[k]) {
					printk("FAIL rb %d bt %d cfo %d: %u errors, estimate %d\n",
					       (int)rates[k], (int)(bts[b] * 10), (int)s.cfo, e,
					       gfsk_d2_cfo_hz(&d2));
					fails++;
				}
			}
		}
	}
	zassert_equal(fails, 0U, "%u failed cases", fails);
}

/* An offset the caller took out itself works without the estimate (the NCO alone). */
ZTEST(gfsk_d2, test_cfo_fixed)
{
	struct scen s = {.rb = 1.3e6, .fs = 4e6, .h = 0.5, .bt = 0.5, .cfo = 80e3, .ebn0_db = 99,
			 .ndata = NDATA};
	struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
	unsigned int nbits = make_bits(s.ndata);
	size_t ns;

	cfg.cfo_hz = 80000;
	cfg.flags = GFSK_D2_NO_CFO_EST;
	render(&s, nbits);
	ns = run_d2(&cfg, 1000, true, syms);
	zassert_equal(errors_d2(syms, ns, nbits), 0U);
	zassert_equal(gfsk_d2_cfo_hz(&d2), 80000);
}

ZTEST(gfsk_d2, test_noise)
{
	for (unsigned int k = 0; k < ARRAY_LEN(rates); k++) {
		struct scen s = {.rb = rates[k], .fs = 4e6, .h = 0.5, .bt = 0.5,
				 .cfo = 0.1 * rates[k], .ebn0_db = 18.0, .ndata = NDATA};

		/* 1e-3 needs about 11 dB: at 18 dB a 1000 bit frame is clean or nearly. */
		(void)trip(&s, GFSK_D2_DET_SYMBOL, 1);
		(void)trip(&s, GFSK_D2_DET_HALF, 1);
	}
	zassert_equal(fails, 0U, "%u failed cases", fails);
}

ZTEST(gfsk_d2, test_chunk_split)
{
	static const size_t chunks[] = {1, 7, 333, 4096};
	struct scen s = {.rb = 1.3e6, .fs = 4e6, .h = 0.5, .bt = 0.5, .cfo = 60e3, .ppm = 30.0,
			 .ebn0_db = 14.0, .ndata = NDATA};
	struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
	unsigned int nbits = make_bits(s.ndata);
	size_t ref;

	render(&s, nbits);
	ref = run_d2(&cfg, total_n, true, syms);
	zassert_true(ref > nbits - 40U, "symbols %zu", ref);
	for (unsigned int c = 0; c < ARRAY_LEN(chunks); c++) {
		size_t got = run_d2(&cfg, chunks[c], true, syms2);

		zassert_equal(got, ref, "chunk %zu: %zu symbols, whole %zu", chunks[c], got, ref);
		zassert_mem_equal(syms, syms2, ref * sizeof(syms[0]), "chunk %zu", chunks[c]);
	}
}

/* 21 bit preamble, 32 bit sync word, data: found by gfsk_sync, the data behind it right. */
#define SYNCWORD 0x9A3C5E71U

static void make_flrc_bits(unsigned int ndata)
{
	for (unsigned int k = 0; k < 21U; k++) {
		txbits[k] = (uint8_t)(k & 1U);
	}
	for (unsigned int k = 0; k < 32U; k++) {
		txbits[21U + k] = (uint8_t)((SYNCWORD >> (31U - k)) & 1U);
	}
	for (unsigned int k = 0; k < ndata; k++) {
		txbits[53U + k] = (uint8_t)(test_rng_u32() >> 31);
	}
}

static uint64_t pattern_of(unsigned int from, unsigned int len)
{
	uint64_t p = 0;

	for (unsigned int k = 0; k < len; k++) {
		p |= (uint64_t)txbits[from + k] << k;
	}
	return p;
}

/* Returns the data bit errors, or -1 for no match. */
static int sync_trip(double rb, double fs, double cfo, double ebn0, bool trigger, double bt,
		     double if_hz)
{
	const unsigned int ndata = 200U;
	struct scen s = {.rb = rb, .fs = fs, .h = 0.5, .bt = bt, .cfo = cfo, .ebn0_db = ebn0,
			 .if_hz = if_hz};
	struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
	static struct gfsk_sync sync;
	struct gfsk_sync_match m;
	unsigned int from = trigger ? 21U : 17U, len = trigger ? 32U : 36U;
	bool found = false;
	size_t ns;
	int errs = 0;

	make_flrc_bits(ndata);
	render(&s, 53U + ndata);
	if (trigger) {
		cfg.trig_db = 9;
	}
	ns = run_d2(&cfg, 1000, !trigger, syms);
	gfsk_sync_init(&sync);
	zassert_equal(gfsk_sync_set(&sync, 0, pattern_of(from, len), len, 4), 0);
	for (size_t k = 0; k < ns && !found; k++) {
		(void)gfsk_d2_sync_push(&sync, &syms[k]);
		found = gfsk_sync_take(&sync, &m);
	}
	if (!found) {
		(void)gfsk_sync_flush(&sync);
		found = gfsk_sync_take(&sync, &m);
	}
	if (!found) {
		printk("sync rb %d cfo %d ebn0 %d trig %d bt %d if %d: no match\n", (int)rb, (int)cfo,
		       (int)ebn0, trigger, (int)(bt * 10), (int)if_hz);
		return -1;
	}
	/* bit_pos counts the symbols pushed before the pattern: the data follow it. */
	for (unsigned int k = 0; k < ndata - 8U; k++) {
		size_t idx = m.bit_pos + len + (53U - from - len) + k;

		if (idx >= ns || syms[idx].bit != txbits[53U + k]) {
			errs++;
		}
	}
	if (errs > 1) {
		printk("sync rb %d cfo %d ebn0 %d trig %d bt %d if %d: %d data errors, match errors %u at %u\n",
		       (int)rb, (int)cfo, (int)ebn0, trigger, (int)(bt * 10), (int)if_hz, errs, m.errors,
		       (unsigned int)m.bit_pos);
	}
	return errs;
}

ZTEST(gfsk_d2, test_sync_53bit)
{
	static const double rbs[] = {1.3e6, 1.04e6, 0.65e6, 0.26e6};

	for (unsigned int k = 0; k < ARRAY_LEN(rbs); k++) {
		int e = sync_trip(rbs[k], 4e6, 0.1 * rbs[k], 19.0, false, 0.5, 0.0);

		zassert_true(e >= 0 && e <= 1, "rb %d: sync result %d", (int)rbs[k], e);
		e = sync_trip(rbs[k], 4e6, -0.15 * rbs[k], 99.0, false, 0.0, 0.0);
		zassert_true(e == 0, "rb %d BT off: sync result %d", (int)rbs[k], e);
	}
}

/* The built-in power trigger starts the acquisition by itself; the 32 bit word is found. */
ZTEST(gfsk_d2, test_sync_trigger)
{
	static const double rbs[] = {1.3e6, 0.65e6, 0.26e6};

	for (unsigned int k = 0; k < ARRAY_LEN(rbs); k++) {
		int e = sync_trip(rbs[k], 4e6, 0.08 * rbs[k], 22.0, true, 0.5, 0.0);

		zassert_true(e >= 0 && e <= 1, "rb %d: sync result %d", (int)rbs[k], e);
	}
}

/* IF 1 MHz at 4 MS/s: every FLRC rate fits; IF 0.5 MHz at 2 MS/s: the rates up to 0.65 Mb/s. */
ZTEST(gfsk_d2, test_lowif_rates)
{
	static const double r4[] = {1.3e6, 1.04e6, 0.65e6, 0.52e6, 0.325e6, 0.26e6};
	static const double r2[] = {0.65e6, 0.52e6, 0.325e6, 0.26e6};

	for (unsigned int pass = 0; pass < 2U; pass++) {
		unsigned int n = pass == 0U ? ARRAY_LEN(r4) : ARRAY_LEN(r2);

		for (unsigned int k = 0; k < n; k++) {
			for (unsigned int b = 0; b < 3U; b++) {
				for (int sgn = -1; sgn <= 1; sgn += 2) {
					double rb = pass == 0U ? r4[k] : r2[k];
					struct scen s = {.rb = rb, .fs = pass == 0U ? 4e6 : 2e6,
							 .if_hz = pass == 0U ? 1e6 : 0.5e6, .h = 0.5,
							 .bt = bts[b], .cfo = sgn * 0.12 * rb,
							 .ebn0_db = 99, .ndata = NDATA};

					(void)trip(&s, GFSK_D2_DET_SYMBOL, 0);
				}
			}
		}
	}
	zassert_equal(fails, 0U, "%u failed cases", fails);
}

/* Low IF with a DC offset 30 dB above the signal and a -25 dBc mirror image: BER unharmed. */
ZTEST(gfsk_d2, test_lowif_dc_image)
{
	static const double rbs[] = {1.3e6, 0.52e6, 0.26e6};

	for (unsigned int k = 0; k < ARRAY_LEN(rbs); k++) {
		struct scen s = {.rb = rbs[k], .fs = 4e6, .if_hz = 1e6, .h = 0.5, .bt = 0.5,
				 .cfo = 0.05 * rbs[k], .amp = 800, .ebn0_db = 14.0,
				 .ndata = NDATA};
		struct scen b = s, z = s;
		unsigned int e0, e1, e2;

		e0 = trip(&s, GFSK_D2_DET_SYMBOL, 1000);
		/* The same noise (seeded again) with the offset and the image. */
		test_rng_seed(0x9e3779b97f4a7c15ULL);
		b.dc = 17000;
		b.img_dbc = -25.0;
		e1 = trip(&b, GFSK_D2_DET_SYMBOL, 1000);
		/* The same without IF: DC remover instead (no image there). */
		test_rng_seed(0x9e3779b97f4a7c15ULL);
		z.if_hz = 0.0;
		z.dc = 17000;
		e2 = trip(&z, GFSK_D2_DET_SYMBOL, 1000);
		printk("lowif rb %d: errors clean %u, DC+image %u, no IF + DC remover %u\n",
		       (int)rbs[k], e0, e1, e2);
		/* A few more errors from the leaked image are fine, many are not. */
		zassert_true(e1 <= e0 + 6U + e0 / 2U, "rb %d: %u errors with DC and image, %u clean",
			     (int)rbs[k], e1, e0);
		/* e2 is informational: the slow DC remover leaves a residual at low rates. */
		(void)e2;
	}
}

ZTEST(gfsk_d2, test_lowif_sync)
{
	static const double rbs[] = {1.3e6, 0.65e6, 0.26e6};

	for (unsigned int k = 0; k < ARRAY_LEN(rbs); k++) {
		int e = sync_trip(rbs[k], 4e6, 0.1 * rbs[k], 19.0, false, 0.5, 1e6);

		zassert_true(e >= 0 && e <= 1, "rb %d IF: sync result %d", (int)rbs[k], e);
		e = sync_trip(rbs[k], 4e6, -0.08 * rbs[k], 22.0, true, 0.5, 1e6);
		zassert_true(e >= 0 && e <= 1, "rb %d IF trigger: sync result %d", (int)rbs[k], e);
	}
}

/* The 4 samples per symbol chain on the same bursts (the reference of the sweep). */
ZTEST(gfsk_d2, test_four_sps_reference)
{
	struct scen s = {.rb = 1.3e6, .fs = 4e6, .h = 0.5, .bt = 0.5, .ebn0_db = 99,
			 .ndata = NDATA};
	unsigned int nbits = make_bits(s.ndata);

	render(&s, nbits);
	zassert_equal(errors_rate4(rsyms, run_rate4(&s, rsyms), nbits), 0U);
}

ZTEST(gfsk_d2, test_init_limits)
{
	struct gfsk_d2_cfg cfg = {.in_rate_hz = 4000000U, .bit_rate_hz = 1300000U};

	zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
	cfg.bit_rate_hz = 2100000U;
	zassert_equal(gfsk_d2_init(&d2, &cfg), -EINVAL, "below 2 samples per symbol");
	cfg.bit_rate_hz = 125000U;
	zassert_equal(gfsk_d2_init(&d2, &cfg), -EINVAL, "filter beyond the taps");
	cfg.in_rate_hz = 2000000U;
	zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
}

#ifdef CONFIG_GFSK_D2_SWEEP

#define NSW 60000U

static double ber_d2(const struct scen *s, uint8_t det, unsigned int nbits)
{
	struct gfsk_d2_cfg cfg = cfg_of(s, det);
	size_t ns = run_d2(&cfg, 4000, true, syms);

	return (double)errors_d2(syms, ns, nbits) / (double)(nbits - 24U);
}

/* Eb/N0 at BER 1e-3 by log-linear interpolation of the table, or 99 when never reached. */
static double ebn0_at(const double *db, const double *ber, unsigned int n)
{
	for (unsigned int k = 1; k < n; k++) {
		if (ber[k - 1U] > 1e-3 && ber[k] <= 1e-3) {
			double f;

			if (ber[k] <= 0.0) {
				return db[k];
			}
			f = (log10(ber[k - 1U]) - log10(1e-3)) /
			    (log10(ber[k - 1U]) - log10(ber[k]));
			return db[k - 1U] + f * (db[k] - db[k - 1U]);
		}
	}
	return 99.0;
}

ZTEST(gfsk_d2, test_sweep)
{
	static const double rbs[] = {1.3e6, 0.26e6};
	static const double cfos[] = {0.0, 0.1};

	for (unsigned int r = 0; r < ARRAY_LEN(rbs); r++) {
		for (unsigned int c = 0; c < ARRAY_LEN(cfos); c++) {
			double db[14], b1[14], b2[14], b3[14], b4[14];
			unsigned int n = 0;

			printk("\nSWEEP rb %d kb/s h 0.5 BT 0.5 cfo %d percent of Rb, %u bits, fs 4 MS/s\n",
			       (int)(rbs[r] / 1e3), (int)(cfos[c] * 100), NSW);
			printk("ebn0_db  BER in ppm: d2_symbol  d2_half  d2_IF1MHz  4sps\n");
			for (double e = 4.0; e <= 16.0; e += 1.0, n++) {
				struct scen s = {.rb = rbs[r], .fs = 4e6, .h = 0.5, .bt = 0.5,
						 .cfo = cfos[c] * rbs[r], .ebn0_db = e,
						 .ndata = NSW - NPRE};
				unsigned int nbits = make_bits(s.ndata);

				struct scen si = s;

				si.if_hz = 1e6;
				render(&si, nbits);
				b3[n] = ber_d2(&si, GFSK_D2_DET_SYMBOL, nbits);
				render(&s, nbits);
				db[n] = e;
				b1[n] = ber_d2(&s, GFSK_D2_DET_SYMBOL, nbits);
				b2[n] = ber_d2(&s, GFSK_D2_DET_HALF, nbits);
				/* The 4 sps chain gets the exact offset in its NCO: a favour. */
				b4[n] = (double)errors_rate4(rsyms, run_rate4(&s, rsyms), nbits) /
					(double)(nbits - 24U);
				printk("%5d   %10d  %10d  %10d  %10d\n", (int)e, (int)lrint(b1[n] * 1e6),
				       (int)lrint(b2[n] * 1e6), (int)lrint(b3[n] * 1e6), (int)lrint(b4[n] * 1e6));
			}
			printk("Eb/N0 at BER 1e-3 in centi dB (9900: not reached): d2 symbol %d, d2 half %d, d2 IF %d, 4 sps %d\n",
			       (int)lrint(ebn0_at(db, b1, n) * 100), (int)lrint(ebn0_at(db, b2, n) * 100),
			       (int)lrint(ebn0_at(db, b3, n) * 100), (int)lrint(ebn0_at(db, b4, n) * 100));
		}
	}
}

#endif /* CONFIG_GFSK_D2_SWEEP */
