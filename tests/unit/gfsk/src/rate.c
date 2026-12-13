/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of the rate front end (lib/gfsk/gfsk_rate.c) with the demodulator core behind it,
 * on bursts of the product modulator (gfsk_modx.c): round trips over bit rate,
 * modulation index, Gaussian BT, carrier offset (with and without the NCO), sample clock offset
 * and noise; the exact output rate; chunk-split invariance; the 2 samples per symbol output.
 */

#include <math.h>
#include <stdint.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/ztest.h>

#include <test_rng.h>

#include <zsdr/gfsk_modx.h>
#include <zsdr/gfsk_rate.h>
#include <zsdr/gfsk_sync.h>

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

#define LEAD     96U  /* symbols of noise before the burst */
#define NPRE     64U  /* alternating symbols before the data */
#define DATA0    (LEAD + NPRE)
#define NDATA    1000U
#define NPOST    32U
#define NSYM     (LEAD + NPRE + NDATA + NPOST)
#define AMP      3000.0
#define MAXN     (NSYM * 40U)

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

/* The shape of the next burst: modulation index and Gaussian BT (0: none), for make_iq(). */
static double shape_h, shape_bt;

static void make_phase(double h, double bt)
{
	shape_h = h;
	shape_bt = bt;
}

static uint8_t payload[(NSYM + 7U) / 8U];
static struct zsdr_iq16 frame[MAXN];

/*
 * IQ at @p fs of the modulated carrier (the modulator of the product, gfsk_modx.c: bit rate @p rb,
 * carrier offset @p cfo, transmitter clock @p ppm fast), noise sigma per axis @p sigma, silent
 * (noise only) for the first LEAD symbols. Bit k starts k symbols past the burst's origin (the
 * modulator's own one symbol of lead is skipped). Returns the sample count.
 */
