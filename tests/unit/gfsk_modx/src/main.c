/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of lib/gfsk/gfsk_modx.c on native_sim. The reference is a double precision modulator
 * that shares nothing with the module but the definition: the frequency pulse is the rectangle
 * of one symbol convolved with a Gaussian, integrated numerically (Simpson for the convolution,
 * trapezoids for the phase pulse), truncated to three symbols and scaled to area 1, and the phase
 * of each sample is pi h sum b_j q(t - j) at its exact time n Rb / Fs.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/ztest.h>

#include <zsdr/gfsk_modx.h>
#include <zsdr/sdrdsp.h>
#include <zsdr/zsdr.h>

#include "app_s3tx.h"

#define TAU      6.28318530717958647692
#define REF_GRID 4096
#define AMP      20000
/* Bound (rad): measured 0.0035, of which the 1024 entry cosine table is 0.0031 (pi / 1024). */
#define PHASE_BOUND 0.005
#define APP_S3TX_RATE 5000000U

static struct gfsk_modx mod;
static struct zsdr_iq16 buf[80000];
static struct zsdr_iq16 buf2[80000];
static double ref_q[3 * REF_GRID + 1];
static uint8_t bits[512];

static double pdf(double v, double sigma)
{
	return exp(-0.5 * v * v / (sigma * sigma)) / (sigma * sqrt(TAU));
}

/* Frequency pulse of the symbol [0, 1) at x, by Simpson's rule over the symbol. */
static double freq_pulse(double x, double sigma)
{
	const int steps = 64;
	double h = 1.0 / steps;
	double acc = 0.0;

	for (int i = 0; i <= steps; i++) {
		double w = (i == 0 || i == steps) ? 1.0 : (i % 2 ? 4.0 : 2.0);

		acc += w * pdf(x - (i * h), sigma);
	}
	return acc * h / 3.0;
}

static void ref_prepare(double bt)
{
	double sigma = bt > 0.0 ? sqrt(log(2.0)) / (TAU * bt) : 0.0;
	double dx = 1.0 / REF_GRID;
	double acc = 0.0;
	double prev = 0.0;

	for (int i = 0; i <= 3 * REF_GRID; i++) {
		double x = -1.0 + i * dx;
		double g;

		if (bt <= 0.0) {
			g = (x >= 0.0 && x < 1.0) ? 1.0 : 0.0;
		} else {
			/* The smoothed symbol [0, 1), truncated to x in [-1, 2]. */
			g = freq_pulse(x, sigma);
		}
		if (i > 0) {
			acc += 0.5 * (g + prev) * dx;
		}
		ref_q[i] = acc;
		prev = g;
	}
	for (int i = 0; i <= 3 * REF_GRID; i++) {
		ref_q[i] /= acc;
	}
}

static double q_at(double x)
{
	double pos = (x + 1.0) * REF_GRID;
	int i;

	if (pos <= 0.0) {
		return 0.0;
	}
	if (pos >= 3 * REF_GRID) {
		return 1.0;
	}
	i = (int)pos;
	return ref_q[i] + (pos - i) * (ref_q[i + 1] - ref_q[i]);
}

static int bit_sign(uint32_t j, uint32_t nbits, bool lsb_first)
{
	uint32_t sh = j & 7U;

	if (j >= nbits) {
		return 0;
	}
	if (!lsb_first) {
		sh = 7U - sh;
	}
	return ((bits[j >> 3] >> sh) & 1U) ? 1 : -1;
}

/* The ideal phase at sample n (rad). */
static double ref_phase(double h, uint32_t rb, uint32_t fs, uint32_t nbits, bool lsb, double if_hz,
			uint64_t n)
{
	double t = -1.0 + (double)n * rb / fs;
	long s = (long)floor(t);
	double ph = 0.0;

	for (long j = s - 1; j <= s + 1; j++) {
		if (j >= 0) {
			ph += bit_sign((uint32_t)j, nbits, lsb) * q_at(t - j);
		}
	}
	/* Settled bits: those before s - 1. */
	for (long j = 0; j < s - 1 && j < (long)nbits; j++) {
		ph += bit_sign((uint32_t)j, nbits, lsb);
	}
	return (TAU / 2.0) * h * ph + TAU * if_hz * (double)n / fs;
}

static double wrap(double a)
{
	return a - TAU * floor(a / TAU + 0.5);
}

static void fill_bits(uint32_t seed)
{
	for (size_t i = 0; i < sizeof(bits); i++) {
		seed = seed * 1664525U + 1013904223U;
		bits[i] = (uint8_t)(seed >> 24);
	}
}

