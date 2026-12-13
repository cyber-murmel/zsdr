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

#define GUARD_MAX 18U  /* errors of NGUARD bits at 13.5 dB (measured 12 and 11; 22 and 44 at 12.5 dB) */
#define NGUARD   16000U /* data bits of the default suite's BER guard */
#ifdef CONFIG_GFSK_D2_SWEEP
#define MAXBITS  60000U
#define MAXN     1000000U
#else
#define MAXBITS  (NPRE + NGUARD + 64U)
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
	double drift;       /* amplitude of a 2 kHz sine added to I and Q (a drifting offset) */
	double tone_hz, tone_amp; /* a complex tone (an interferer or LO leakage) */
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
		if (s->drift != 0.0) {
			double dv = s->drift * sin(2.0 * 3.14159265358979 * 2000.0 * (double)m / s->fs);

			vi += dv;
			vq += dv;
		}
		if (s->tone_amp != 0.0) {
			double ph = 2.0 * 3.14159265358979 * s->tone_hz * (double)m / s->fs;

			vi += s->tone_amp * cos(ph);
			vq += s->tone_amp * sin(ph);
		}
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
static size_t push_all(size_t chunk, bool acquire, struct gfsk_d2_sym *out)
{
	size_t got = 0, at = 0;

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

static size_t run_d2(const struct gfsk_d2_cfg *cfg, size_t chunk, bool acquire,
		     struct gfsk_d2_sym *out)
{
	zassert_equal(gfsk_d2_init(&d2, cfg), 0);
	return push_all(chunk, acquire, out);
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

static unsigned int err_from = 24U; /* first data bit that counts */
static unsigned int slip_count;     /* timing slips found by the last errors_of() */

/* Errors of bits[0..ns) against txbits[from..to) shifted by @p shift. */
static unsigned int block_errors(const uint8_t *bits, size_t ns, unsigned int from, unsigned int to,
				 int shift)
{
	unsigned int e = 0;

	for (unsigned int k = from; k < to; k++) {
		int idx = (int)k + shift;

		if (idx < 0 || idx >= (int)ns || bits[idx] != txbits[k]) {
			e++;
		}
	}
	return e;
}

/*
 * Data bit errors against the best alignment of the decisions (they trail the burst by a constant
 * number of symbols). A timing slip (a symbol lost or doubled) moves the alignment by one for the
 * rest of the burst: it is counted in slip_count and the alignment follows it, so one slip does not
 * count as half the remaining bits wrong.
 */
static unsigned int errors_of(const uint8_t *bits, size_t ns, unsigned int nbits, int *shift)
{
	const unsigned int block = 32U, last = nbits - 4U;
	unsigned int best = last - err_from, total = 0;
	int cur = 0;

	for (int d = -10; d <= 70; d++) {
		unsigned int e = block_errors(bits, ns, err_from, last, d);

		if (e < best) {
			best = e;
			cur = d;
		}
	}
	if (shift != NULL) {
		*shift = cur;
	}
	slip_count = 0;
	for (unsigned int k = err_from; k < last; k += block) {
		unsigned int to = MIN(k + block, last);
		unsigned int e = block_errors(bits, ns, k, to, cur);

		for (int d = -1; d <= 1 && e > 6U; d += 2) {
			unsigned int alt = block_errors(bits, ns, k, to, cur + d);

			if (alt + 8U < e) {
				e = alt;
				cur += d;
				slip_count++;
			}
		}
		total += e;
	}
	return total;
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
		.h_q12 = (uint16_t)lrint(s->h * 4096.0),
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
	if (e > tol || slip_count != 0U) {
		printk("FAIL slips %u if %d rb %d fs %d h %d bt %d cfo %d ppm %d ebn0 %d det %d: %u errors of %u\n",
		       slip_count, (int)s->if_hz, (int)s->rb, (int)s->fs, (int)(s->h * 100), (int)(s->bt * 10), (int)s->cfo,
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
	static const double hs[] = {0.35, 0.7, 1.0};

	for (unsigned int a = 0; a < ARRAY_LEN(hs); a++) {
		for (unsigned int k = 0; k < ARRAY_LEN(rates); k++) {
			for (unsigned int b = 0; b < ARRAY_LEN(bts); b++) {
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

/*
 * The loop finds the clock offset itself (150 ppm, well above the noise), read at the end of the
 * data: the loop is frozen when the power drops, so the noise behind the burst does not move it.
 */
ZTEST(gfsk_d2, test_clock_estimate)
{
	static const double ppms[] = {150.0, -150.0};

	for (unsigned int p = 0; p < ARRAY_LEN(ppms); p++) {
		struct scen s = {.rb = 1.3e6, .fs = 4e6, .h = 0.5, .bt = 0.5, .ppm = ppms[p],
				 .ebn0_db = 99, .ndata = NDATA};
		struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
		unsigned int nbits = make_bits(s.ndata);
		size_t ns;
		int32_t est;

		render(&s, nbits);
		total_n -= (size_t)(NTAIL * s.fs / s.rb); /* stop at the end of the data */
		ns = run_d2(&cfg, 1000, true, syms);
		zassert_true(ns > nbits - 40U);
		est = gfsk_d2_clock_ppm(&d2);
		/* A fast modulator clock makes the symbols longer in input samples: positive. */
		zassert_true(abs(est - (int)ppms[p]) <= 30, "clock estimate %d ppm, set %d", est,
			     (int)ppms[p]);
		/* Left running over the noise behind it, the estimate stays. */
		render(&s, nbits);
		(void)run_d2(&cfg, 1000, true, syms);
		est = gfsk_d2_clock_ppm(&d2);
		zassert_true(abs(est - (int)ppms[p]) <= 40, "clock estimate %d ppm after the burst, set %d",
			     est, (int)ppms[p]);
	}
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

/*
 * An offset the caller took out itself works without the estimate (the NCO alone): the fallback
 * for a link that knows its carrier offset (cfg.cfo_hz, GFSK_D2_NO_CFO_EST). Several rates and
 * both signs, h 0.5 and 1.0, clean and with noise; the rotator keeps exactly the nominal value.
 */
ZTEST(gfsk_d2, test_cfo_fixed)
{
	static const double rbs[] = {1.3e6, 0.26e6};
	static const double hs[] = {0.5, 1.0};

	for (unsigned int k = 0; k < ARRAY_LEN(rbs); k++) {
		for (unsigned int a = 0; a < ARRAY_LEN(hs); a++) {
			for (int sign = -1; sign <= 1; sign += 2) {
				for (unsigned int n = 0; n < 2U; n++) {
					double cfo = sign * 0.06 * rbs[k];
					struct scen s = {.rb = rbs[k], .fs = 4e6, .h = hs[a], .bt = 0.5,
							 .cfo = cfo, .ndata = NDATA,
							 .ebn0_db = n == 0U ? 99.0 : 16.0};
					struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
					unsigned int nbits = make_bits(s.ndata);
					unsigned int e;
					size_t ns;

					cfg.cfo_hz = (int32_t)lrint(cfo);
					cfg.flags = GFSK_D2_NO_CFO_EST;
					render(&s, nbits);
					ns = run_d2(&cfg, 1000, true, syms);
					e = errors_d2(syms, ns, nbits);
					if (e > (n == 0U ? 0U : 4U) || slip_count != 0U ||
					    gfsk_d2_cfo_hz(&d2) != cfg.cfo_hz) {
						printk("FAIL fixed cfo rb %d h %d cfo %d ebn0 %d: %u errors, cfo %d\n",
						       (int)rbs[k], (int)(hs[a] * 100), (int)cfo, (int)s.ebn0_db, e,
						       gfsk_d2_cfo_hz(&d2));
						fails++;
					}
				}
			}
		}
	}
	zassert_equal(fails, 0U, "%u failed cases", fails);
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

/* Preamble bits the sync pattern covers before the word (0: the defaults of sync_trip). */
static unsigned int sync_pre;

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

	if (sync_pre != 0U) {
		from = 21U - sync_pre;
		len = 32U + sync_pre;
	}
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

/* The search pattern is 4 preamble bits plus the 32 bit word (36 bits), the acquisition started
 * by the caller at the burst: the word is found, the data behind it right. */
ZTEST(gfsk_d2, test_sync_word_plus_4_preamble_oracle)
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

/*
 * Low IF with a DC offset 30 dB above the signal and a -25 dBc mirror image, a DC that drifts at
 * 2 kHz by as much as the signal, and a tone 50 kHz from DC at -10 dBc: the errors stay within a
 * few bits of the clean burst (14 dB Eb/N0 gives 0 to 3 errors in 1000 bits). The same DC without
 * IF goes to the DC remover (no image there).
 */
ZTEST(gfsk_d2, test_lowif_dc_image)
{
	static const double rbs[] = {1.3e6, 0.52e6, 0.26e6};

	for (unsigned int k = 0; k < ARRAY_LEN(rbs); k++) {
		struct scen s = {.rb = rbs[k], .fs = 4e6, .if_hz = 1e6, .h = 0.5, .bt = 0.5,
				 .cfo = 0.05 * rbs[k], .amp = 800, .ebn0_db = 14.0,
				 .ndata = NDATA};
		struct scen b = s, z = s, dr = s, tn = s;
		unsigned int e0, e1, e2, e3, e4;

		e0 = trip(&s, GFSK_D2_DET_SYMBOL, 3);
		/* The same noise (seeded again) with the offset and the image. */
		test_rng_seed(0x9e3779b97f4a7c15ULL);
		b.dc = 17000;
		b.img_dbc = -25.0;
		e1 = trip(&b, GFSK_D2_DET_SYMBOL, 5);
		/* The same without IF: DC remover instead (no image there). */
		test_rng_seed(0x9e3779b97f4a7c15ULL);
		z.if_hz = 0.0;
		z.dc = 17000;
		e2 = trip(&z, GFSK_D2_DET_SYMBOL, 5);
		test_rng_seed(0x9e3779b97f4a7c15ULL);
		dr.dc = 8000;
		dr.drift = 8000;
		e3 = trip(&dr, GFSK_D2_DET_SYMBOL, 5);
		test_rng_seed(0x9e3779b97f4a7c15ULL);
		tn.tone_hz = 50e3;
		tn.tone_amp = 250;
		e4 = trip(&tn, GFSK_D2_DET_SYMBOL, 5);
		printk("lowif rb %d: errors clean %u, DC+image %u, no IF + DC remover %u, drifting DC %u, tone at 50 kHz %u\n",
		       (int)rbs[k], e0, e1, e2, e3, e4);
	}
	zassert_equal(fails, 0U, "%u failed cases", fails);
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

/* One burst through the running receiver (no init); the data bit errors. */
static unsigned int burst_errors(const struct scen *s)
{
	unsigned int nbits = make_bits(s->ndata);
	size_t ns;

	render(s, nbits);
	ns = push_all(1000, true, syms);
	return errors_d2(syms, ns, nbits);
}

static void noise_only(size_t n, double sigma)
{
	lead_n = 0;
	total_n = n;
	for (size_t m = 0; m < n; m++) {
		xi[m] = (int16_t)lrint(sigma * test_rng_gauss());
		xq[m] = (int16_t)lrint(sigma * test_rng_gauss());
	}
}

/* A false trigger or an earlier packet must not bias the next one: each acquisition starts from the nominal offset. */
ZTEST(gfsk_d2, test_cfo_no_carryover)
{
	struct scen s = {.rb = 1.3e6, .fs = 4e6, .h = 0.5, .bt = 0.5, .cfo = 0.15 * 1.3e6,
			 .ebn0_db = 99, .ndata = 300U};
	struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
	static const double frac[] = {0.15, -0.1, 0.2, -0.2};

	zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
	/* Noise only, acquired as a false trigger would: a random estimate, then a packet. */
	for (unsigned int k = 0; k < 3U; k++) {
		noise_only(3000U, 500.0);
		gfsk_d2_acquire(&d2);
		(void)gfsk_d2_push(&d2, xi, xq, total_n, syms, gfsk_d2_out_cap(&d2, total_n));
	}
	zassert_equal(burst_errors(&s), 0U, "packet after a noise burst");
	zassert_true(abs(gfsk_d2_cfo_hz(&d2) - (int)s.cfo) < 0.02 * s.rb, "estimate %d, set %d",
		     gfsk_d2_cfo_hz(&d2), (int)s.cfo);
	/* Packets in a row with different offsets, the receiver never reset. */
	for (unsigned int k = 0; k < ARRAY_LEN(frac); k++) {
		s.cfo = frac[k] * s.rb;
		zassert_equal(burst_errors(&s), 0U, "packet %u at %d", k, (int)s.cfo);
		zassert_true(abs(gfsk_d2_cfo_hz(&d2) - (int)s.cfo) < 0.02 * s.rb,
			     "packet %u: estimate %d, set %d", k, gfsk_d2_cfo_hz(&d2), (int)s.cfo);
	}
	/* The nominal offset stays what the caller set. */
	zassert_equal(d2.cfg.cfo_hz, 0);
}

/*
 * set_cfo in the middle of a burst (the caller took the offset from elsewhere): the rotator stays
 * continuous at the last output, so the very next decisions are right.
 */
ZTEST(gfsk_d2, test_set_cfo_continuity)
{
	static const double frac[] = {0.2, -0.2, 0.1};

	for (unsigned int k = 0; k < ARRAY_LEN(frac); k++) {
		struct scen s = {.rb = 1.3e6, .fs = 4e6, .h = 0.5, .bt = 0.5, .cfo = frac[k] * 1.3e6,
				 .ebn0_db = 99, .ndata = 400U};
		struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
		unsigned int nbits = make_bits(s.ndata);
		size_t split, ns;

		cfg.flags = GFSK_D2_NO_CFO_EST;
		render(&s, nbits);
		split = lead_n + (size_t)((NPRE + 100U) * s.fs / s.rb);
		zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
		/* Pushed in odd chunks so the split lies between symbols and samples. */
		ns = 0;
		for (size_t at = 0; at < total_n;) {
			size_t c = at < split ? MIN(split - at, 333U) : 333U;

			c = MIN(c, total_n - at);
			if (at == lead_n) {
				gfsk_d2_acquire(&d2);
			}
			if (at < lead_n && at + c > lead_n) {
				c = lead_n - at;
			}
			if (at == split) {
				gfsk_d2_set_cfo(&d2, (int32_t)lrint(s.cfo));
			}
			ns += gfsk_d2_push(&d2, &xi[at], &xq[at], c, syms + ns,
					   MAXBITS + 64U - ns);
			at += c;
		}
		zassert_true(gfsk_d2_tracking(&d2));
		/* Before the call the offset is uncorrected: only what follows counts. */
		err_from = NPRE + 100U + 4U;
		zassert_equal(errors_d2(syms, ns, nbits), 0U, "cfo %d: errors after set_cfo",
			      (int)s.cfo);
		err_from = 24U;
	}
}

/* The refinement on the 32 sync word bits holds where the 7 product preamble estimate scatters. */
ZTEST(gfsk_d2, test_refine_cfo)
{
	static const double ebn0s[] = {99.0, 14.0};
	static const double frac[] = {0.15, -0.12, 0.05};

	for (unsigned int e = 0; e < ARRAY_LEN(ebn0s); e++) {
		for (unsigned int c = 0; c < ARRAY_LEN(frac); c++) {
			struct scen s = {.rb = 1.3e6, .fs = 4e6, .h = 0.5, .bt = 0.5,
					 .cfo = frac[c] * 1.3e6, .ebn0_db = ebn0s[e]};
			struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
			static struct gfsk_sync sync;
			struct gfsk_sync_match m;
			size_t ns, found = 0;
			int32_t est0, ref, applied;
			uint32_t back;

			make_flrc_bits(60U);
			render(&s, 53U + 60U);
			total_n -= (size_t)(NTAIL * s.fs / s.rb);
			ns = run_d2(&cfg, 1000, true, syms);
			est0 = gfsk_d2_cfo_hz(&d2);
			gfsk_sync_init(&sync);
			zassert_equal(gfsk_sync_set(&sync, 0, pattern_of(21U, 32U), 32U, 2), 0);
			for (size_t k = 0; k < ns && found == 0U; k++) {
				(void)gfsk_d2_sync_push(&sync, &syms[k]);
				if (gfsk_sync_take(&sync, &m)) {
					found = k + 1U;
				}
			}
			zassert_true(found != 0U, "no sync word");
			back = (uint32_t)(ns - 1U - (m.bit_pos + 31U));
			ref = gfsk_d2_refine_cfo(&d2, back, pattern_of(21U, 32U), 32U, false);
			zassert_not_equal(ref, INT32_MIN);
			zassert_equal(gfsk_d2_cfo_hz(&d2), est0, "apply = false must not change the CFO");
			applied = gfsk_d2_refine_cfo(&d2, back, pattern_of(21U, 32U), 32U, true);
			zassert_equal(applied, ref);
			zassert_equal(gfsk_d2_cfo_hz(&d2), ref);
			printk("refine ebn0 %d cfo %d: preamble estimate error %d Hz, refined error %d Hz\n",
			       (int)ebn0s[e], (int)s.cfo, est0 - (int)s.cfo, ref - (int)s.cfo);
			zassert_true(abs(ref - (int)s.cfo) <= 10000, "refined %d, set %d", ref, (int)s.cfo);
			/* The preamble estimate is unbiased now (the first symbols stay out of its sum): clean
			 * both are within 5 kHz (0.025 Rb), at 14 dB the 7 products of the preamble scatter
			 * by 10 kHz and more while the 32 bit refinement stays within a few kHz. */
			zassert_true(abs(est0 - (int)s.cfo) <= 20000, "preamble estimate %d, set %d", est0,
				     (int)s.cfo);
		}
	}
	/* A pattern the ring does not hold, or without both polarities, is refused. */
	zassert_equal(gfsk_d2_refine_cfo(&d2, 400U, 0x5555U, 16U, false), INT32_MIN);
	zassert_equal(gfsk_d2_refine_cfo(&d2, 10U, 0U, 16U, false), INT32_MIN);
}

/* How many preamble bits the search pattern can reach back over, in front of the 32 bit word. */
ZTEST(gfsk_d2, test_sync_preamble_reach)
{
	static const double rbs[] = {1.3e6, 0.65e6, 0.26e6};
	unsigned int worst = 21U;

	for (unsigned int k = 0; k < ARRAY_LEN(rbs); k++) {
		unsigned int best = 0;

		for (unsigned int n = 1; n <= 16U; n++) {
			int e;

			sync_pre = n;
			e = sync_trip(rbs[k], 4e6, 0.1 * rbs[k], 20.0, false, 0.5, 0.0);
			if (e < 0 || e > 1) {
				break;
			}
			best = n;
		}
		sync_pre = 0;
		printk("sync reach rb %d: word plus %u preamble bits\n", (int)rbs[k], best);
		worst = MIN(worst, best);
	}
	zassert_true(worst >= 8U, "only %u preamble bits reached", worst);
}

/* out_cap is enough for any input; the drop counter counts what a smaller buffer loses. */
ZTEST(gfsk_d2, test_out_cap_dropped)
{
	struct scen s = {.rb = 1.3e6, .fs = 4e6, .h = 0.5, .bt = 0.5, .ppm = 150.0,
			 .ebn0_db = 99, .ndata = 200U};
	struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
	unsigned int nbits = make_bits(s.ndata);
	size_t ref = 0, got = 0, at;

	render(&s, nbits);
	zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
	for (at = 0; at < total_n; at += 1000U) {
		size_t c = MIN(1000U, total_n - at);

		if (at == lead_n / 1000U * 1000U) {
			gfsk_d2_acquire(&d2);
		}
		ref += gfsk_d2_push(&d2, &xi[at], &xq[at], c, syms,
				    gfsk_d2_out_cap(&d2, c));
	}
	zassert_equal(gfsk_d2_dropped(&d2), 0U);
	zassert_true(ref > nbits - 40U);
	zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
	for (at = 0; at < total_n; at += 1000U) {
		size_t c = MIN(1000U, total_n - at);

		if (at == lead_n / 1000U * 1000U) {
			gfsk_d2_acquire(&d2);
		}
		got += gfsk_d2_push(&d2, &xi[at], &xq[at], c, syms, 1U);
	}
	zassert_true(gfsk_d2_dropped(&d2) > 0U);
	zassert_equal(got + gfsk_d2_dropped(&d2), ref, "kept %zu, dropped %u, all %zu", got,
		      gfsk_d2_dropped(&d2), ref);
}

/* Multiply-accumulates per input sample, in the units of the 4 samples per symbol formula (6 nt + 25) / ratio. */
ZTEST(gfsk_d2, test_op_counts)
{
	static const double rbs[] = {1.3e6, 1.04e6, 0.65e6, 0.52e6, 0.325e6, 0.26e6};

	printk("MAC per input sample, d2 at 4 MS/s: real taps 2 nt, complex taps (IF) 4 nt, plus 25 a"
	       " symbol output, over input samples per output (half a symbol); 4 sps: (6 nt + 25) / ratio\n");
	for (unsigned int k = 0; k < ARRAY_LEN(rbs); k++) {
		struct gfsk_d2_cfg cfg = {.in_rate_hz = 4000000U, .bit_rate_hz = (uint32_t)rbs[k]};
		double per_out = 4e6 / (2.0 * rbs[k]);
		double off, on;

		zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
		off = (2.0 * d2.nt + 25.0) / per_out;
		cfg.if_hz = 1000000;
		zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
		on = (4.0 * d2.nt + 25.0) / per_out;
		printk("rb %d: nt %u, IF off %d.%02d, IF on %d.%02d MAC per input sample (a mixer: +4)\n",
		       (int)rbs[k], d2.nt, (int)off, (int)(off * 100) % 100, (int)on,
		       (int)(on * 100) % 100);
		zassert_true(on > off);
	}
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
	/* A BT whose taps overflow 16 bits is refused, not wrapped. */
	cfg.in_rate_hz = 4000000U;
	cfg.bit_rate_hz = 1300000U;
	cfg.bt_q8 = 512U;
	zassert_equal(gfsk_d2_init(&d2, &cfg), -EINVAL);
	cfg.bt_q8 = 256U;
	zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
	/* The acquisition's counters are bytes and its window may double: acq_syms is clamped to 127. */
	cfg.bt_q8 = 0U;
	cfg.flags = GFSK_D2_ACQ_MIXED;
	cfg.acq_syms = 0U;
	zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
	zassert_equal(d2.cfg.acq_syms, 10U);
	cfg.acq_syms = 127U;
	zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
	zassert_equal(d2.cfg.acq_syms, 127U);
	cfg.acq_syms = 128U;
	zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
	zassert_equal(d2.cfg.acq_syms, 127U, "clamped");
	cfg.acq_syms = 255U;
	zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
	zassert_equal(d2.cfg.acq_syms, 127U, "clamped");
}

/* Samples pushed from the acquisition's start until the state leaves ACQ (all bits alike: the extension runs). */
static size_t acq_samples(bool hold)
{
	struct scen s = {.rb = 1.0e6, .fs = 4e6, .h = 0.5, .bt = 0.5, .ebn0_db = 99.0};
	struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
	size_t at;

	cfg.flags = GFSK_D2_ACQ_MIXED;
	cfg.acq_syms = 10U;
	memset(txbits, 1, 120U);
	render(&s, 120U);
	zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
	(void)gfsk_d2_push(&d2, xi, xq, lead_n, syms, MAXBITS);
	gfsk_d2_acquire(&d2);
	if (hold) {
		gfsk_d2_hold(&d2);
	}
	for (at = lead_n; at + 4U <= total_n; at += 4U) {
		(void)gfsk_d2_push(&d2, &xi[at], &xq[at], 4U, syms, 8U);
		if (d2.state == GFSK_D2_TRACK) {
			return at + 4U - lead_n;
		}
	}
	return 0;
}

/* The acquisition's extension (few differing pairs) ends with its window once the framer holds a candidate. */
ZTEST(gfsk_d2, test_acq_hold)
{
	size_t extended = acq_samples(false), held = acq_samples(true);

	zassert_true(held != 0U && extended != 0U, "no switch to TRACK: %zu, %zu", held, extended);
	zassert_true(held + 10U * 4U <= extended, "held %zu samples, extended %zu", held, extended);
	zassert_true(held <= 14U * 4U, "held: the window of 10 symbols, %zu samples", held);
	gfsk_d2_acquire(&d2); /* the next burst starts afresh */
	zassert_equal(d2.held, 0U);
}

/*
 * The modulator's symbol timing: the frequency pulse of one bit (the phase of a frame with the bit set
 * against one without) is centred on the bit's centre, burst start + (k + 1.5) symbols, so the
 * receiver's boundary instants are the integers. Measured at 16 samples a symbol.
 */
ZTEST(gfsk_d2, test_modx_pulse_centre)
{
	static const float bts[] = {0.0f, 0.5f, 0.7f};

	for (unsigned int b = 0; b < ARRAY_LEN(bts); b++) {
		struct gfsk_modx_cfg cfg = {.bit_rate_hz = 1000000, .sample_rate_hz = 16000000, .h = 0.25f,
					    .bt = bts[b], .amp = 20000, .nbits = 16};
		static struct zsdr_iq16 zero[1024];
		struct gfsk_modx mod;
		size_t nfr0, nfr1;
		double sum = 0, mom = 0;
		uint8_t pl0[2] = {0x00, 0x00}, pl1[2] = {0x00, 0x08};  /* bit 12 set */

		zassert_true(gfsk_modx_init(&mod, &cfg, pl0, 2) > 0);
		nfr0 = gfsk_modx_render(&mod, zero, 1024);
		memcpy(frame, zero, nfr0 * sizeof(zero[0]));
		zassert_true(gfsk_modx_init(&mod, &cfg, pl1, 2) > 0);
		nfr1 = gfsk_modx_render(&mod, zero, 1024);
		zassert_equal(nfr0, nfr1);
		for (size_t m = 1; m < nfr0; m++) {
			double a0 = atan2(frame[m].q, frame[m].i) - atan2(frame[m - 1].q, frame[m - 1].i);
			double a1 = atan2(zero[m].q, zero[m].i) - atan2(zero[m - 1].q, zero[m - 1].i);
			double df = a1 - a0;

			df -= 2.0 * 3.14159265358979 * floor(df / (2.0 * 3.14159265358979) + 0.5);
			sum += df;
			mom += df * ((double)m - 0.5);
		}
		/* the frame starts one symbol before bit 0: bit 12 is centred at 12 + 1.5 symbols */
		printk("modx bt %d/100: frequency pulse centroid %d/1000 symbol (expected 13500), area %d mrad\n",
		       (int)lrint(bts[b] * 100), (int)lrint(mom / sum / 16.0 * 1000.0), (int)lrint(sum * 1000.0));
		zassert_within(mom / sum / 16.0, 13.5, 0.01, "centroid");
	}
}

/*
 * The preamble estimate at zero carrier offset has no bias: with the first symbols of the burst in
 * its sum it sat at -0.015 Rb (the carrier lead and the half formed steps), which cost 0.4 dB.
 */
ZTEST(gfsk_d2, test_cfo_estimate_bias)
{
	for (unsigned int r = 0; r < 2U; r++) {
		double rb = r == 0U ? 1.3e6 : 0.26e6;
		double sum = 0.0, sum2 = 0.0;

		for (unsigned int t = 0; t < 16U; t++) {
			struct scen s = {.rb = rb, .fs = 4e6, .h = 0.5, .bt = 0.5, .ebn0_db = 13.0, .ndata = 600};
			struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
			double est;

			render(&s, make_bits(s.ndata));
			(void)run_d2(&cfg, 4000, true, syms);
			est = (double)gfsk_d2_cfo_hz(&d2) / rb;
			sum += est;
			sum2 += est * est;
		}
		printk("cfo estimate rb %d: mean %d/10000 Rb, rms %d/10000\n", (int)(rb / 1e3),
		       (int)lrint(sum / 16.0 * 1e4), (int)lrint(sqrt(sum2 / 16.0) * 1e4));
		zassert_true(fabs(sum / 16.0) < 0.006, "bias %d/10000 Rb", (int)lrint(sum / 16.0 * 1e4));
		zassert_true(sqrt(sum2 / 16.0) < 0.012, "rms %d/10000 Rb", (int)lrint(sqrt(sum2 / 16.0) * 1e4));
	}
}

/* The sps window: 0.125 and 0.25 Mb/s from a 2 MS/s ring (16 and 8 sps) and 0.25 Mb/s at 4 MS/s. */
ZTEST(gfsk_d2, test_sps_window)
{
	static const struct {
		double rb, fs;
	} cases[] = {{0.125e6, 2e6}, {0.25e6, 2e6}, {0.25e6, 4e6}, {0.5e6, 2e6}};
	static const double hs[] = {0.5, 1.0};

	for (unsigned int c = 0; c < ARRAY_LEN(cases); c++) {
		for (unsigned int a = 0; a < ARRAY_LEN(hs); a++) {
			for (unsigned int b = 0; b < ARRAY_LEN(bts); b++) {
				struct scen s = {.rb = cases[c].rb, .fs = cases[c].fs, .h = hs[a],
						 .bt = bts[b], .cfo = 0.05 * cases[c].rb, .ebn0_db = 99,
						 .ndata = NDATA};

				(void)trip(&s, GFSK_D2_DET_SYMBOL, 0);
			}
		}
	}
	zassert_equal(fails, 0U, "%u failed cases", fails);
}

/* h 1.0 (half symbol detector, picked by itself): carrier offset and timing hold in noise. */
ZTEST(gfsk_d2, test_index_one_cfo_noise)
{
	static const double rbs[] = {1.3e6, 1.0e6, 0.26e6};
	static const double fr[] = {-0.15, 0.0, 0.15};

	for (unsigned int k = 0; k < ARRAY_LEN(rbs); k++) {
		for (unsigned int c = 0; c < ARRAY_LEN(fr); c++) {
			struct scen s = {.rb = rbs[k], .fs = 4e6, .h = 1.0, .bt = 0.5,
					 .cfo = fr[c] * rbs[k], .ebn0_db = 16, .ndata = NDATA, .ppm = 100};
			struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
			unsigned int nbits = make_bits(s.ndata);
			unsigned int e;
			size_t ns;

			render(&s, nbits);
			ns = run_d2(&cfg, 1000, true, syms);
			e = errors_d2(syms, ns, nbits);
			if (e > 6U || slip_count != 0U ||
			    fabs((double)gfsk_d2_cfo_hz(&d2) - s.cfo) > 0.03 * rbs[k]) {
				printk("FAIL h 1 rb %d cfo %d: %u errors, %u slips, estimate %d\n", (int)rbs[k],
				       (int)s.cfo, e, slip_count, gfsk_d2_cfo_hz(&d2));
				fails++;
			}
		}
	}
	zassert_equal(fails, 0U, "%u failed cases", fails);
	/* h >= 2 is not a valid index; the soft value of a clean symbol is the same at any h. */
	{
		struct gfsk_d2_cfg cfg = {.in_rate_hz = 4000000U, .bit_rate_hz = 1300000U,
					  .h_q12 = 8192U, .dc_shift = 14};

		zassert_equal(gfsk_d2_init(&d2, &cfg), -EINVAL);
	}
	for (unsigned int a = 0; a < 3U; a++) {
		static const double hv[] = {0.35, 0.5, 1.0};
		struct scen s = {.rb = 1.3e6, .fs = 4e6, .h = hv[a], .bt = 0.0, .ebn0_db = 99,
				 .ndata = NDATA};
		struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
		unsigned int nbits = make_bits(s.ndata);
		size_t ns;
		long sum = 0, cnt = 0;

		render(&s, nbits);
		ns = run_d2(&cfg, 1000, true, syms);
		for (size_t k = 40; k < ns - 40U; k++) {
			sum += abs(syms[k].soft);
			cnt++;
		}
		zassert_true(cnt > 0 && sum / cnt > 380 && sum / cnt < 640, "h %d: mean |soft| %ld",
			     (int)(hv[a] * 100), cnt > 0 ? sum / cnt : -1);
	}
}

/* The power reading is linear over 40 dB, through the magnitude limiter of the symbol chain. */
ZTEST(gfsk_d2, test_power_linear)
{
	static const int amps[] = {30000, 9487, 3000, 949, 300};
	int32_t ref = 0;

	for (unsigned int k = 0; k < ARRAY_LEN(amps); k++) {
		struct scen s = {.rb = 1.3e6, .fs = 4e6, .h = 0.5, .bt = 0.5, .ebn0_db = 99,
				 .amp = amps[k], .ndata = 200};
		struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
		unsigned int nbits = make_bits(s.ndata);
		int32_t db, want;

		render(&s, nbits);
		zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
		zassert_equal(gfsk_d2_power(&d2), 0U);
		(void)gfsk_d2_push(&d2, xi, xq, lead_n + 500U, syms, MAXBITS);
		db = gfsk_d2_power_db(&d2);
		if (k == 0U) {
			ref = db;
		}
		want = ref - (int32_t)lrint(2000.0 * log10((double)amps[0] / (double)amps[k]));
		printk("power amp %d: %d centi dB, linear prediction %d\n", amps[k], db, want);
		zassert_true(abs(db - want) <= 30, "amp %d: %d centi dB, expected %d", amps[k], db, want);
		/* the signal's own level: unit gain, within 1 dB */
		zassert_true(abs(db - (int32_t)lrint(2000.0 * log10((double)amps[k]))) <= 100,
			     "amp %d: %d", amps[k], db);
	}
}

/*
 * The framer's job: no oracle. A burst of an AGC preamble (8 or 32 alternating bits), the 21 bit
 * preamble, the 32 bit word and data in noise of random length; the power trigger starts the
 * acquisition and the search takes the word plus the last 8 preamble bits. Detection means the
 * match is found and the 128 data bits behind it are right within 6 errors.
 */
#define FR_BURSTS 200U
#define FR_TRIG_DB 5U

static unsigned int fr_agc; /* alternating bits ahead of the 21 bit preamble */

static void make_framer_bits(unsigned int ndata)
{
	unsigned int npre = fr_agc + 21U;

	for (unsigned int k = 0; k < npre; k++) {
		txbits[k] = (uint8_t)(k & 1U);
	}
	for (unsigned int k = 0; k < 32U; k++) {
		txbits[npre + k] = (uint8_t)((SYNCWORD >> (31U - k)) & 1U);
	}
	for (unsigned int k = 0; k < ndata; k++) {
		txbits[npre + 32U + k] = (uint8_t)(test_rng_u32() >> 31);
	}
}

/* Detections out of FR_BURSTS bursts; with @p pat_fail the burst count of wrong positions. */
static unsigned int framer_rate(double rb, double ebn0, unsigned int agc, unsigned int *wrong)
{
	const unsigned int ndata = 160U;
	unsigned int npre = agc + 21U, hits = 0;
	static struct gfsk_sync sync;
	struct gfsk_sync_match m;

	*wrong = 0;
	fr_agc = agc;
	for (unsigned int n = 0; n < FR_BURSTS; n++) {
		struct scen s = {.rb = rb, .fs = 4e6, .h = 0.5, .bt = 0.5,
				 .cfo = ((double)(test_rng_u32() % 2001U) / 1000.0 - 1.0) * 0.12 * rb,
				 .ebn0_db = ebn0, .lead_extra = test_rng_u32() % 400U};
		struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
		unsigned int len = 40U, errs = 0;
		bool found = false;
		size_t ns;

		make_framer_bits(ndata);
		render(&s, npre + 32U + ndata);
		cfg.trig_db = FR_TRIG_DB;
		ns = run_d2(&cfg, 1000, false, syms);
		gfsk_sync_init(&sync);
		zassert_equal(gfsk_sync_set(&sync, 0, pattern_of(npre - 8U, len), len, 4), 0);
		for (size_t k = 0; k < ns && !found; k++) {
			(void)gfsk_d2_sync_push(&sync, &syms[k]);
			found = gfsk_sync_take(&sync, &m);
		}
		if (!found) {
			continue;
		}
		for (unsigned int k = 0; k < 128U; k++) {
			size_t idx = m.bit_pos + len + k;

			if (idx >= ns || syms[idx].bit != txbits[npre + 32U + k]) {
				errs++;
			}
		}
		if (errs <= 6U) {
			hits++;
		} else {
			(*wrong)++;
		}
	}
	return hits;
}

/* Sync false alarms on pure noise: trigger and search on, seconds of noise at the framer's level. */
static unsigned int framer_false_syncs(double rb, double ebn0, unsigned int msamples)
{
	static struct gfsk_sync sync;
	struct gfsk_sync_match m;
	struct gfsk_d2_cfg cfg = {.in_rate_hz = 4000000U, .bit_rate_hz = (uint32_t)rb, .dc_shift = 14,
				  .trig_db = FR_TRIG_DB};
	double sigma = sigma_for(AMP, ebn0, rb, 4e6);
	unsigned int found = 0;
	size_t chunk = 3000;

	fr_agc = 0;
	make_framer_bits(0);
	gfsk_sync_init(&sync);
	zassert_equal(gfsk_sync_set(&sync, 0, pattern_of(13U, 40U), 40U, 4), 0);
	zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
	for (size_t done = 0; done < (size_t)msamples * 1000000U; done += chunk) {
		size_t ns;

		noise_only(chunk, sigma);
		ns = gfsk_d2_push(&d2, xi, xq, chunk, syms, MAXBITS);
		for (size_t k = 0; k < ns; k++) {
			(void)gfsk_d2_sync_push(&sync, &syms[k]);
			while (gfsk_sync_take(&sync, &m)) {
				found++;
			}
		}
	}
	return found;
}

ZTEST(gfsk_d2, test_framer_detection)
{
	static const double rbs[] = {1.3e6, 0.26e6};
	static const unsigned int agcs[] = {8, 32};
	static const double ebn0s[] = {12.0, 14.0};

	for (unsigned int k = 0; k < ARRAY_LEN(rbs); k++) {
		for (unsigned int a = 0; a < ARRAY_LEN(agcs); a++) {
			for (unsigned int e = 0; e < ARRAY_LEN(ebn0s); e++) {
				unsigned int wrong, hits = framer_rate(rbs[k], ebn0s[e], agcs[a], &wrong);

				printk("framer rb %d agc %u ebn0 %d: %u of %u detected, %u wrong\n",
				       (int)rbs[k], agcs[a], (int)ebn0s[e], hits, FR_BURSTS, wrong);
				if (hits * 100U < FR_BURSTS * (ebn0s[e] < 14.0 ? 90U : (agcs[a] >= 32U ? 99U : 97U))) {
					fails++;
				}
			}
		}
	}
	zassert_equal(fails, 0U, "%u rates below the detection bound", fails);
}

ZTEST(gfsk_d2, test_framer_false_sync)
{
	/* 1 s of noise (4 MS/s) at each rate: no false sync. */
	zassert_equal(framer_false_syncs(1.3e6, 14.0, 4), 0U);
	zassert_equal(framer_false_syncs(0.26e6, 14.0, 4), 0U);
}

/*
 * Sweep guard: a short BER point at 13.5 dB Eb/N0 (BER about 5e-4 to 1e-3 here), so a loss of 1 dB
 * (BER 2.5 times higher) or a broken loop shows in the default suite.
 */
static unsigned int guard_errors(double rb, double ebn0)
{
	struct scen s = {.rb = rb, .fs = 4e6, .h = 0.5, .bt = 0.5, .ebn0_db = ebn0, .ndata = NGUARD};
	struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
	unsigned int nbits = make_bits(s.ndata);
	size_t ns;
	unsigned int e;

	render(&s, nbits);
	ns = run_d2(&cfg, 4000, true, syms);
	e = errors_d2(syms, ns, nbits);
	printk("guard rb %d ebn0 %d.%d: %u errors of %u (slips %u)\n", (int)rb, (int)ebn0,
	       (int)(ebn0 * 10) % 10, e, nbits - 24U, slip_count);
	zassert_equal(slip_count, 0U);
	return e;
}

ZTEST(gfsk_d2, test_ber_guard)
{
	static const double rbs[] = {1.3e6, 0.26e6};

	for (unsigned int k = 0; k < ARRAY_LEN(rbs); k++) {
		unsigned int e = guard_errors(rbs[k], 13.5);

		zassert_true(e <= GUARD_MAX, "rb %d: %u errors at 13.5 dB", (int)rbs[k], e);
		/* and the point 1 dB lower must be visibly worse: the guard has the resolution */
		zassert_true(guard_errors(rbs[k], 12.5) > e, "rb %d: no 1 dB resolution", (int)rbs[k]);
	}
}


#ifdef CONFIG_GFSK_D2_SWEEP

#define NSW 60000U

static unsigned int sweep_slips; /* timing slips counted over a sweep */

static double ber_d2(const struct scen *s, uint8_t det, unsigned int nbits)
{
	struct gfsk_d2_cfg cfg = cfg_of(s, det);
	size_t ns = run_d2(&cfg, 4000, true, syms);
	unsigned int e = errors_d2(syms, ns, nbits);

	sweep_slips += slip_count;
	return (double)e / (double)(nbits - 24U);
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
			printk("timing slips in the d2 columns: %u\n", sweep_slips);
			sweep_slips = 0;
			printk("Eb/N0 at BER 1e-3 in centi dB (9900: not reached): d2 symbol %d, d2 half %d, d2 IF %d, 4 sps %d\n",
			       (int)lrint(ebn0_at(db, b1, n) * 100), (int)lrint(ebn0_at(db, b2, n) * 100),
			       (int)lrint(ebn0_at(db, b3, n) * 100), (int)lrint(ebn0_at(db, b4, n) * 100));
		}
	}
}

/* Eb/N0 at BER 1e-3 (centi dB) of d2 at the receive BT, the carrier offset (fraction of Rb) estimated
 * or given exactly; the timing slips of the sweep go to sweep_slips. */
static int d2_loss_centi_db(double rb, double cfo, uint16_t bt_q8, bool exact)
{
	double db[20], ber[20];
	unsigned int n = 0;

	sweep_slips = 0;
	for (double e = 8.0; e <= 16.01; e += 0.5, n++) {
		struct scen s = {.rb = rb, .fs = 4e6, .h = 0.5, .bt = 0.5, .cfo = cfo * rb, .ebn0_db = e,
				 .ndata = NSW - NPRE};
		struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
		unsigned int nbits = make_bits(s.ndata);

		cfg.bt_q8 = bt_q8;
		if (exact) {
			cfg.cfo_hz = (int32_t)lrint(s.cfo);
			cfg.flags = GFSK_D2_NO_CFO_EST;
		}
		render(&s, nbits);
		db[n] = e;
		ber[n] = (double)errors_d2(syms, run_d2(&cfg, 4000, true, syms), nbits) / (double)(nbits - 24U);
		sweep_slips += slip_count;
	}
	return (int)lrint(ebn0_at(db, ber, n) * 100);
}

/*
 * Where the implementation loss goes: Eb/N0 at BER 1e-3 (centi dB) with the receive filter's BT, the
 * exact carrier offset given instead of estimated, and the timing slips.
 */
ZTEST(gfsk_d2, test_loss)
{
	static const uint16_t bts_q8[] = {0, 128, 154, 179};
	static const double cfos[] = {0.0, 0.1};
	static const double rbs[] = {1.3e6, 0.26e6};

	for (unsigned int c = 0; c < ARRAY_LEN(rbs) * ARRAY_LEN(cfos) * 2U; c++) {
		double rb = rbs[c / (ARRAY_LEN(cfos) * 2U)];
		double cfo = cfos[(c / 2U) % ARRAY_LEN(cfos)];
		bool exact = (c & 1U) != 0U;

		for (unsigned int v = 0; v < ARRAY_LEN(bts_q8); v++) {
			int centi = d2_loss_centi_db(rb, cfo, bts_q8[v], exact);

			printk("loss rb %d cfo %d%% rx BT %d/100 %s: Eb/N0 at 1e-3 %d centi dB, slips %u\n",
			       (int)(rb / 1e3), (int)(cfo * 100), bts_q8[v] * 100 / 256,
			       exact ? "exact CFO" : "estimated CFO", centi, sweep_slips);
		}
	}
}

/* ---- Diagnosis: a float receiver at the known symbol instants (test only) ---- */

#define FL_QTAP 1U /* Q15 taps */
#define FL_QPOS 2U /* positions on the 1/32 sample row grid */
#define FL_YLIM 4U /* the magnitude limit of the integer chain (14 bit peak) */

static void fl_filt(const struct scen *s, double bt, double t, unsigned int flags, double *yi, double *yq)
{
	double sps = s->fs / s->rb;
	unsigned int nt = 2U * (unsigned int)ceil(1.5 * sps);
	double sigma = 0.13251 / bt;
	double w[64], sum = 0.0, ai = 0.0, aq = 0.0;
	long n0;
	double fr;

	if (flags & FL_QPOS) {
		t = floor(t * 32.0 + 0.5) / 32.0;
	}
	n0 = (long)floor(t) - (long)(nt / 2U) + 1;
	fr = t - floor(t);
	for (unsigned int k = 0; k < nt; k++) {
		double tau = ((double)k - (double)(nt / 2U) + 1.0 - fr) / sps;

		w[k] = fabs(tau) > 1.5 ? 0.0 : exp(-0.5 * tau * tau / (sigma * sigma));
		sum += w[k];
	}
	for (unsigned int k = 0; k < nt; k++) {
		w[k] /= sum;
		if (flags & FL_QTAP) {
			w[k] = floor(w[k] * 32768.0 + 0.5) / 32768.0;
		}
		ai += w[k] * xi[n0 + (long)k];
		aq += w[k] * xq[n0 + (long)k];
	}
	if (flags & FL_YLIM) {
		double pk = fmax(fabs(ai), fabs(aq));

		if (pk > 16383.0) {
			ai *= 16383.0 / pk;
			aq *= 16383.0 / pk;
		}
	}
	*yi = ai;
	*yq = aq;
}

/* BER of the one symbol detector of the float filter, instants at bit boundary + delta symbols. */
static double fl_ber(const struct scen *s, double bt, double delta, unsigned int flags,
		     unsigned int nbits, double *mean, double *sdev)
{
	double sps = s->fs / s->rb;
	unsigned int errs = 0, cnt = 0;
	double m1 = 0, v1 = 0, m0 = 0, v0 = 0;
	unsigned int n1 = 0, n0c = 0;
	double pi_ = 0, pq = 0, pm = 0;

	for (unsigned int k = 8; k < nbits; k++) {
		double yi, yq, di, dq, mag;

		if (k == 8) {
			fl_filt(s, bt, (double)lead_n + (1.0 + (double)k + delta) * sps, flags, &pi_, &pq);
		}
		fl_filt(s, bt, (double)lead_n + (2.0 + (double)k + delta) * sps, flags, &yi, &yq);
		di = yi * pi_ + yq * pq;
		dq = yq * pi_ - yi * pq;
		mag = sqrt(di * di + dq * dq);
		pm += mag;
		if ((dq > 0.0) != (txbits[k] != 0U)) {
			errs++;
		}
		if (txbits[k] != 0U) {
			m1 += dq; v1 += dq * dq; n1++;
		} else {
			m0 += dq; v0 += dq * dq; n0c++;
		}
		cnt++;
		pi_ = yi;
		pq = yq;
	}
	if (mean != NULL) {
		pm /= (double)cnt;
		*mean = (m1 / n1 - m0 / n0c) / 2.0 / pm;
		*sdev = sqrt((v1 / n1 - (m1 / n1) * (m1 / n1) + v0 / n0c - (m0 / n0c) * (m0 / n0c)) / 2.0) / pm;
	}
	return (double)errs / (double)cnt;
}

static double fl_ebn0(double rb, double bt, double delta, unsigned int flags)
{
	double db[20], ber[20];
	unsigned int n = 0;

	for (double e = 6.0; e <= 15.01; e += 0.5, n++) {
		struct scen s = {.rb = rb, .fs = 4e6, .h = 0.5, .bt = 0.5, .ebn0_db = e,
				 .ndata = NSW - NPRE};
		unsigned int nbits = make_bits(s.ndata);

		render(&s, nbits);
		db[n] = e;
		ber[n] = fl_ber(&s, bt, delta, flags, nbits, NULL, NULL);
	}
	return ebn0_at(db, ber, n);
}

ZTEST(gfsk_d2, test_ideal)
{
	static const double rbs[] = {1.3e6, 0.26e6};
	static const double dels[] = {-0.25, -0.15, -0.08, 0.0, 0.08, 0.15, 0.25};

	for (unsigned int r = 0; r < ARRAY_LEN(rbs); r++) {
		for (double bt = 0.5; bt < 0.81; bt += 0.1) {
			printk("ideal rb %d bt %d/100 delta (sym) -.25 -.15 -.08 0 .08 .15 .25:",
			       (int)(rbs[r] / 1e3), (int)lrint(bt * 100));
			for (unsigned int d = 0; d < ARRAY_LEN(dels); d++) {
				printk(" %d", (int)lrint(fl_ebn0(rbs[r], bt, dels[d], 0) * 100));
			}
			printk("\n");
		}
	}
}

/* The statistics of one run of d2 with the truth known: instant offsets and soft values. */
struct inst_stat {
	double so, so2, mu[2], sq[2];
	unsigned int cnt, nn[2];
};

static void inst_note(struct inst_stat *st, double rel, int bit, double soft)
{
	double off = rel - floor(rel + 0.5);
	unsigned int pol = txbits[bit];

	st->so += off;
	st->so2 += off * off;
	st->cnt++;
	st->mu[pol] += soft;
	st->sq[pol] += soft * soft;
	st->nn[pol]++;
}

static void inst_run(const struct scen *s, unsigned int nbits, struct inst_stat *st)
{
	struct gfsk_d2_cfg cfg = cfg_of(s, GFSK_D2_DET_SYMBOL);
	double sps = s->fs / s->rb;
	unsigned int got = 0;

	zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
	for (size_t at = 0; at < total_n; at++) {
		double rel;
		int bit;

		if (at == lead_n) {
			gfsk_d2_acquire(&d2);
		}
		if (gfsk_d2_push(&d2, &xi[at], &xq[at], 1, syms + got, 1) == 0U) {
			continue;
		}
		rel = ((double)(d2.last_pos >> 20) / 4096.0 - (double)lead_n) / sps;
		bit = (int)lrint(rel) - 2;
		if (got >= 300U && bit >= 0 && (unsigned int)bit < nbits) {
			inst_note(st, rel, bit, syms[got].soft / 512.0);
		}
		got++;
	}
}

/* d2 symbol instants against the truth (burst start + (1 + k) symbols), and the soft value statistics. */
ZTEST(gfsk_d2, test_instants)
{
	static const double ebs[] = {13.0, 40.0};

	for (unsigned int c = 0; c < 4U; c++) {
		struct scen s = {.rb = c < 2U ? 1.3e6 : 0.26e6, .fs = 4e6, .h = 0.5, .bt = 0.5,
				 .ebn0_db = ebs[c & 1U], .ndata = 20000};
		struct inst_stat st = {0};
		unsigned int nbits = make_bits(s.ndata);
		double fm, m1, m0;

		render(&s, nbits);
		inst_run(&s, nbits, &st);
		fm = st.so / st.cnt;
		m1 = st.mu[1] / st.nn[1];
		m0 = st.mu[0] / st.nn[0];
		printk("instants rb %d eb %d: offset mean %d/1000 sigma %d/1000 symbol; soft mean %d / %d, sigma %d / %d (x1/1000, bit 1 / bit 0)\n",
		       (int)(s.rb / 1e3), (int)s.ebn0_db, (int)lrint(fm * 1000),
		       (int)lrint(sqrt(st.so2 / st.cnt - fm * fm) * 1000), (int)lrint(m1 * 1000),
		       (int)lrint(m0 * 1000), (int)lrint(sqrt(st.sq[1] / st.nn[1] - m1 * m1) * 1000),
		       (int)lrint(sqrt(st.sq[0] / st.nn[0] - m0 * m0) * 1000));
	}
}

/* Float receiver at the known instants with soft statistics: the reference of test_instants. */
ZTEST(gfsk_d2, test_ideal_soft)
{
	static const double ebs[] = {13.0, 40.0};

	for (unsigned int c = 0; c < 4U; c++) {
		struct scen s = {.rb = c < 2U ? 1.3e6 : 0.26e6, .fs = 4e6, .h = 0.5, .bt = 0.5,
				 .ebn0_db = ebs[c & 1U], .ndata = 20000};
		unsigned int nbits = make_bits(s.ndata);
		double m, sd;

		render(&s, nbits);
		(void)fl_ber(&s, 0.7, 0.0, 0, nbits, &m, &sd);
		printk("float ideal rb %d eb %d: soft mean %d sigma %d (x1/1000)\n", (int)(s.rb / 1e3),
		       (int)s.ebn0_db, (int)lrint(m * 1000), (int)lrint(sd * 1000));
	}
}

/* Ablation: Eb/N0 at BER 1e-3, centi dB, from the float receiver at the true instants towards d2. */
ZTEST(gfsk_d2, test_ablation)
{
	for (unsigned int r = 0; r < 2U; r++) {
		double rb = r == 0U ? 1.3e6 : 0.26e6;

		printk("ablation rb %d (centi dB at 1e-3):\n", (int)(rb / 1e3));
		printk("  float, true instants, rx BT 0.7: %d\n", (int)lrint(fl_ebn0(rb, 0.7, 0.0, 0) * 100));
		printk("  + Q15 taps: %d\n", (int)lrint(fl_ebn0(rb, 0.7, 0.0, FL_QTAP) * 100));
		printk("  + row positions: %d\n", (int)lrint(fl_ebn0(rb, 0.7, 0.0, FL_QTAP | FL_QPOS) * 100));
		printk("  + Y limit: %d\n", (int)lrint(fl_ebn0(rb, 0.7, 0.0, FL_QTAP | FL_QPOS | FL_YLIM) * 100));
		printk("  float, rx BT 0.5: %d, 0.6: %d\n", (int)lrint(fl_ebn0(rb, 0.5, 0.0, 0) * 100),
		       (int)lrint(fl_ebn0(rb, 0.6, 0.0, 0) * 100));
		printk("  d2 rx BT 0.7 exact CFO: %d, estimated CFO: %d\n", d2_loss_centi_db(rb, 0.0, 0, true),
		       d2_loss_centi_db(rb, 0.0, 0, false));
		printk("  d2 rx BT 0.5 exact CFO: %d, 0.6: %d\n", d2_loss_centi_db(rb, 0.0, 128, true),
		       d2_loss_centi_db(rb, 0.0, 154, true));
	}
}

#endif /* CONFIG_GFSK_D2_SWEEP */

/* A burst found by the power trigger comes out the same whatever the chunking: the idle midpoints are
 * skipped, and the push ends at any phase of the symbol (between the midpoint and the edge too). */
ZTEST(gfsk_d2, test_trigger_chunk_split)
{
	static const size_t chunks[] = {1, 2, 3, 5, 7, 64, 65, 333};
	struct scen s = {.rb = 1.3e6, .fs = 4e6, .h = 0.5, .bt = 0.5, .cfo = 60e3, .ppm = 30.0,
			 .ebn0_db = 14.0, .ndata = NDATA, .lead_extra = 300U};
	struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);
	size_t ref;

	render(&s, make_bits(s.ndata));
	cfg.trig_db = 5;
	ref = run_d2(&cfg, total_n, false, syms);
	zassert_true(ref > 100U, "symbols %zu", ref);
	for (unsigned int c = 0; c < ARRAY_LEN(chunks); c++) {
		size_t got = run_d2(&cfg, chunks[c], false, syms2);

		zassert_equal(got, ref, "chunk %zu: %zu symbols, whole %zu", chunks[c], got, ref);
		zassert_mem_equal(syms, syms2, ref * sizeof(syms[0]), "chunk %zu", chunks[c]);
	}
}

/* gfsk_d2_acquire() on a trigger instance that is still idle (its midpoint skipped) is the call on one
 * that never skips: the symbols from there on are the same. The lead is silent (no noise), so the timing
 * loop of the instance that tracks all along (trig_db 0) has nothing to follow before the call. */
#define CMP_SYMS 150U

ZTEST(gfsk_d2, test_acquire_from_idle)
{
	struct scen s = {.rb = 1.3e6, .fs = 4e6, .h = 0.5, .bt = 0.5, .cfo = 0.0, .ebn0_db = 300.0,
			 .ndata = NDATA, .lead_extra = 300U};
	struct gfsk_d2_cfg cfg = cfg_of(&s, GFSK_D2_DET_SYMBOL);

	render(&s, make_bits(s.ndata));
	for (size_t off = 0; off < 12U; off++) {
		size_t at = lead_n - 12U + off, n_idle, n_track, n_idle0, n_track0;
		struct gfsk_d2_cfg idle_cfg = cfg;

		idle_cfg.trig_db = 5; /* the burst begins just after the call: the trigger is not due */
		zassert_equal(gfsk_d2_init(&d2, &idle_cfg), 0);
		n_idle0 = gfsk_d2_push(&d2, xi, xq, at, syms, MAXBITS);
		gfsk_d2_acquire(&d2);
		n_idle = n_idle0 + gfsk_d2_push(&d2, &xi[at], &xq[at], total_n - at, syms + n_idle0, MAXBITS - n_idle0);

		zassert_equal(gfsk_d2_init(&d2, &cfg), 0);
		n_track0 = gfsk_d2_push(&d2, xi, xq, at, syms2, MAXBITS);
		gfsk_d2_acquire(&d2);
		n_track = n_track0 + gfsk_d2_push(&d2, &xi[at], &xq[at], total_n - at, syms2 + n_track0,
						  MAXBITS - n_track0);
		/* the idle one ends the burst by itself, the other never: only the burst's symbols are compared */
		zassert_true(n_idle - n_idle0 > CMP_SYMS && n_track - n_track0 > CMP_SYMS, "offset %zu: %zu, %zu symbols", off,
			     n_idle - n_idle0, n_track - n_track0);
		for (size_t k = 0; k < CMP_SYMS; k++) {
			const struct gfsk_d2_sym *a = &syms[n_idle0 + k], *b = &syms2[n_track0 + k];

			zassert_true(a->t == b->t && a->soft == b->soft && a->bit == b->bit && a->flags == b->flags,
				     "offset %zu symbol %zu: t %u/%u soft %d/%d bit %u/%u flags %u/%u", off, k, a->t, b->t,
				     a->soft, b->soft, a->bit, b->bit, a->flags, b->flags);
		}
	}
}
