/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of the FLRC and SX1280 GFSK framers (lib/flrc/flrc_phy.c). The framing vectors of
 * src/vectors.h come from the reference flrc_ref.py (apps/flrc/tools/flrc_vectors.py): CRC,
 * whitening, MSK precoding and whole frames bit for bit. The receiver is tested on synthetic frames
 * made by the modulator gfsk_modx.c (the six FLRC rates, a GFSK grid of rate, h and whitening;
 * carrier offset, clock offset, noise; chunk split invariance) and on the recordings of
 * tests/host/data/flrc and gfsk.
 */

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/ztest.h>

#include <test_rng.h>

#include <zsdr/flrc_phy.h>
#include <zsdr/gfsk_modx.h>

#include "vectors.h"

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

#define LEAD  40U /* symbols of noise before the burst */
#define NTAIL 40U
#define AMP   3000.0
#define MAXN  200000U
#define MAXB  4000U

static struct zsdr_iq16 frame[MAXN];
static int16_t iq[2U * MAXN];
static uint8_t txbits[MAXB], txbytes[MAXB / 8U + 1U];
static uint8_t memory[16384] __aligned(8);
static struct flrc_phy rx;
static struct flrc_phy_frame got[4];

static void before_each(void *fixture)
{
	ARG_UNUSED(fixture);
	test_rng_seed(0x9e3779b97f4a7c15ULL);
}

ZTEST_SUITE(flrc_phy, NULL, NULL, before_each, NULL, NULL);

/* ------------------------------------------------------------------ framing vectors */

static struct flrc_phy_cfg cfg_of_frame(const struct frame_vec *v)
{
	struct flrc_phy_cfg cfg;

	flrc_phy_cfg_default(&cfg, (enum flrc_phy_mode)v->mode, v->mode == 0 ? 260000U : 250000U);
	cfg.sync[0].len = v->sync_len;
	memcpy(cfg.sync[0].word, v->sync, 5);
	cfg.header = v->header;
	cfg.crc = v->crc;
	cfg.whiten = v->whiten;
	cfg.pre_bits = v->pre;
	cfg.length = v->len;
	return cfg;
}

ZTEST(flrc_phy, test_crc)
{
	for (size_t i = 0; i < ARRAY_LEN(crc_vecs); i++) {
		const struct crc_vec *v = &crc_vecs[i];
		unsigned int w = flrc_phy_crc_width((enum flrc_phy_mode)v->mode, v->code);
		uint32_t reg = flrc_phy_crc_bytes((enum flrc_phy_mode)v->mode, v->code, &crc_pool[v->off], v->len);

		zassert_true(w != 0U);
		zassert_equal(reg, v->crc, "vector %zu: %08x != %08x", i, reg, v->crc);
	}
	zassert_equal(flrc_phy_crc_width(FLRC_PHY_MODE_FLRC, 4), 0U);
	zassert_equal(flrc_phy_crc_width(FLRC_PHY_MODE_GFSK, 3), 0U);
}

ZTEST(flrc_phy, test_whitening)
{
	uint8_t st = FLRC_PHY_WHITEN_SEED;

	for (size_t k = 0; k < 8U * sizeof(whiten_bytes); k++) {
		unsigned int want = (whiten_bytes[k / 8U] >> (7U - k % 8U)) & 1U;

		zassert_equal(flrc_phy_whiten_next(&st), want, "bit %zu", k);
	}
}

ZTEST(flrc_phy, test_precode)
{
	static const uint8_t *const f[] = {prec_f_10, prec_f_00, prec_f_01, prec_f_11};
	static const uint8_t alt[] = {1, 0, 0, 1}, inv[] = {0, 0, 1, 1};
	uint8_t out[sizeof(prec_d)];

	for (size_t i = 0; i < ARRAY_LEN(f); i++) {
		flrc_phy_msk_precode(prec_d, sizeof(prec_d), out, alt[i], inv[i]);
		zassert_mem_equal(out, f[i], sizeof(out), "alt %u inv %u", alt[i], inv[i]);
	}
}