static struct gfsk_modx_cfg make_cfg(uint32_t rb, uint32_t fs, float h, float bt)
{
	struct gfsk_modx_cfg cfg = {
		.bit_rate_hz = rb, .sample_rate_hz = fs, .h = h, .bt = bt, .amp = AMP,
	};

	return cfg;
}

static size_t render_all(struct zsdr_iq16 *out, size_t cap)
{
	size_t got = 0;
	size_t r;

	while ((r = gfsk_modx_render(&mod, out + got, cap - got)) > 0) {
		got += r;
	}
	return got;
}

/* Max phase error against the reference over the whole frame (rad). */
static double max_phase_error(const struct gfsk_modx_cfg *cfg, size_t got, uint32_t nbits)
{
	double worst = 0.0;

	for (size_t n = 0; n < got; n++) {
		double ph = atan2((double)buf[n].q, (double)buf[n].i);
		double err = fabs(wrap(ph - ref_phase((double)cfg->h, cfg->bit_rate_hz, cfg->sample_rate_hz,
						      nbits, cfg->lsb_first, cfg->if_hz, n)));

		worst = MAX(worst, err);
	}
	return worst;
}

static void frame_check(const struct gfsk_modx_cfg *cfg, uint32_t nbits, double *worst)
{
	int total;
	size_t got;
	double err;

	total = gfsk_modx_init(&mod, cfg, bits, sizeof(bits));
	zassert_true(total > 0, "init %d", total);
	got = render_all(buf, ARRAY_SIZE(buf));
	zassert_equal(got, (size_t)total, "samples %zu of %d", got, total);
	err = max_phase_error(cfg, got, nbits);
	zassert_true(err < PHASE_BOUND, "Rb %u Fs %u h %f bt %f: phase error %f", cfg->bit_rate_hz,
		     cfg->sample_rate_hz, (double)cfg->h, (double)cfg->bt, err);
	*worst = MAX(*worst, err);
}

ZTEST_SUITE(gfsk_modx, NULL, NULL, NULL, NULL, NULL);

ZTEST(gfsk_modx, test_phase_error_matrix)
{
	static const uint32_t rates[] = {260000, 325000, 520000, 650000,
					 1000000, 1040000, 1300000, 2000000};
	static const uint32_t fss[] = {APP_S3TX_RATE, 40000000};
	static const float hs[] = {0.35f, 0.5f, 0.7f, 1.0f};
	static const float bts[] = {0.0f, 0.5f, 1.0f};
	double worst = 0.0;
	uint32_t nbits = 48;

	fill_bits(1);
	for (size_t b = 0; b < ARRAY_SIZE(bts); b++) {
		ref_prepare(bts[b]);
		for (size_t r = 0; r < ARRAY_SIZE(rates); r++) {
			for (size_t f = 0; f < ARRAY_SIZE(fss); f++) {
				for (size_t k = 0; k < ARRAY_SIZE(hs); k++) {
					struct gfsk_modx_cfg cfg =
						make_cfg(rates[r], fss[f], hs[k], bts[b]);

					cfg.nbits = nbits;
					frame_check(&cfg, nbits, &worst);
				}
			}
		}
	}
	TC_PRINT("worst phase error %f rad\n", worst);
}

ZTEST(gfsk_modx, test_h_up_to_4_and_edge_rates)
{
	double worst = 0.0;
	struct gfsk_modx_cfg cfg = make_cfg(125000, 5000000, 4.0f, 0.5f);

	fill_bits(2);
	ref_prepare(0.5);
	cfg.nbits = 40;
	frame_check(&cfg, 40, &worst);
	cfg = make_cfg(2600000, 10000000, 2.0f, 0.5f);
	cfg.nbits = 64;
	frame_check(&cfg, 64, &worst);
	ref_prepare(1.0);
	cfg = make_cfg(1000000, 5000000, 3.0f, 1.0f);
	cfg.nbits = 64;
	frame_check(&cfg, 64, &worst);
	TC_PRINT("worst phase error %f rad\n", worst);
}

ZTEST(gfsk_modx, test_bit_order_and_partial_payload)
{
	double worst = 0.0;
	struct gfsk_modx_cfg cfg = make_cfg(1000000, 5000000, 0.5f, 0.5f);

	fill_bits(3);
	ref_prepare(0.5);
	cfg.lsb_first = true;
	cfg.nbits = 61;
	frame_check(&cfg, 61, &worst);
	cfg.lsb_first = false;
	frame_check(&cfg, 61, &worst);
	cfg.nbits = 0;
	frame_check(&cfg, 8 * sizeof(bits), &worst);
}

