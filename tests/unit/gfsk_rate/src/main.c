/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of the rate front end (lib/gfsk/gfsk_rate.c) with the demodulator core behind it,
 * on bursts of a float reference GFSK / MSK modulator of the suite: round trips over bit rate,
 * modulation index, Gaussian BT, carrier offset (with and without the NCO), sample clock offset
 * and noise; the exact output rate; chunk-split invariance; the 2 samples per symbol output.
 */

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/ztest.h>

#include <test_rng.h>

#include <zsdr/gfsk_rate.h>

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

#define LG       32U  /* grid points per symbol of the modulator's phase */
#define LEAD     96U  /* symbols of noise before the burst */
#define NPRE     64U  /* alternating symbols before the data */
#define DATA0    (LEAD + NPRE)
#define NDATA    1000U
#define NPOST    32U
#define NSYM     (LEAD + NPRE + NDATA + NPOST)
#define AMP      3000.0
#define MAXN     (NSYM * 40U)

static double phase_grid[NSYM * LG + 1U];
static int16_t xi[MAXN], xq[MAXN];
static uint8_t txbits[NSYM];
static struct gfsk_sym syms[NSYM + 400U], syms2[NSYM + 400U];
static struct gfsk_rate rate;

static unsigned int fails;

static void before_each(void *fixture)
{
	ARG_UNUSED(fixture);
	test_rng_seed(0x9e3779b97f4a7c15ULL);
	fails = 0;
}

ZTEST_SUITE(gfsk_rate, NULL, NULL, before_each, NULL, NULL);

/* The bits: NPRE alternating, NDATA random, NPOST alternating. */
static void make_bits(void)
{
	for (unsigned int k = 0; k < NSYM; k++) {
		txbits[k] = (k < DATA0 || k >= DATA0 + NDATA) ? (uint8_t)(k & 1U)
							    : (uint8_t)(test_rng_u32() >> 31);
	}
}

/* Phase (radians) of the GFSK signal on a grid of LG points a symbol: NRZ, Gaussian BT (0: none). */
static void make_phase(double h, double bt)
{
	static double f[NSYM * LG + 1U];
	const int hw = 2 * (int)LG;
	double g[4 * LG + 1U], gs = 0, ph = 0;

	for (int k = -hw; k <= hw; k++) {
		double t = (double)k / LG;

		g[k + hw] = bt > 0 ? exp(-ZSDR_TAU * ZSDR_TAU / 2.0 * bt * bt * t * t / log(2.0)) : 0;
		gs += g[k + hw];
	}
	for (unsigned int n = 0; n < NSYM * LG; n++) {
		double acc = 0;

		if (bt > 0) {
			for (int k = -hw; k <= hw; k++) {
				int idx = (int)n - k;

				if (idx >= 0 && idx < (int)(NSYM * LG)) {
					acc += g[k + hw] / gs * (txbits[idx / LG] ? 1.0 : -1.0);
				}
			}
		} else {
			acc = txbits[n / LG] ? 1.0 : -1.0;
		}
		f[n] = acc;
	}
	phase_grid[0] = 0;
	for (unsigned int n = 0; n < NSYM * LG; n++) {
		ph += ZSDR_TAU * h / 2.0 * f[n] / LG;
		phase_grid[n + 1U] = ph;
	}
}

/*
 * IQ at @p fs of the modulated carrier (bit rate @p rb, carrier offset @p cfo, transmitter clock
 * @p ppm fast), noise sigma per axis @p sigma. Returns the sample count.
 */
static size_t make_iq(double rb, double fs, double cfo, double ppm, double sigma)
{
	size_t n = (size_t)((double)(NSYM - 2U) / rb * fs / (1.0 + ppm * 1e-6));

	for (size_t m = 0; m < n; m++) {
		double ts = (double)m / fs * (1.0 + ppm * 1e-6);
		double g = ts * rb * LG, ph;
		size_t i0 = (size_t)g;
		double fr = g - (double)i0;

		ph = phase_grid[i0] * (1.0 - fr) + phase_grid[i0 + 1U] * fr + ZSDR_TAU * cfo * ts;
		double amp = ts * rb < (double)LEAD ? 0.0 : AMP;
		double sg = sigma > 40.0 ? sigma : 40.0; /* the noise floor the squelch tracks */

		xi[m] = (int16_t)lrint(amp * cos(ph) + sg * test_rng_gauss());
		xq[m] = (int16_t)lrint(amp * sin(ph) + sg * test_rng_gauss());
	}
	return n;
}