ZTEST(flrc_phy, test_frame_bits)
{
	static uint8_t bits[MAXB];

	for (size_t i = 0; i < ARRAY_LEN(frame_vecs); i++) {
		const struct frame_vec *v = &frame_vecs[i];
		struct flrc_phy_cfg cfg = cfg_of_frame(v);
		int n = flrc_phy_data_bits(&cfg, &frame_pay[v->pay_off], v->len, bits, sizeof(bits));

		zassert_equal(n, (int)v->nbits, "frame %zu: %d bits", i, n);
		zassert_mem_equal(bits, &frame_bits[v->bits_off], v->nbits, "frame %zu data bits", i);
		n = flrc_phy_air_bits(&cfg, &frame_pay[v->pay_off], v->len, bits, sizeof(bits));
		zassert_equal(n, (int)v->nbits);
		zassert_mem_equal(bits, &frame_air[v->air_off], v->nbits, "frame %zu air bits", i);
	}
}

ZTEST(flrc_phy, test_cfg_check)
{
	struct flrc_phy_cfg cfg;

	flrc_phy_cfg_default(&cfg, FLRC_PHY_MODE_FLRC, 1300000U);
	zassert_equal(flrc_phy_cfg_check(&cfg), 0);
	cfg.cr = FLRC_PHY_CR_3_4;
	zassert_equal(flrc_phy_cfg_check(&cfg), -ENOTSUP);
	cfg.cr = FLRC_PHY_CR_1_2;
	zassert_equal(flrc_phy_cfg_check(&cfg), -ENOTSUP);
	cfg.cr = FLRC_PHY_CR_1;
	cfg.crc = 4;
	zassert_equal(flrc_phy_cfg_check(&cfg), -EINVAL);
	cfg.crc = 0;
	cfg.rate_hz = 3000000U;
	zassert_equal(flrc_phy_cfg_check(&cfg), -EINVAL);
	flrc_phy_cfg_default(&cfg, FLRC_PHY_MODE_GFSK, 250000U);
	zassert_equal(flrc_phy_cfg_check(&cfg), 0);
	cfg.sync[0].len = 6;
	zassert_equal(flrc_phy_cfg_check(&cfg), -EINVAL);
}

/* ------------------------------------------------------------------ synthetic frames */

struct scen {
	enum flrc_phy_mode mode;
	uint32_t rate, fs;
	double h, bt;
	bool header, whiten;
	uint8_t crc, len, pre;
	double cfo, ppm;  /* carrier offset in Hz, transmit clock offset in ppm */
	double ebn0_db;   /* above 90: no noise */
};

static size_t n_samples;

static struct flrc_phy_cfg rx_cfg(const struct scen *s)
{
	struct flrc_phy_cfg cfg;

	flrc_phy_cfg_default(&cfg, s->mode, s->rate);
	cfg.fs_hz = s->fs;
	cfg.h_q12 = s->mode == FLRC_PHY_MODE_GFSK ? (uint16_t)lrint(s->h * 4096.0) : 0U;
	cfg.header = s->header;
	cfg.crc = s->crc;
	cfg.whiten = s->whiten;
	cfg.length = s->len;
	cfg.pre_bits = s->pre != 0U ? s->pre : 16U;
	cfg.ring_samples = 1024;
	return cfg;
}