ZTEST(gfsk_modx, test_frame_length_has_no_drift)
{
	static const uint32_t rates[] = {325000, 1040000, 650000};
	static const uint32_t nb[] = {1, 2, 1000, 2047, 4000};
	double worst = 0.0;

	fill_bits(4);
	ref_prepare(0.5);
	for (size_t r = 0; r < ARRAY_SIZE(rates); r++) {
		for (size_t i = 0; i < ARRAY_SIZE(nb); i++) {
			struct gfsk_modx_cfg cfg = make_cfg(rates[r], APP_S3TX_RATE, 0.5f, 0.5f);
			uint64_t expect = ((uint64_t)(nb[i] + 2U) * APP_S3TX_RATE + rates[r] - 1U) /
					  rates[r];
			int total;
			size_t got = 0;

			cfg.nbits = nb[i];
			total = gfsk_modx_init(&mod, &cfg, bits, sizeof(bits));
			zassert_equal((uint64_t)total, expect, "length Rb %u N %u", rates[r], nb[i]);
			/* Count by chunks into a small buffer, no storage of the frame. */
			while (true) {
				size_t r1 = gfsk_modx_render(&mod, buf, 1000);

				if (r1 == 0) {
					break;
				}
				got += r1;
			}
			zassert_equal(got, expect, "rendered %zu of %llu", got,
				      (unsigned long long)expect);
			zassert_equal(gfsk_modx_render(&mod, buf, 10), 0, "past the end");
			if (nb[i] >= 1000) {
				/* Whole frame, the end checked against the reference: no drift. */
				/* 4000 bits at 5 MS/s and 0.325 Mb/s are 61540 samples. */
				static struct zsdr_iq16 big[70000];
				size_t n;
				double err = 0.0;

				zassert_true(expect <= ARRAY_SIZE(big), "buffer");
				zassert_equal(gfsk_modx_init(&mod, &cfg, bits, sizeof(bits)),
					      (int)expect, "reinit");
				n = gfsk_modx_render(&mod, big, ARRAY_SIZE(big));
				zassert_equal(n, expect, "render");
				for (size_t s = n - 4000; s < n; s++) {
					double ph = atan2((double)big[s].q, (double)big[s].i);
					double e = fabs(wrap(ph - ref_phase(0.5, rates[r], APP_S3TX_RATE,
									    nb[i], false, 0.0, s)));

					err = MAX(err, e);
				}
				zassert_true(err < PHASE_BOUND, "drift: end error %f", err);
				worst = MAX(worst, err);
			}
		}
	}
	TC_PRINT("worst end of frame error %f rad\n", worst);
}

ZTEST(gfsk_modx, test_chunk_split_invariance)
{
	static const size_t sizes[] = {1, 2, 3, 7, 64, 511, 512, 513, 4096};
	size_t whole;

	fill_bits(5);
	for (size_t c = 0; c < 3; c++) {
		struct gfsk_modx_cfg cfg = make_cfg(c == 0 ? 325000 : 1040000, APP_S3TX_RATE,
						    c == 2 ? 1.0f : 0.5f, c == 1 ? 0.0f : 0.5f);

		cfg.if_hz = -123456;
		cfg.ramp_samples = 40;
		cfg.nbits = 200;
		zassert_true(gfsk_modx_init(&mod, &cfg, bits, sizeof(bits)) > 0, "init");
		whole = render_all(buf, ARRAY_SIZE(buf));
		for (size_t s = 0; s < ARRAY_SIZE(sizes); s++) {
			size_t pos = 0;

			zassert_true(gfsk_modx_init(&mod, &cfg, bits, sizeof(bits)) > 0, "init");
			while (pos < whole) {
				size_t r = gfsk_modx_render(&mod, buf2 + pos, MIN(sizes[s], whole - pos));

				zassert_true(r > 0, "stalled");
				pos += r;
			}
			zassert_equal(memcmp(buf, buf2, whole * sizeof(buf[0])), 0,
				      "chunk %zu differs (case %zu)", sizes[s], c);
		}
	}
}