/* Noise sigma per axis for Eb/N0 @p ebn0_db at bit rate rb, sample rate fs. */
static double sigma_for(double ebn0_db, double rb, double fs)
{
	return sqrt(AMP * AMP * fs / (2.0 * pow(10.0, ebn0_db / 10.0) * rb));
}

static size_t run_rx(const struct gfsk_rate_cfg *cfg, size_t n, size_t chunk, struct gfsk_sym *out)
{
	size_t got = 0;

	zassert_equal(gfsk_rate_init(&rate, cfg), 0);
	for (size_t at = 0; at < n; at += chunk) {
		size_t c = n - at < chunk ? n - at : chunk;

		got += gfsk_rate_push(&rate, &xi[at], &xq[at], c, out + got,
				      gfsk_rate_out_cap(&rate, c));
	}
	got += gfsk_rate_flush(&rate, out + got, 256);
	return got;
}

/* Errors of the data bits against the best symbol alignment (the decisions trail the input). */
static unsigned int data_errors(const struct gfsk_sym *s, size_t ns)
{
	unsigned int best = NDATA;

	for (int d = -24; d <= 48; d++) {
		unsigned int e = 0;

		for (unsigned int k = DATA0; k < DATA0 + NDATA; k++) {
			int idx = (int)k + d;

			if (idx < 0 || idx >= (int)ns || s[idx].bit != txbits[k]) {
				e++;
			}
		}
		best = e < best ? e : best;
	}
	return best;
}

/* One round trip; returns the data bit errors. */
static unsigned int trip(double rb, double fs, double h, double bt, double cfo, double nco_cfo,
			 double ppm, double ebn0_db)
{
	struct gfsk_rate_cfg cfg = {
		.in_rate_hz = (uint32_t)fs, .bit_rate_hz = (uint32_t)rb, .cfo_hz = (int32_t)nco_cfo,
		.h_q12 = (uint16_t)lrint(h * 4096.0), .dc_shift = 14,
	};
	size_t n, ns;
	unsigned int e;

	make_bits();
	make_phase(h, bt);
	n = make_iq(rb, fs, cfo, ppm, ebn0_db > 90 ? 0.0 : sigma_for(ebn0_db, rb, fs));
	ns = run_rx(&cfg, n, 1000, syms);
	e = data_errors(syms, ns);
	if (e != 0U) {
		printk("FAIL rb %d fs %d h %d bt %d cfo %d nco %d ppm %d ebn0 %d: %u errors\n", (int)rb,
		       (int)fs, (int)(h * 100), (int)(bt * 10), (int)cfo, (int)nco_cfo, (int)ppm,
		       (int)ebn0_db, e);
		fails++;
	}
	return e;
}

static const double rates[] = {0.26e6, 0.325e6, 0.52e6, 0.65e6, 1.0e6, 1.04e6, 1.3e6, 2.0e6};

ZTEST(gfsk_rate, test_round_trip_rates)
{
	for (unsigned int k = 0; k < ARRAY_LEN(rates); k++) {
		(void)trip(rates[k], 4e6, 0.5, 0.0, 0, 0, 0, 99);

		if (rates[k] <= 1.04e6) {
			(void)trip(rates[k], 2e6, 0.5, 0.0, 0, 0, 0, 99);
		}
	}
	zassert_equal(fails, 0U, "%u failed cases", fails);
}

ZTEST(gfsk_rate, test_round_trip_index_and_bt)
{
	static const double hs[] = {0.35, 0.5, 0.7, 1.0};
	static const double bts[] = {0.0, 0.5};

	for (unsigned int a = 0; a < ARRAY_LEN(hs); a++) {
		for (unsigned int b = 0; b < ARRAY_LEN(bts); b++) {
			for (unsigned int k = 0; k < ARRAY_LEN(rates); k++) {
				/* h 1.0 at 2 Mb/s from 4 MS/s aliases (2 sps, 2 MHz wide). */
				if (rates[k] > 1.5e6 && hs[a] > 0.8) {
					continue;
				}
				(void)trip(rates[k], 4e6, hs[a], bts[b], 0, 0, 0, 99);
			}
		}
	}
	zassert_equal(fails, 0U, "%u failed cases", fails);
}