/* Render the frame of the payload into iq[], between noise; sets n_samples. */
static void render(const struct scen *s, const uint8_t *payload)
{
	struct flrc_phy_cfg cfg = rx_cfg(s);
	int nb = flrc_phy_air_bits(&cfg, payload, s->len, txbits, sizeof(txbits));
	struct gfsk_modx_cfg mc = {
		.bit_rate_hz = s->rate,
		.sample_rate_hz = (uint32_t)lrint(s->fs * (1.0 + s->ppm * 1e-6)),
		.h = (float)(s->mode == FLRC_PHY_MODE_FLRC ? 0.5 : s->h),
		.bt = (float)s->bt,
		.if_hz = (int32_t)lrint(s->cfo),
		.amp = (int16_t)AMP,
		.nbits = (uint32_t)nb,
	};
	struct gfsk_modx mod;
	double sigma = s->ebn0_db > 90.0 ? 0.0
		: sqrt(AMP * AMP * s->fs / (2.0 * pow(10.0, s->ebn0_db / 10.0) * s->rate));
	size_t nfr, lead = (size_t)((double)LEAD * s->fs / s->rate);

	zassert_true(nb > 0, "air bits %d", nb);
	memset(txbytes, 0, sizeof(txbytes));
	for (int k = 0; k < nb; k++) {
		txbytes[k / 8] |= (uint8_t)(txbits[k] << (7 - k % 8));
	}
	zassert_true(gfsk_modx_init(&mod, &mc, txbytes, ((size_t)nb + 7U) / 8U) > 0);
	nfr = gfsk_modx_render(&mod, frame, MAXN);
	n_samples = lead + nfr + (size_t)((double)NTAIL * s->fs / s->rate);
	zassert_true(n_samples <= MAXN, "buffer %zu", n_samples);
	for (size_t m = 0; m < n_samples; m++) {
		double vi = 0, vq = 0;

		if (m >= lead && m - lead < nfr) {
			vi = frame[m - lead].i;
			vq = frame[m - lead].q;
		}
		if (sigma > 0.0) {
			vi += sigma * test_rng_gauss();
			vq += sigma * test_rng_gauss();
		}
		iq[2U * m] = (int16_t)lrint(vi);
		iq[2U * m + 1U] = (int16_t)lrint(vq);
	}
}

static const uint8_t *test_payload(unsigned int len, unsigned int salt)
{
	static uint8_t p[255];

	for (unsigned int i = 0; i < len; i++) {
		p[i] = (uint8_t)(0x35U * (i + 1U) + salt * 0x6bU + (i * i >> 2));
	}
	return p;
}

/* Receive the scenario, in blocks of @p block samples; returns the frames delivered. */
static size_t receive(const struct scen *s, const uint8_t *payload, size_t block)
{
	struct flrc_phy_cfg cfg = rx_cfg(s);
	int ret;

	test_rng_seed(0x9e3779b97f4a7c15ULL); /* the same noise whatever the block size */
	render(s, payload);
	ret = flrc_phy_init(&rx, &cfg, memory, sizeof(memory), NULL, NULL);
	zassert_equal(ret, 0, "init %d", ret);
	return flrc_phy_decode_buffer(&rx, iq, n_samples, block, got, ARRAY_LEN(got));
}

static void expect_one(const struct scen *s, size_t n, const uint8_t *payload, const char *what)
{
	zassert_equal(n, 1U, "%s: %zu frames (syncs %u, aborted %u)", what, n, rx.stats.syncs, rx.stats.aborted);
	zassert_equal(got[0].len, s->len, "%s: length %u", what, got[0].len);
	zassert_mem_equal(got[0].payload, payload, s->len, "%s: payload", what);
	zassert_true(got[0].crc_ok, "%s: crc %08x vs %08x", what, got[0].crc_rx, got[0].crc_calc);
	zassert_equal(got[0].crc_present, s->crc != 0U);
}

static const uint32_t flrc_rates[] = {1300000, 1040000, 650000, 520000, 325000, 260000};