ZTEST(gfsk_modx, test_constant_envelope_and_ramps)
{
	/* Ramps of 20 and 100 samples: more than one symbol, so the lead and tail grow. */
	static const uint16_t ramps[] = {20, 100};

	fill_bits(6);
	for (size_t r = 0; r < ARRAY_SIZE(ramps); r++) {
		struct gfsk_modx_cfg cfg = make_cfg(1040000, APP_S3TX_RATE, 0.5f, 0.5f);
		double sps = (double)APP_S3TX_RATE / cfg.bit_rate_hz;
		uint32_t pad = (uint32_t)ceil(ramps[r] / sps);
		size_t got;

		cfg.nbits = 100;
		cfg.ramp_samples = ramps[r];
		zassert_true(gfsk_modx_init(&mod, &cfg, bits, sizeof(bits)) > 0, "init");
		got = render_all(buf, ARRAY_SIZE(buf));
		zassert_equal(got, (size_t)ceil((100 + 2 * pad) * sps - 1e-9), "length");
		for (size_t n = 0; n < got; n++) {
			double mag = hypot((double)buf[n].i, (double)buf[n].q);

			if (n >= ramps[r] && n < got - ramps[r]) {
				zassert_true(fabs(mag - AMP) < 2.0, "envelope %f at %zu", mag, n);
			} else {
				zassert_true(mag <= AMP + 2.0, "ramp %f at %zu", mag, n);
			}
		}
		/* Every payload bit's mid-symbol sample is at full amplitude. */
		for (uint32_t j = 0; j < 100; j++) {
			size_t n = (size_t)((j + pad + 0.5) * sps);
			double mag = hypot((double)buf[n].i, (double)buf[n].q);

			zassert_true(fabs(mag - AMP) < 2.0, "bit %u faded: %f", j, mag);
		}
		zassert_true(hypot((double)buf[0].i, (double)buf[0].q) < 2.0, "ramp starts at 0");
		zassert_true(hypot((double)buf[got - 1].i, (double)buf[got - 1].q) < 2.0,
			     "ramp ends at 0");
		zassert_true(hypot((double)buf[ramps[r] / 2].i, (double)buf[ramps[r] / 2].q) >
				     0.3 * AMP, "ramp midpoint");
	}
}

ZTEST(gfsk_modx, test_if_offset)
{
	static const int32_t ifs[] = {-1500000, -250000, 300000, 2000000};
	double worst = 0.0;

	fill_bits(7);
	ref_prepare(0.5);
	for (size_t i = 0; i < ARRAY_SIZE(ifs); i++) {
		struct gfsk_modx_cfg cfg = make_cfg(1040000, 40000000, 0.5f, 0.5f);

		cfg.if_hz = ifs[i];
		cfg.nbits = 80;
		frame_check(&cfg, 80, &worst);
	}
	/* No bits: a pure tone at the offset, measured over the whole frame. */
	{
		struct gfsk_modx_cfg cfg = make_cfg(1000000, 5000000, 0.5f, 0.5f);
		size_t got;
		double ph0;
		double ph1;
		double span;

		cfg.if_hz = 217000;
		cfg.nbits = 0;
		zassert_true(gfsk_modx_init(&mod, &cfg, bits, 0) > 0, "init");
		got = render_all(buf, ARRAY_SIZE(buf));
		ph0 = atan2((double)buf[0].q, (double)buf[0].i);
		ph1 = atan2((double)buf[got - 1].q, (double)buf[got - 1].i);
		/* The turns are known to be 217 kHz * 9 samples / 5 MS/s: under half a turn. */
		span = wrap(ph1 - ph0) / (TAU * (double)(got - 1) / 5e6);
		zassert_true(fabs(span - 217000.0) < 2000.0, "tone at %f Hz", span);
	}
}

/* Mid-symbol frequency over a long run: phase change across 16 symbols of the run. */
ZTEST(gfsk_modx, test_run_deviation)
{
	static const uint32_t rates[] = {260000, 1000000, 1300000, 2000000};
	static const float hs[] = {0.35f, 0.5f, 1.0f};
	static const float bts[] = {0.0f, 0.5f, 1.0f};

	for (size_t b = 0; b < ARRAY_SIZE(bts); b++) {
		for (size_t r = 0; r < ARRAY_SIZE(rates); r++) {
			for (size_t k = 0; k < ARRAY_SIZE(hs); k++) {
				for (int pol = 0; pol < 2; pol++) {
					struct gfsk_modx_cfg cfg = make_cfg(rates[r], 40000000, hs[k],
									    bts[b]);
					double sps = 40e6 / rates[r];
					size_t a;
					size_t z;
					double dphi;
					double freq;
					double want = (double)hs[k] * rates[r] / 2.0 * (pol ? 1.0 : -1.0);

					memset(bits, pol ? 0xFF : 0x00, 12);
					cfg.nbits = 96;
					zassert_true(gfsk_modx_init(&mod, &cfg, bits, 12) > 0, "init");
					zassert_true(render_all(buf, ARRAY_SIZE(buf)) > 0, "render");
					/* Symbols 40 and 56 of the run, mid-symbol (frame time + 1). */
					a = (size_t)((40.5 + 1.0) * sps);
					z = (size_t)((56.5 + 1.0) * sps);
					dphi = wrap(atan2((double)buf[z].q, (double)buf[z].i) -
						    atan2((double)buf[a].q, (double)buf[a].i));
					/* 16 symbols turn at most 8 h pi: unwrap by the expected count. */
					{
						double expect = TAU * want * (double)(z - a) / 40e6;
						double turns = floor((expect - dphi) / TAU + 0.5);

						dphi += turns * TAU;
					}
					freq = dphi * 40e6 / (TAU * (double)(z - a));
					zassert_true(fabs(freq - want) < 0.003 * fabs(want),
						     "Rb %u h %f bt %f: %f Hz, want %f", rates[r],
						     (double)hs[k], (double)bts[b], freq, want);
				}
			}
		}
	}
}