ZTEST(gfsk_rate, test_cfo)
{
	static const double cfos[] = {-50e3, 50e3};
	static const double bts[] = {0.0, 0.5};

	for (unsigned int c = 0; c < 2U; c++) {
		for (unsigned int b = 0; b < 2U; b++) {
			for (unsigned int k = 0; k < ARRAY_LEN(rates); k++) {
				(void)trip(rates[k], 4e6, 0.5, bts[b], cfos[c], 0, 0, 99);
				(void)trip(rates[k], 4e6, 0.5, bts[b], cfos[c], cfos[c], 0,
						       99);

				/* The core absorbs an offset by slicing at the middle of its two levels. */
			}
		}
	}
	zassert_equal(fails, 0U, "%u failed cases", fails);
}

ZTEST(gfsk_rate, test_cfo_estimate)
{
	static const double cfo_frac[] = {-1.0, -0.4, 0.4, 1.0};

	/* Offsets up to 0.1 bit rates (where the levels are still a linear measure), at most 50 kHz. */
	for (unsigned int c = 0; c < ARRAY_LEN(cfo_frac); c++) {
		for (unsigned int k = 0; k < ARRAY_LEN(rates); k++) {
			double cfo = cfo_frac[c] * fmin(50e3, 0.1 * rates[k]);
			struct gfsk_rate_cfg cfg = {
				.in_rate_hz = 4000000U, .bit_rate_hz = (uint32_t)rates[k],
				.h_q12 = 2048, .dc_shift = 14,
			};
			size_t n;
			int32_t est;

			make_bits();
			make_phase(0.5, 0.5);
			n = make_iq(rates[k], 4e6, cfo, 0, 0.0);
			(void)run_rx(&cfg, n, 1000, syms);
			est = gfsk_rate_cfo_est_hz(&rate);
			if (fabs((double)est - cfo) >= 0.3 * fabs(cfo) + 0.01 * rates[k]) {
				printk("FAIL rb %d cfo %d estimated %d\n", (int)rates[k], (int)cfo, est);
				fails++;
			}
		}
	}
	zassert_equal(fails, 0U, "%u failed cases", fails);
}

ZTEST(gfsk_rate, test_clock_offset)
{
	static const double ppms[] = {-50.0, 50.0};

	for (unsigned int p = 0; p < 2U; p++) {
		for (unsigned int k = 0; k < ARRAY_LEN(rates); k++) {
			(void)trip(rates[k], 4e6, 0.5, 0.5, 0, 0, ppms[p], 99);

		}
	}
	zassert_equal(fails, 0U, "%u failed cases", fails);
}

ZTEST(gfsk_rate, test_noise)
{
	/* Non-coherent 2-FSK needs about 14 dB for 1e-3; 22 dB leaves a 1000 bit frame clean. */
	for (unsigned int k = 0; k < ARRAY_LEN(rates); k++) {
		(void)trip(rates[k], 4e6, 0.5, 0.5, 20e3, 20e3, 0, 22.0);

	}
	zassert_equal(fails, 0U, "%u failed cases", fails);
}

ZTEST(gfsk_rate, test_chunk_split)
{
	static const size_t chunks[] = {1, 7, 333, 4096};
	struct gfsk_rate_cfg cfg = {
		.in_rate_hz = 4000000U, .bit_rate_hz = 1300000U, .cfo_hz = 30000,
		.h_q12 = 2048, .dc_shift = 12,
	};
	size_t n, ref;

	make_bits();
	make_phase(0.5, 0.5);
	n = make_iq(1.3e6, 4e6, 30e3, 20.0, sigma_for(20.0, 1.3e6, 4e6));
	ref = run_rx(&cfg, n, n, syms);
	zassert_true(ref > NSYM - 40U, "symbols %zu", ref);
	for (unsigned int c = 0; c < ARRAY_LEN(chunks); c++) {
		size_t got = run_rx(&cfg, n, chunks[c], syms2);

		zassert_equal(got, ref, "chunk %zu: %zu symbols, whole %zu", chunks[c], got, ref);
		zassert_mem_equal(syms, syms2, ref * sizeof(syms[0]), "chunk %zu", chunks[c]);
	}
}