ZTEST(flrc_phy, test_flrc_rates)
{
	for (size_t i = 0; i < ARRAY_LEN(flrc_rates); i++) {
		for (unsigned int var = 0; var < 2U; var++) {
			struct scen s = {.mode = FLRC_PHY_MODE_FLRC, .rate = flrc_rates[i], .fs = 4000000U,
					 .bt = 0.5, .header = var != 0U, .crc = (uint8_t)(1U + (i % 3U)),
					 .len = 20, .ebn0_db = 99};
			const uint8_t *p = test_payload(s.len, (unsigned int)i);
			char what[48];

			snprintf(what, sizeof(what), "flrc %u hdr %u", s.rate, var);
			expect_one(&s, receive(&s, p, 0), p, what);
			zassert_equal(got[0].header_present, var != 0U);
			if (var) {
				zassert_equal(got[0].header & 0x7FU, s.len, "%s: header", what);
			}
			zassert_within(got[0].rate_hz, s.rate, s.rate / 100U, "%s: rate %u", what, got[0].rate_hz);
		}
	}
}

ZTEST(flrc_phy, test_gfsk_grid)
{
	static const uint32_t rates[] = {250000, 1000000, 2000000};
	static const double hs[] = {0.5, 1.0};

	for (size_t i = 0; i < ARRAY_LEN(rates); i++) {
		for (size_t j = 0; j < ARRAY_LEN(hs); j++) {
			for (unsigned int wh = 0; wh < 2U; wh++) {
				struct scen s = {.mode = FLRC_PHY_MODE_GFSK, .rate = rates[i],
						 .fs = rates[i] >= 2000000U ? 8000000U : 4000000U,
						 .h = hs[j], .bt = 0.5, .header = wh != 0U, .whiten = wh != 0U,
						 .crc = (uint8_t)(1U + wh), .len = 16, .ebn0_db = 99};
				const uint8_t *p = test_payload(s.len, (unsigned int)(i * 4U + j * 2U + wh));
				char what[64];

				snprintf(what, sizeof(what), "gfsk %u h %.1f wh %u", s.rate, s.h, wh);
				expect_one(&s, receive(&s, p, 0), p, what);
			}
		}
	}
}

/* Fixed length frames without CRC, whitened and not. */
ZTEST(flrc_phy, test_gfsk_plain)
{
	for (unsigned int wh = 0; wh < 2U; wh++) {
		struct scen s = {.mode = FLRC_PHY_MODE_GFSK, .rate = 500000, .fs = 4000000, .h = 0.5, .bt = 0.5,
				 .whiten = wh != 0U, .len = 6, .ebn0_db = 99};
		const uint8_t *p = test_payload(s.len, 40U + wh);

		expect_one(&s, receive(&s, p, 0), p, "gfsk plain");
	}
}

ZTEST(flrc_phy, test_impairments)
{
	static const struct scen base[] = {
		{.mode = FLRC_PHY_MODE_FLRC, .rate = 1300000, .fs = 4000000, .bt = 0.5, .header = true, .crc = 3, .len = 24},
		{.mode = FLRC_PHY_MODE_FLRC, .rate = 260000, .fs = 4000000, .bt = 0.5, .crc = 1, .len = 12},
		{.mode = FLRC_PHY_MODE_GFSK, .rate = 1000000, .fs = 4000000, .h = 0.5, .bt = 0.5, .header = true, .crc = 2, .len = 24},
		{.mode = FLRC_PHY_MODE_GFSK, .rate = 250000, .fs = 4000000, .h = 1.0, .bt = 0.5, .whiten = true, .crc = 1, .len = 12},
	};

	for (size_t i = 0; i < ARRAY_LEN(base); i++) {
		static const double cfo_frac[] = {0.0, 0.12, -0.12};
		static const double ppm[] = {0.0, 600.0, -600.0};

		for (size_t k = 0; k < 3U; k++) {
			struct scen s = base[i];
			const uint8_t *p = test_payload(s.len, (unsigned int)(7U * i + k));
			char what[64];

			s.cfo = cfo_frac[k] * s.rate * (i == 2U ? 0.5 : 1.0); /* GFSK 1 Mb/s, h 0.5: half the offset */
			s.ppm = ppm[k];
			s.ebn0_db = 17.0;
			snprintf(what, sizeof(what), "case %zu cfo %.0f ppm %.0f", i, s.cfo, s.ppm);
			expect_one(&s, receive(&s, p, 0), p, what);
			/* clock_ppm is the estimate of the transmitter's clock offset, within a margin. */
			zassert_within(got[0].clock_ppm, (int32_t)s.ppm, 1500, "%s: clock %d", what, got[0].clock_ppm); /* coarse on short frames */
			zassert_within(got[0].cfo_hz, (int32_t)s.cfo, (int32_t)(s.rate / 50U), "%s: cfo %d", what, got[0].cfo_hz);
		}
	}
}