static size_t make_iq(double rb, double fs, double cfo, double ppm, double sigma)
{
	size_t n = (size_t)((double)(NSYM - 2U) / rb * fs / (1.0 + ppm * 1e-6));
	double fs_tx = fs / (1.0 + ppm * 1e-6);
	/* The modulator wants at least 2 samples per symbol: render at ov times the rate and pick (as
	 * point sampling of the phase would) when the capture rate is lower, like 2.6 Mb/s from 4 MS/s. */
	unsigned int ov = fs_tx < 2.0 * rb + 1.0 ? 2U : 1U;
	struct gfsk_modx_cfg mcfg = {
		.bit_rate_hz = (uint32_t)rb, .sample_rate_hz = (uint32_t)lrint(fs_tx * (double)ov),
		.h = (float)shape_h, .bt = (float)shape_bt, .if_hz = (int32_t)lrint(cfo),
		.amp = (int16_t)AMP, .nbits = NSYM,
	};
	struct gfsk_modx mod;
	size_t nfr, off;
	double sg = sigma > 40.0 ? sigma : 40.0; /* the noise floor the squelch tracks */

	off = (size_t)lrint(fs_tx * (double)ov / rb);
	memset(payload, 0, sizeof(payload));
	for (unsigned int k = 0; k < NSYM; k++) {
		payload[k / 8U] |= (uint8_t)(txbits[k] << (7U - (k & 7U)));
	}
	zassert_true(gfsk_modx_init(&mod, &mcfg, payload, sizeof(payload)) > 0, "modx init");
	nfr = gfsk_modx_render(&mod, frame, MAXN);
	zassert_true(n * ov + off <= nfr, "frame %zu < %zu", nfr, n * ov + off);
	for (size_t m = 0; m < n; m++) {
		bool on = (double)m / fs * rb * (1.0 + ppm * 1e-6) >= (double)LEAD;

		xi[m] = (int16_t)lrint((on ? frame[m * ov + off].i : 0) + sg * test_rng_gauss());
		xq[m] = (int16_t)lrint((on ? frame[m * ov + off].q : 0) + sg * test_rng_gauss());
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

/*
 * Errors of the data bits. A symbol's time stamp t counts output samples (4 per symbol) and sits at the
 * middle of its bit, 4 k + 2 for bit k: the known group delay is nil, so the alignment is exact.
 */
static unsigned int data_errors(const struct gfsk_sym *s, size_t ns)
{
	static int8_t rx[NSYM + 8U];
	unsigned int best = 0;

	memset(rx, -1, sizeof(rx));
	for (size_t j = 0; j < ns; j++) {
		size_t slot = (size_t)(s[j].t / 4U);

		if (slot < NSYM) {
			rx[slot] = (int8_t)s[j].bit;
		}
	}
	/* Bit k at slot k exactly: the chain's delay is nil by design, a shift would be a bug. */
	for (unsigned int k = DATA0; k < DATA0 + NDATA; k++) {
		best += rx[k] != (int8_t)txbits[k] ? 1U : 0U;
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
	static const double bts[] = {0.0, 0.5, 1.0};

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
	static const double bts[] = {0.0, 0.5, 1.0};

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

/* CFO estimate over the alternating preamble of a burst at @p rb with index @p h, error in Hz. */
static double cfo_estimate_error(double rb, double h, double bt, double cfo, double fs)
{
	struct gfsk_rate_cfg cfg = {
		.in_rate_hz = (uint32_t)fs, .bit_rate_hz = (uint32_t)rb, .h_q12 = (uint16_t)lrint(h * 4096.0),
		.dc_shift = 14,
	};
	size_t lead = (size_t)((double)(LEAD + 8U) / rb * fs), pre = (size_t)((double)(LEAD + NPRE - 8U) / rb * fs);
	size_t n;

	make_bits();
	make_phase(h, bt);
	n = make_iq(rb, fs, cfo, 0, 0.0);
	zassert_true(pre < n);
	zassert_equal(gfsk_rate_init(&rate, &cfg), 0);
	zassert_equal(gfsk_rate_cfo_est_hz(&rate), 0, "nothing accumulated yet");
	(void)gfsk_rate_push(&rate, xi, xq, lead, syms, gfsk_rate_out_cap(&rate, lead));
	gfsk_rate_cfo_start(&rate);
	for (size_t at = lead; at < pre; at += 1000U) {
		size_t c = pre - at < 1000U ? pre - at : 1000U;

		(void)gfsk_rate_push(&rate, &xi[at], &xq[at], c, syms, gfsk_rate_out_cap(&rate, c));
	}
	gfsk_rate_cfo_stop(&rate);
	return (double)gfsk_rate_cfo_est_hz(&rate) - cfo;
}

ZTEST(gfsk_rate, test_cfo_estimate)
{
	static const double hs[] = {0.35, 0.5, 1.0};
	static const double cfos[] = {-1.0, -0.4, 0.0, 0.4, 1.0};
	static const struct { double rb, span; } cases[] = {{125e3, 100e3}, {1.3e6, 150e3}};
	double worst = 0.0;

	/* Up to +-100 kHz at 125 kb/s (0.8 bit rates) and +-150 kHz at 1.3 Mb/s: within 3 percent of the
	 * bit rate whatever the index (the filter's droop weighs the two tones of an index 1 preamble
	 * unequally when the offset pushes one of them to the passband edge), from an alternating preamble with a Gaussian BT 0.5 filter. */
	for (unsigned int k = 0; k < ARRAY_LEN(cases); k++) {
		for (unsigned int a = 0; a < ARRAY_LEN(hs); a++) {
			for (unsigned int c = 0; c < ARRAY_LEN(cfos); c++) {
				double cfo = cfos[c] * cases[k].span;
				double err = cfo_estimate_error(cases[k].rb, hs[a], 0.5, cfo, 4e6);

				worst = fmax(worst, fabs(err) / cases[k].rb);
				if (fabs(err) > 0.03 * cases[k].rb) {
					printk("FAIL rb %d h %d cfo %d error %d\n", (int)cases[k].rb,
					       (int)(hs[a] * 100), (int)cfo, (int)err);
					fails++;
				}
			}
		}
	}
	printk("worst CFO estimate error: %d per mille of the bit rate\n", (int)(worst * 1000.0));
	zassert_equal(fails, 0U, "%u failed cases", fails);
}

/*
 * The stated range (gfsk_rate.h): |offset| < 0.475 min(in, 4 Rb) - Rb (1 + h) / 2. At 90 percent of it
 * the estimate is still within 3 percent of the bit rate; beyond it the passband cuts the signal.
 */
ZTEST(gfsk_rate, test_cfo_estimate_range_edge)
{
	static const struct { double rb, fs, h; } cases[] = {
		{325e3, 4e6, 0.5}, {325e3, 4e6, 0.35}, {1.0e6, 2e6, 0.5}, {2.0e5, 2e6, 1.0}, {125e3, 4e6, 1.0},
	};

	for (unsigned int k = 0; k < ARRAY_LEN(cases); k++) {
		double lim = 0.475 * fmin(cases[k].fs, 4.0 * cases[k].rb) - cases[k].rb * (1.0 + cases[k].h) / 2.0;

		for (int sign = -1; sign <= 1; sign += 2) {
			double cfo = sign * 0.9 * lim;
			double err = cfo_estimate_error(cases[k].rb, cases[k].h, 0.5, cfo, cases[k].fs);

			printk("cfo edge rb %d h %d: limit %d, cfo %d, error %d\n", (int)cases[k].rb,
			       (int)(cases[k].h * 100), (int)lim, (int)cfo, (int)err);
			zassert_true(fabs(err) < 0.03 * cases[k].rb, "rb %d cfo %d error %d", (int)cases[k].rb,
				     (int)cfo, (int)err);
		}
	}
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

			if (4000000U / (sps * rbs[k]) > 8U) {
				zassert_equal(gfsk_rate_init(&rate, &cfg), -EINVAL);
				continue;
			}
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

/* The DC estimate starts as the mean of the first samples: a slow pole does not keep one sample's noise. */
ZTEST(gfsk_rate, test_fe_dc_seed_is_a_mean)
{
	static struct gfsk_fe fe;
	static int16_t in_i[3000], in_q[3000], out_i[3000], out_q[3000];
	double sum = 0.0;

	for (size_t n = 0; n < 3000U; n++) {
		in_i[n] = (int16_t)lrint(5000.0 + 1000.0 * test_rng_gauss());
		in_q[n] = (int16_t)lrint(-3000.0 + 1000.0 * test_rng_gauss());
	}
	zassert_equal(gfsk_fe_init(&fe, 4000000U, 20, 0), 0); /* pole of 2^20 samples: the seed is all there is */
	gfsk_fe_run(&fe, in_i, in_q, 3000U, out_i, out_q);
	for (size_t n = 0; n < 3000U; n++) {
		sum += out_i[n];
	}
	/* The mean of 32 samples of sigma 1000 is off by 177 (1 sigma); one sample would be off by 1000. */
	zassert_true(fabs(sum / 3000.0) < 450.0, "residual %d", (int)(sum / 3000.0));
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
	/* Full scale on one axis: the rotation keeps the magnitude (no wrap, no saturation: the rotated
	 * components stay within 16 bit), to the rounding of the Q15 table. */
	for (size_t full = 0; full < 2U; full++) {
		for (size_t n = 0; n < 2000U; n++) {
			in_i[n] = full != 0U ? (int16_t)-32768 : 32767;
			in_q[n] = 0;
		}
		zassert_equal(gfsk_fe_init(&fe, 4000000U, 0, 123456), 0);
		gfsk_fe_run(&fe, in_i, in_q, 2000U, out_i, out_q);
		for (size_t n = 0; n < 2000U; n++) {
			double mag = hypot((double)out_i[n], (double)out_q[n]);

			zassert_within(mag, full != 0U ? 32768.0 : 32767.0, 8.0, "n %zu: %d %d", n, out_i[n], out_q[n]);
		}
	}
	/* Both axes at full scale: the diagonal is longer than 16 bit, so the output saturates, not wraps. */
	for (size_t n = 0; n < 2000U; n++) {
		in_i[n] = 32767;
		in_q[n] = 32767;
	}
	zassert_equal(gfsk_fe_init(&fe, 4000000U, 0, 0), 0);
	gfsk_fe_run(&fe, in_i, in_q, 2000U, out_i, out_q);
	zassert_equal(out_i[1999], 32767);
	zassert_equal(out_q[1999], 32767);
	zassert_equal(gfsk_fe_init(&fe, 4000000U, 0, 125000), 0); /* 1/32 turn a sample */
	gfsk_fe_run(&fe, in_i, in_q, 2000U, out_i, out_q);
	for (size_t n = 0; n < 2000U; n++) {
		double ang = ZSDR_TAU * 125000.0 * (double)n / 4e6;
		double want_i = 32767.0 * (cos(ang) + sin(ang)), want_q = 32767.0 * (cos(ang) - sin(ang));

		want_i = fmin(32767.0, fmax(-32768.0, want_i));
		want_q = fmin(32767.0, fmax(-32768.0, want_q));
		zassert_within((double)out_i[n], want_i, 6.0, "n %zu: %d", n, out_i[n]);
		zassert_within((double)out_q[n], want_q, 6.0, "n %zu: %d", n, out_q[n]);
	}
}

/*
 * Errors in @p trials bursts of 1000 bits at Eb/N0 @p ebn0_db (4 MS/s, index 0.5, BT 0.5).
 */
static unsigned int ber_errors(double rb, double ebn0_db, unsigned int trials)
{
	unsigned int tot = 0;

	for (unsigned int t = 0; t < trials; t++) {
		tot += trip(rb, 4e6, 0.5, 0.5, 0, 0, 0, ebn0_db);
	}
	fails = 0;
	return tot;
}

/*
 * The bit error rate at a threshold Eb/N0, 12 bursts of 1000 bits (12000 bits) at 4 MS/s, index 0.5,
 * BT 0.5. Non-coherent 2-FSK would give 0.5 exp(-Eb/N0 / 2): 2.4e-3 at 13 dB (29 errors), 3.4e-4 at
 * 15 dB (4). This receiver is a limiter-discriminator with the demodulator's 1 symbol integration
 * behind a resampler 4 sps wide (not a matched filter), on a Gaussian filtered h 0.5 signal, and
 * loses a few dB against that: measured (the RNG is seeded, so the counts repeat) 325 kb/s 33, 1 Mb/s
 * 12, 2.6 Mb/s 4 errors at 13 dB, 2, 4 and 0 at 15 dB; at 11 dB, 2 dB lower, 111, 68 and 62. The
 * bounds sit between the measured value and that of 2 dB less Eb/N0, so a loss of 2 dB in the front
 * end fails them. The counts also hold the odd lost burst start (acquisition), hence the spread.
 */
ZTEST(gfsk_rate, test_ber_at_threshold)
{
	static const double rbs[] = {0.325e6, 1.0e6, 2.6e6};
	static const unsigned int max13[] = {50U, 22U, 10U}, max15[] = {10U, 10U, 6U};

	for (unsigned int r = 0; r < ARRAY_LEN(rbs); r++) {
		unsigned int low = ber_errors(rbs[r], 9.0, 12), mid = ber_errors(rbs[r], 13.0, 12);
		unsigned int high = ber_errors(rbs[r], 15.0, 12);

		printk("BER rb %d: %u at 9 dB, %u at 13 dB, %u at 15 dB of 12000 bits\n", (int)rbs[r], low, mid, high);
		zassert_true(mid <= max13[r], "rb %d: %u errors at 13 dB", (int)rbs[r], mid);
		zassert_true(high <= max15[r], "rb %d: %u errors at 15 dB", (int)rbs[r], high);
		/* The error count falls with Eb/N0: 5 times fewer 4 dB up. */
		zassert_true(low > 5U * mid, "rb %d: %u at 9 dB, %u at 13 dB", (int)rbs[r], low, mid);
	}
}

/* The slowest and the fastest bit rate, and the fast ones from a 2 MS/s capture where it has the bandwidth. */
ZTEST(gfsk_rate, test_round_trip_extremes)
{
	static const double hs[] = {0.35, 0.5, 1.0};

	for (unsigned int a = 0; a < ARRAY_LEN(hs); a++) {
		(void)trip(0.125e6, 4e6, hs[a], 0.5, 0, 0, 0, 99);
		(void)trip(0.125e6, 4e6, hs[a], 0.0, 0, 0, 0, 99);
		(void)trip(0.125e6, 2e6, hs[a], 0.5, 0, 0, 0, 99);
	}
	(void)trip(2.6e6, 4e6, 0.5, 0.5, 0, 0, 0, 99);
	(void)trip(2.6e6, 4e6, 0.5, 0.0, 0, 0, 0, 99);
	/* 2 MS/s is 2 MHz of complex bandwidth: the signal's Rb (1 + h) must fit. */
	(void)trip(1.3e6, 2e6, 0.35, 0.5, 0, 0, 0, 99);
	(void)trip(1.04e6, 2e6, 0.5, 0.5, 0, 0, 0, 99);
	(void)trip(1.3e6, 2e6, 0.35, 0.5, 20e3, 20e3, 0, 99);
	zassert_equal(fails, 0U, "%u failed cases", fails);
}

/*
 * A long stream (16 M input samples, a few hundred thousand times the history): the position stays
 * relative to the input count whatever the count, so it never leaves the window of one filter span, and
 * the output count is the exact ratio.
 */
ZTEST(gfsk_rate, test_long_stream_position)
{
	static int16_t blk_i[4096], blk_q[4096], out_i[4096], out_q[4096];
	struct gfsk_rate_cfg cfg = {.in_rate_hz = 4000000U, .bit_rate_hz = 125000U, .dc_shift = 0};
	uint64_t total = 0, in_total = 0;
	int64_t lo = 0, hi = -((int64_t)1 << 62);

	zassert_equal(gfsk_rate_init(&rate, &cfg), 0);
	for (unsigned int k = 0; k < 4096U; k++) {
		blk_i[k] = (int16_t)(1000 * ((k >> 4) & 1U));
		blk_q[k] = 0;
	}
	for (unsigned int b = 0; b < 4096U; b++) {
		total += gfsk_rate_resample16(&rate, blk_i, blk_q, 4096U, out_i, out_q, 4096U);
		in_total += 4096U;
		lo = MIN(lo, rate.rel);
		hi = MAX(hi, rate.rel);
	}
	/* 500 kS/s out from 4 MS/s: 1 / 8, to a sample. */
	zassert_true(total + 8U >= in_total / 8U && total <= in_total / 8U + 1U, "%llu of %llu",
		     (unsigned long long)total, (unsigned long long)in_total);
	zassert_equal(rate.nin, in_total);
	/* After an input sample the next output lies no further ahead than the window (nt / 2) and one
	 * step; it is never behind (below zero: not yet due). */
	zassert_true(hi < 0 && lo > -(((int64_t)rate.nt / 2 + 8 + 1) << 32), "rel in %lld..%lld",
		     (long long)lo, (long long)hi);
}

/*
 * Anti-aliasing: tones at the output rate and its multiples plus or minus the signal band fold onto the
 * signal band; their gain against the in band gain gives the noise folding loss of white noise.
 */
static double tone_gain(const struct gfsk_rate_cfg *cfg, double freq)
{
	const unsigned int count = 6000U;
	static int16_t out_i[MAXN], out_q[MAXN];
	double acc = 0.0;
	unsigned int got, from;

	for (unsigned int m = 0; m < count; m++) {
		double ph = ZSDR_TAU * freq * (double)m / (double)cfg->in_rate_hz;

		xi[m] = (int16_t)lrint(8000.0 * cos(ph));
		xq[m] = (int16_t)lrint(8000.0 * sin(ph));
	}
	zassert_equal(gfsk_rate_init(&rate, cfg), 0);
	got = (unsigned int)gfsk_rate_resample16(&rate, xi, xq, count, out_i, out_q, MAXN);
	from = got / 2U;
	for (unsigned int m = from; m < got; m++) {
		acc += sqrt((double)out_i[m] * out_i[m] + (double)out_q[m] * out_q[m]);
	}
	return acc / (double)(got - from) / 8000.0;
}

ZTEST(gfsk_rate, test_noise_folding_loss)
{
	/* 125 kb/s from 4 MS/s: output 500 kS/s, signal band +-125 kHz (1 bit rate each side of the carrier). */
	struct gfsk_rate_cfg cfg = {.in_rate_hz = 4000000U, .bit_rate_hz = 125000U, .dc_shift = 0};
	double in_band = 0.0, folded = 0.0;

	for (int step = -10; step <= 10; step++) {
		double freq = 12.5e3 * step;

		in_band += pow(tone_gain(&cfg, freq), 2);
		for (int image = 1; image <= 3; image++) {
			folded += pow(tone_gain(&cfg, 500e3 * image + freq), 2);
			folded += pow(tone_gain(&cfg, -500e3 * image + freq), 2);
		}
	}
	printk("noise folding: in band gain %d per 10000, folded/in band %d ppm\n", (int)(in_band * 10000.0 / 21.0),
	       (int)(1e6 * folded / in_band));
	/* The header's claim: below 0.01 dB, that is folded power under 0.23 percent of the in band power
	 * (white noise: the loss is the ratio of the two). The largest ratio accepted, 8 (64 taps). */
	zassert_true(folded < 0.0023 * in_band, "folded %d ppm", (int)(1e6 * folded / in_band));
	zassert_true(in_band / 21.0 > 0.95, "in band gain");
}

/* gain_q8 scales, the 16 and 8 bit outputs saturate instead of wrapping. */
ZTEST(gfsk_rate, test_gain_and_saturation)
{
	static int16_t in_i[400], in_q[400], out_i[400], out_q[400];
	static int8_t o8_i[400], o8_q[400];
	struct gfsk_rate_cfg cfg = {.in_rate_hz = 4000000U, .bit_rate_hz = 1000000U, .dc_shift = 0, .gain_q8 = 256};
	size_t got;

	for (unsigned int k = 0; k < 400U; k++) {
		in_i[k] = 4000;
		in_q[k] = -2000;
	}
	zassert_equal(gfsk_rate_init(&rate, &cfg), 0);
	got = gfsk_rate_resample16(&rate, in_i, in_q, 400, out_i, out_q, 400);
	zassert_true(got > 50U);
	zassert_within(out_i[got - 1U], 4000, 20);
	zassert_within(out_q[got - 1U], -2000, 20);

	cfg.gain_q8 = 512; /* x2 */
	zassert_equal(gfsk_rate_init(&rate, &cfg), 0);
	got = gfsk_rate_resample16(&rate, in_i, in_q, 400, out_i, out_q, 400);
	zassert_within(out_i[got - 1U], 8000, 40);
	zassert_within(out_q[got - 1U], -4000, 40);

	/* The largest gain (x 255) on a large input saturates, positive and negative, and never wraps. */
	for (unsigned int k = 0; k < 400U; k++) {
		in_i[k] = 30000;
		in_q[k] = -30000;
	}
	cfg.gain_q8 = 65535;
	zassert_equal(gfsk_rate_init(&rate, &cfg), 0);
	got = gfsk_rate_resample16(&rate, in_i, in_q, 400, out_i, out_q, 400);
	zassert_equal(out_i[got - 1U], 32767);
	zassert_equal(out_q[got - 1U], -32768);
	zassert_equal(gfsk_rate_init(&rate, &cfg), 0);
	got = gfsk_rate_resample8(&rate, in_i, in_q, 400, o8_i, o8_q, 400);
	zassert_equal(o8_i[got - 1U], 127);
	zassert_equal(o8_q[got - 1U], -128);

	/* Unity gain on a full scale input does not overflow the resampler's sum either. */
	for (unsigned int k = 0; k < 400U; k++) {
		in_i[k] = (k & 4U) != 0U ? 32767 : -32768;
		in_q[k] = (k & 8U) != 0U ? 32767 : -32768;
	}
	cfg.gain_q8 = 256;
	zassert_equal(gfsk_rate_init(&rate, &cfg), 0);
	got = gfsk_rate_resample16(&rate, in_i, in_q, 400, out_i, out_q, 400);
	zassert_true(got > 50U);
}

/* Settings: a decimation beyond the filter's span and bad DC settings are refused. */
ZTEST(gfsk_rate, test_init_limits)
{
	struct gfsk_rate_cfg cfg = {.in_rate_hz = 4000000U, .bit_rate_hz = 125000U};

	zassert_equal(gfsk_rate_init(&rate, &cfg), 0);
	cfg.in_rate_hz = 20000000U; /* ratio 40 */
	zassert_equal(gfsk_rate_init(&rate, &cfg), -EINVAL);
	cfg.in_rate_hz = 4000000U;
	cfg.dc_shift = 6;
	zassert_equal(gfsk_rate_init(&rate, &cfg), -EINVAL);
	cfg.dc_shift = 10;
	zassert_equal(gfsk_rate_init(&rate, &cfg), 0);
	zassert_equal(rate.cfg.h_q12, 2048U, "an index of 0 means 0.5");
}

/*
 * End to end: a burst with a 21 bit alternating preamble and a 32 bit sync word (as an FLRC like link
 * sends it), through the rate front end, the demodulator and the sync detector, 1.3 Mb/s from 4 MS/s at
 * 16 dB, with a carrier offset the front end removes. One match, at most one error, the right place.
 */
ZTEST(gfsk_rate, test_end_to_end_sync)
{
	const uint32_t word = 0x8E89BED6U;
	struct gfsk_rate_cfg cfg = {.in_rate_hz = 4000000U, .bit_rate_hz = 1300000U, .cfo_hz = 40000,
				    .h_q12 = 2048U, .dc_shift = 14};
	struct gfsk_sync sync;
	struct gfsk_sync_match mt;
	unsigned int hits = 0, first_err = 99;
	uint64_t at = 0;
	size_t n, ns;

	make_bits();
	for (unsigned int k = 0; k < 21U; k++) {
		txbits[DATA0 - 21U + k] = (uint8_t)(k & 1U);
	}
	for (unsigned int k = 0; k < 32U; k++) {
		txbits[DATA0 + k] = (uint8_t)((word >> k) & 1U);
	}
	make_phase(0.5, 0.5);
	n = make_iq(1.3e6, 4e6, 40e3, 0.0, sigma_for(16.0, 1.3e6, 4e6));
	ns = run_rx(&cfg, n, 1000, syms);
	zassert_true(ns > NDATA);
	gfsk_sync_init(&sync);
	zassert_equal(gfsk_sync_set(&sync, 0, word, 32, 2), 0);
	for (size_t j = 0; j < ns; j++) {
		(void)gfsk_sync_push(&sync, &syms[j]);
	}
	(void)gfsk_sync_flush(&sync);
	while (gfsk_sync_take(&sync, &mt)) {
		hits++;
		first_err = hits == 1U ? mt.errors : first_err;
		at = mt.t_end;
	}
	zassert_equal(hits, 1U, "%u matches", hits);
	zassert_true(first_err <= 1U, "%u errors", first_err);
	/* The last sync bit is symbol DATA0 + 31, at output sample 4 k + 2. */
	zassert_within((int64_t)at, (int64_t)(4U * (DATA0 + 31U) + 2U), 1, "t_end %llu", (unsigned long long)at);
}