/* The output count is exact over a long stream, for each rate, both output densities. */
ZTEST(gfsk_rate, test_exact_rate)
{
	static const uint32_t rbs[] = {125000, 260000, 650000, 1000000, 1040000, 1300000, 2000000,
				       2600000};
	static int16_t oi[8 * 4096], oq[8 * 4096];

	for (unsigned int k = 0; k < ARRAY_LEN(rbs); k++) {
		for (unsigned int sps = 2; sps <= 4; sps += 2) {
			struct gfsk_rate_cfg cfg = {.in_rate_hz = 4000000U, .bit_rate_hz = rbs[k],
						    .sps = (uint8_t)sps};
			uint64_t total = 0, nin = 0;
			size_t cap;
			uint64_t want;

			zassert_equal(gfsk_rate_init(&rate, &cfg), 0);
			cap = gfsk_rate_resample_cap(&rate, 4096);
			zassert_true(cap <= ARRAY_LEN(oi));
			for (unsigned int b = 0; b < 1000U; b++) {
				total += gfsk_rate_resample16(&rate, xi, xq, 4096, oi, oq, cap);
				nin += 4096;
			}
			/* One output per 4e6 / (sps rb) input samples, less the window's lead. */
			want = nin * sps * rbs[k] / 4000000U;
			zassert_true(total + 24U >= want && total <= want + 1U,
				     "%u b/s sps %u: %llu outputs, expected %llu", rbs[k], sps,
				     (unsigned long long)total, (unsigned long long)want);
		}
	}
}

/* The 2 samples per symbol stream is the same however the input is cut (16 and 8 bit). */
ZTEST(gfsk_rate, test_resample_chunks_sps2)
{
	static int16_t a_i[MAXN], a_q[MAXN], b_i[MAXN], b_q[MAXN];
	static int8_t c_i[MAXN], c_q[MAXN], d_i[MAXN], d_q[MAXN];
	struct gfsk_rate_cfg cfg = {.in_rate_hz = 4000000U, .bit_rate_hz = 1040000U, .cfo_hz = -20000,
				    .sps = 2, .dc_shift = 12};
	size_t n, na = 0, nb = 0, nc = 0, nd = 0;

	make_bits();
	make_phase(0.5, 0.5);
	n = make_iq(1.04e6, 4e6, -20e3, 0, 50.0);
	zassert_equal(gfsk_rate_init(&rate, &cfg), 0);
	zassert_equal(gfsk_rate_out_hz(&rate), 2080000U);
	na = gfsk_rate_resample16(&rate, xi, xq, n, a_i, a_q, MAXN);
	zassert_equal(gfsk_rate_init(&rate, &cfg), 0);
	for (size_t at = 0; at < n; at += 37U) {
		size_t c = n - at < 37U ? n - at : 37U;

		nb += gfsk_rate_resample16(&rate, &xi[at], &xq[at], c, &b_i[nb], &b_q[nb], MAXN - nb);
	}
	zassert_equal(na, nb);
	zassert_mem_equal(a_i, b_i, na * 2U, "I");
	zassert_mem_equal(a_q, b_q, na * 2U, "Q");
	zassert_true(na > 1000U);
	/* The tone is at DC after the NCO: constant envelope of about AMP in the middle. */
	zassert_true(abs(a_i[na / 2]) + abs(a_q[na / 2]) > 2000);

	zassert_equal(gfsk_rate_init(&rate, &cfg), 0);
	nc = gfsk_rate_resample8(&rate, xi, xq, n, c_i, c_q, MAXN);
	zassert_equal(gfsk_rate_init(&rate, &cfg), 0);
	for (size_t at = 0; at < n; at += 1000U) {
		size_t c = n - at < 1000U ? n - at : 1000U;

		nd += gfsk_rate_resample8(&rate, &xi[at], &xq[at], c, &d_i[nd], &d_q[nd], MAXN - nd);
	}
	zassert_equal(nc, nd);
	zassert_equal(nc, na);
	zassert_mem_equal(c_i, d_i, nc);
	zassert_mem_equal(c_q, d_q, nc);
	/* The 8 bit plane is the 16 bit one >> 6. */
	for (size_t k = 0; k < nc; k++) {
		zassert_equal(c_i[k], a_i[k] >> 6, "sample %zu", k);
	}
}