ZTEST(flrc_phy, test_chunks)
{
	static const size_t blocks[] = {1, 3, 64, 100, 777, 5000};
	struct scen s = {.mode = FLRC_PHY_MODE_FLRC, .rate = 650000, .fs = 4000000, .bt = 0.5, .header = true,
			 .crc = 2, .len = 30, .cfo = 20000, .ppm = 80, .ebn0_db = 17};
	struct scen g = {.mode = FLRC_PHY_MODE_GFSK, .rate = 1000000, .fs = 4000000, .h = 0.5, .bt = 0.5,
			 .header = true, .whiten = true, .crc = 2, .len = 30, .cfo = -30000, .ebn0_db = 17};
	const struct scen *sc[] = {&s, &g};

	for (size_t m = 0; m < ARRAY_LEN(sc); m++) {
		const uint8_t *p = test_payload(sc[m]->len, 99U + (unsigned int)m);
		int32_t cfo0 = 0;
		uint64_t sync0 = 0;

		for (size_t b = 0; b < ARRAY_LEN(blocks); b++) {
			expect_one(sc[m], receive(sc[m], p, blocks[b]), p, "chunk");
			if (b == 0U) {
				cfo0 = got[0].cfo_hz;
				sync0 = got[0].sync_sample;
			}
			zassert_equal(got[0].sync_sample, sync0, "block %zu: sync sample", blocks[b]);
			zassert_within(got[0].cfo_hz, cfo0, 200, "block %zu: cfo", blocks[b]);
		}
	}
}

ZTEST(flrc_phy, test_two_frames_and_ring)
{
	struct scen s = {.mode = FLRC_PHY_MODE_GFSK, .rate = 500000, .fs = 4000000, .h = 0.5, .bt = 0.5,
			 .header = true, .crc = 1, .len = 10, .ebn0_db = 99};
	const uint8_t *p = test_payload(s.len, 3U);
	size_t one, off = 0;
	uint8_t pay[10];
	size_t nfr = 0;

	memcpy(pay, p, sizeof(pay));
	render(&s, pay);
	one = n_samples;
	/* the same burst twice, back to back (noise free: the second follows the first's tail) */
	memcpy(&iq[2U * one], iq, 2U * one * sizeof(int16_t));
	n_samples = 2U * one;
	{
		struct flrc_phy_cfg cfg = rx_cfg(&s);

		zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), NULL, NULL), 0);
	}
	/* through the ring: ingest what fits, work between */
	while (off < n_samples) {
		off += flrc_phy_ingest(&rx, &iq[2U * off], MIN(n_samples - off, 300U));
		while (flrc_phy_work(&rx)) {
		}
	}
	flrc_phy_flush(&rx);
	nfr = rx.stats.frames;
	zassert_equal(nfr, 2U, "frames %zu", nfr);
	zassert_equal(rx.stats.crc_bad, 0U);
	zassert_equal(rx.stats.overrun, 0U);
	zassert_true(flrc_phy_slack(&rx) > 0);
}