ZTEST(gfsk_modx, test_bad_settings_and_source_interface)
{
	struct gfsk_modx_cfg good = make_cfg(1000000, 5000000, 0.5f, 0.5f);
	struct gfsk_modx_cfg bad;
	int total;
	size_t got;
	/* Compile-time: the source functions fit the engine's interface. */
	static const struct app_s3tx_source source = {
		.init = gfsk_modx_source_init, .render = gfsk_modx_source_render, .state = &mod,
	};

	zassert_not_null(source.init, "source");
	bad = good;
	bad.h = 0.0f;
	zassert_equal(gfsk_modx_init(&mod, &bad, bits, 4), -EINVAL, "h 0");
	bad = good;
	bad.h = 4.5f;
	zassert_equal(gfsk_modx_init(&mod, &bad, bits, 4), -EINVAL, "h 4.5");
	bad = good;
	bad.bt = 0.3f;
	zassert_equal(gfsk_modx_init(&mod, &bad, bits, 4), -EINVAL, "bt 0.3");
	bad = good;
	bad.sample_rate_hz = 1500000;
	zassert_equal(gfsk_modx_init(&mod, &bad, bits, 4), -EINVAL, "fs under 2 Rb");
	bad = good;
	bad.nbits = 33;
	zassert_equal(gfsk_modx_init(&mod, &bad, bits, 4), -EINVAL, "more bits than payload");
	bad = good;
	bad.amp = 0;
	zassert_equal(gfsk_modx_init(&mod, &bad, bits, 4), -EINVAL, "amp 0");

	bad = good;
	bad.bit_rate_hz = 999;
	zassert_equal(gfsk_modx_init(&mod, &bad, bits, 4), -EINVAL, "Rb under 1 kHz");
	bad = good;
	bad.bt = NAN;
	zassert_equal(gfsk_modx_init(&mod, &bad, bits, 4), -EINVAL, "bt NaN");
	bad = good;
	bad.h = NAN;
	zassert_equal(gfsk_modx_init(&mod, &bad, bits, 4), -EINVAL, "h NaN");
	zassert_equal(gfsk_modx_init(&mod, &good, NULL, 4), -EINVAL, "no payload");
	bad = good;
	bad.bit_rate_hz = 3000000000U;
	bad.sample_rate_hz = 4000000000U;
	zassert_equal(gfsk_modx_init(&mod, &bad, bits, 4), -EINVAL, "2 Rb wraps, still Rb > Fs/2");
	bad = good;
	bad.bit_rate_hz = 2000000000U;
	bad.sample_rate_hz = 4294967295U;
	zassert_equal(gfsk_modx_init(&mod, &bad, bits, 4), -EINVAL, "Fs + Rb wraps");
	bad = good;
	bad.nbits = 600000000U;
	zassert_equal(gfsk_modx_init(&mod, &bad, bits, 4), -EINVAL, "more bits than payload");
	{
		static uint8_t huge[1];
		struct gfsk_modx_cfg big = good;

		/* A frame just over INT32_MAX samples: 5 samples per bit, 429496730 bits. */
		big.nbits = 429496730U;
		zassert_equal(gfsk_modx_init(&mod, &big, huge, 53687092U), -E2BIG, "too long");
	}

	total = gfsk_modx_source_init(&mod, &good, bits, 4);
	zassert_equal(total, (int)((34U * 5U)), "5 samples per symbol, 34 symbols");
	got = gfsk_modx_source_render(&mod, buf, ARRAY_SIZE(buf));
	zassert_equal(got, (size_t)total, "source render");
}