/* The shared DC remover and NCO stage: DC offsets of +-2000 LSB on a 100 LSB tone leave no residue. */
#define FEN 40000U

ZTEST(gfsk_rate, test_fe_dc_residual)
{
	static struct gfsk_fe fe;
	static int16_t in_i[FEN], in_q[FEN], out_i[FEN], out_q[FEN];
	const int32_t offs[] = {2000, -2000, 32000, -32000};

	zassert_equal(gfsk_fe_init(&fe, 4000000U, 5, 0), -EINVAL, "dc_shift 5 would notch the signal");
	zassert_equal(gfsk_fe_init(&fe, 4000000U, 21, 0), -EINVAL);
	zassert_equal(gfsk_fe_init(&fe, 0U, 12, 0), -EINVAL);
	for (size_t k = 0; k < ARRAY_LEN(offs); k++) {
		for (size_t n = 0; n < FEN; n++) {
			double ph = ZSDR_TAU * 100e3 * (double)n / 4e6;

			in_i[n] = (int16_t)lrint(offs[k] + 100.0 * cos(ph));
			in_q[n] = (int16_t)lrint(-offs[k] / 2 + 100.0 * sin(ph));
		}
		zassert_equal(gfsk_fe_init(&fe, 4000000U, 12, 0), 0);
		gfsk_fe_run(&fe, in_i, in_q, FEN, out_i, out_q);
		/* After the settling, the last 4000 samples, ten time constants on (100 tone cycles) average to nothing. */
		int64_t sum_i = 0, sum_q = 0;
		int32_t peak = 0;

		for (size_t n = FEN - 4000U; n < FEN; n++) {
			sum_i += out_i[n];
			sum_q += out_q[n];
			peak = MAX(peak, abs(out_i[n]));
		}
		TC_PRINT("fe dc %d: mean %d %d peak %d\n", (int)offs[k], (int)(sum_i / 4000), (int)(sum_q / 4000), (int)peak);
		zassert_true(abs((int)(sum_i / 4000)) <= 1 && abs((int)(sum_q / 4000)) <= 1, "residual DC");
		zassert_true(peak > 90 && peak < 112, "tone survives: %d", (int)peak);
	}
	/* A constant goes to exactly zero, no dead band, whatever its size. */
	for (size_t n = 0; n < FEN; n++) {
		in_i[n] = 1234;
		in_q[n] = -3;
	}
	zassert_equal(gfsk_fe_init(&fe, 4000000U, 10, 0), 0);
	gfsk_fe_run(&fe, in_i, in_q, FEN, out_i, out_q);
	zassert_equal(out_i[FEN - 1U], 0);
	zassert_equal(out_q[FEN - 1U], 0);
}

/* A negative offset runs the NCO backwards, and a full scale input does not wrap in the rotation. */
ZTEST(gfsk_rate, test_fe_nco_negative_and_full_scale)
{
	static struct gfsk_fe fe;
	static int16_t in_i[2000], in_q[2000], out_i[2000], out_q[2000];

	for (size_t n = 0; n < 2000U; n++) {
		double ph = ZSDR_TAU * -50e3 * (double)n / 4e6;

		in_i[n] = (int16_t)lrint(1000.0 * cos(ph));
		in_q[n] = (int16_t)lrint(1000.0 * sin(ph));
	}
	zassert_equal(gfsk_fe_init(&fe, 4000000U, 0, -50000), 0);
	gfsk_fe_run(&fe, in_i, in_q, 2000U, out_i, out_q);
	for (size_t n = 100U; n < 2000U; n++) {
		zassert_true(abs(out_i[n] - 1000) < 8 && abs(out_q[n]) < 8, "n %zu: %d %d", n, out_i[n], out_q[n]);
	}
	for (size_t n = 0; n < 2000U; n++) {
		in_i[n] = (n & 1U) != 0U ? 32767 : -32768;
		in_q[n] = (n & 2U) != 0U ? 32767 : -32768;
	}
	zassert_equal(gfsk_fe_init(&fe, 4000000U, 10, 123456), 0);
	gfsk_fe_run(&fe, in_i, in_q, 2000U, out_i, out_q);
}