ZTEST(flrc_phy, test_noise_only)
{
	struct scen s = {.mode = FLRC_PHY_MODE_FLRC, .rate = 1300000, .fs = 4000000, .bt = 0.5, .crc = 1, .len = 6};
	struct flrc_phy_cfg cfg = rx_cfg(&s);
	size_t n = 0;

	zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), NULL, NULL), 0);
	for (size_t m = 0; m < 400000U; m++) {
		iq[2U * (m % 1000U)] = (int16_t)lrint(400.0 * test_rng_gauss());
		iq[2U * (m % 1000U) + 1U] = (int16_t)lrint(400.0 * test_rng_gauss());
		if (m % 1000U == 999U) {
			flrc_phy_feed(&rx, iq, 1000U);
			n++;
		}
	}
	zassert_equal(rx.stats.frames, 0U, "false frames in noise (syncs %u)", rx.stats.syncs);
}

/* ------------------------------------------------------------------ recordings */

static size_t load(const char *name)
{
	char path[256];
	FILE *f;
	size_t n;

	snprintf(path, sizeof(path), "%s/%s", FLRC_TEST_DATA, name);
	f = fopen(path, "rb");
	zassert_not_null(f, "open %s", path);
	n = fread(iq, 2U * sizeof(int16_t), MAXN, f);
	fclose(f);
	return n;
}

ZTEST(flrc_phy, test_recordings)
{
	unsigned int bad = 0;

	for (size_t i = 0; i < ARRAY_LEN(rec_vecs); i++) {
		const struct rec_vec *r = &rec_vecs[i];
		struct flrc_phy_cfg cfg;
		size_t n = load(r->file), nf;

		/* The captures start at most 50 us before the burst, too short for the trigger's noise floor: prepend a noise lead. */
		size_t lead = (size_t)(60U * 4000000U / r->rate);

		memmove(&iq[2U * lead], iq, 2U * n * sizeof(int16_t));
		int64_t head = 0;

		for (size_t m = 0; m < 128U; m++) {
			head += abs(iq[2U * (lead + m)]);
		}
		if (head / 128 < 1000) { /* the capture's own first 128 samples (noise), repeated */
			for (size_t m = 0; m < lead; m++) {
				iq[2U * m] = iq[2U * (lead + m % 128U)];
				iq[2U * m + 1U] = iq[2U * (lead + m % 128U) + 1U];
			}
		} else { /* it starts already at full amplitude: synthetic noise */
			uint32_t lcg = 12345U;

			for (size_t m = 0; m < 2U * lead; m++) {
				lcg = lcg * 1664525U + 1013904223U;
				iq[m] = (int16_t)((int)((lcg >> 16) & 0xFFU) - 128 + (int)((lcg >> 8) & 0x3FU) - 32);
			}
		}
		n += lead;
		flrc_phy_cfg_default(&cfg, (enum flrc_phy_mode)r->mode, r->rate);
		cfg.sync[0].len = r->sync_len;
		memcpy(cfg.sync[0].word, r->sync, 4);
		cfg.header = r->header;
		cfg.crc = r->crc;
		cfg.whiten = r->whiten;
		cfg.length = r->len;
		cfg.ring_samples = 0;
		cfg.in_shift = 3U; /* 31600 to 3950: the power sums fit */
		zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), NULL, NULL), 0, "%s", r->file);
		nf = flrc_phy_decode_buffer(&rx, iq, n, 4000U, got, ARRAY_LEN(got));
		if (nf != 1U || got[0].len != r->len || memcmp(got[0].payload, &rec_pay[r->pay_off], r->len) != 0 ||
		    !got[0].crc_ok) {
			printk("FAILED %s: %zu frames (syncs %u aborted %u)\n", r->file, nf, rx.stats.syncs, rx.stats.aborted);
			bad++;
			continue;
		}
		printk("%s: err %u cfo %d Hz rate %u power %d cdB\n", r->file, got[0].sync_err, got[0].cfo_hz,
		       got[0].rate_hz, got[0].power_cdb);
	}
	zassert_equal(bad, 0U, "%u recordings did not decode", bad);
}
