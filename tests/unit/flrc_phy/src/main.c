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
static uint8_t memory[40960] __aligned(8);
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
	cfg.cr = (enum flrc_phy_cr)v->cr;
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
	zassert_equal(flrc_phy_cfg_check(&cfg), 0);
	cfg.cr = FLRC_PHY_CR_1_2;
	zassert_equal(flrc_phy_cfg_check(&cfg), 0);
	cfg.cr = (enum flrc_phy_cr)3;
	zassert_equal(flrc_phy_cfg_check(&cfg), -EINVAL);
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
	/* the tolerance is at most half of the pattern: a 1 byte GFSK word is a 12 bit pattern (4 preamble bits) */
	flrc_phy_cfg_default(&cfg, FLRC_PHY_MODE_GFSK, 250000U);
	cfg.sync[0].len = 1;
	cfg.sync_tol = 6;
	zassert_equal(flrc_phy_cfg_check(&cfg), 0);
	cfg.sync_tol = 7;
	zassert_equal(flrc_phy_cfg_check(&cfg), -EINVAL);
	zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), NULL, NULL), -EINVAL);
	/* a second slot is checked as well */
	cfg.sync_tol = 3;
	cfg.sync[1].len = 1;
	zassert_equal(flrc_phy_cfg_check(&cfg), 0);
	cfg.sync_tol = 7;
	cfg.sync[0].len = 4;
	zassert_equal(flrc_phy_cfg_check(&cfg), -EINVAL);
	/* the ingest ring is at most 2^28 samples */
	flrc_phy_cfg_default(&cfg, FLRC_PHY_MODE_GFSK, 250000U);
	cfg.ring_samples = 1U << 28;
	zassert_equal(flrc_phy_cfg_check(&cfg), 0);
	cfg.ring_samples = (1U << 28) + 1U;
	zassert_equal(flrc_phy_cfg_check(&cfg), -EINVAL);
	cfg.ring_samples = 0xFFFFFFFFU;
	zassert_equal(flrc_phy_cfg_check(&cfg), -EINVAL);
	/* FLRC with the sync word off keeps the 21 bit marker */
	flrc_phy_cfg_default(&cfg, FLRC_PHY_MODE_FLRC, 1300000U);
	cfg.sync[0].len = 0;
	cfg.sync_tol = 3;
	zassert_equal(flrc_phy_cfg_check(&cfg), 0);
}

/* ------------------------------------------------------------------ synthetic frames */

struct scen {
	enum flrc_phy_mode mode;
	uint32_t rate, fs;
	double h, bt;
	bool header, whiten;
	uint8_t crc, len, pre;
	enum flrc_phy_cr cr; /* FLRC coding rate */
	double cfo, ppm;  /* carrier offset in Hz, transmit clock offset in ppm */
	double ebn0_db;   /* above 90: no noise */
	double amp;       /* signal amplitude, 0: AMP */
	uint8_t slen;     /* sync word bytes, 0: the default word, SYNC_OFF: none (FLRC) */
	uint8_t sw[5];
	/* a second sync word of the receiver (slot 1; slot 0 with swap, the transmitter's then in slot 1) */
	uint8_t xlen;
	uint8_t xw[5];
	bool swap;
};

#define SYNC_OFF 0xFFU

static size_t n_samples;

static struct flrc_phy_cfg rx_cfg(const struct scen *s)
{
	struct flrc_phy_cfg cfg;

	flrc_phy_cfg_default(&cfg, s->mode, s->rate);
	cfg.fs_hz = s->fs;
	cfg.h_q12 = s->mode == FLRC_PHY_MODE_GFSK ? (uint16_t)lrint(s->h * 4096.0) : 0U;
	cfg.header = s->header;
	cfg.crc = s->crc;
	cfg.cr = s->cr;
	cfg.whiten = s->whiten;
	cfg.length = s->len;
	cfg.pre_bits = s->pre != 0U ? s->pre : 16U;
	cfg.ring_samples = 1024;
	if (s->slen == SYNC_OFF) {
		cfg.sync[0].len = 0;
	} else if (s->slen != 0U) {
		cfg.sync[0].len = s->slen;
		memcpy(cfg.sync[0].word, s->sw, 5);
	}
	if (s->xlen != 0U) {
		struct flrc_phy_sync x = {.len = s->xlen};

		memcpy(x.word, s->xw, 5);
		cfg.sync[1] = s->swap ? cfg.sync[0] : x;
		cfg.sync[0] = s->swap ? x : cfg.sync[0];
	}
	return cfg;
}

/* The bits on air of the frame of the payload (the transmitter's word in slot 0, or slot 1 with swap). */
static int scen_bits(const struct scen *s, const uint8_t *payload, uint8_t *bits, size_t cap)
{
	struct flrc_phy_cfg cfg = rx_cfg(s);

	if (s->xlen != 0U && s->swap) { /* the transmitter sends the word the receiver has in slot 1 */
		cfg.sync[0] = cfg.sync[1];
	}
	return flrc_phy_air_bits(&cfg, payload, s->len, bits, cap);
}

/* Render the txbits[0..nb) into iq[], between noise; sets n_samples. */
static void render_bits(const struct scen *s, int nb)
{
	struct gfsk_modx_cfg mc = {
		.bit_rate_hz = s->rate,
		.sample_rate_hz = (uint32_t)lrint(s->fs * (1.0 + s->ppm * 1e-6)),
		.h = (float)(s->mode == FLRC_PHY_MODE_FLRC ? 0.5 : s->h),
		.bt = (float)s->bt,
		.if_hz = (int32_t)lrint(s->cfo),
		.amp = (int16_t)(s->amp > 0.0 ? s->amp : AMP),
		.nbits = (uint32_t)nb,
	};
	struct gfsk_modx mod;
	double amp = s->amp > 0.0 ? s->amp : AMP;
	double sigma = s->ebn0_db > 90.0 ? 0.0
		: sqrt(amp * amp * s->fs / (2.0 * pow(10.0, s->ebn0_db / 10.0) * s->rate));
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
		/* A front end clips; the cast alone would wrap. */
		iq[2U * m] = (int16_t)CLAMP(lrint(vi), -32768L, 32767L);
		iq[2U * m + 1U] = (int16_t)CLAMP(lrint(vq), -32768L, 32767L);
	}
}

/* Render the frame of the payload into iq[], between noise; sets n_samples. */
static void render(const struct scen *s, const uint8_t *payload)
{
	render_bits(s, scen_bits(s, payload, txbits, sizeof(txbits)));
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

			s.cfo = cfo_frac[k] * s.rate;
			s.ppm = ppm[k];
			s.ebn0_db = 17.0;
			snprintf(what, sizeof(what), "case %zu cfo %.0f ppm %.0f", i, s.cfo, s.ppm);
			expect_one(&s, receive(&s, p, 0), p, what);
			/* The estimate of a 20 to 40 byte frame is a mean over a few hundred noisy symbols: it is held
			 * to 1500 ppm of the offset (the loop's cap is 1465 ppm), test_clock holds a long frame to 20%. */
			zassert_within(got[0].clock_ppm, (int32_t)s.ppm, 1500, "%s: clock %d", what, got[0].clock_ppm);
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
		int32_t cfo0 = 0, ppm0 = 0, pw0 = 0;
		uint64_t sync0 = 0;

		for (size_t b = 0; b < ARRAY_LEN(blocks); b++) {
			expect_one(sc[m], receive(sc[m], p, blocks[b]), p, "chunk");
			if (b == 0U) {
				cfo0 = got[0].cfo_hz;
				ppm0 = got[0].clock_ppm;
				pw0 = got[0].power_cdb;
				sync0 = got[0].sync_sample;
			}
			zassert_equal(got[0].sync_sample, sync0, "block %zu: sync sample", blocks[b]);
			zassert_equal(got[0].cfo_hz, cfo0, "block %zu: cfo", blocks[b]);
			zassert_equal(got[0].clock_ppm, ppm0, "block %zu: clock", blocks[b]);
			zassert_equal(got[0].power_cdb, pw0, "block %zu: power", blocks[b]);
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
	zassert_true(2U * one <= MAXN, "buffer");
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

		zassert_true(lead + n <= MAXN, "%s: %zu + %zu samples", r->file, lead, n);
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
		cfg.in_shift = 0U;
		zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), NULL, NULL), 0, "%s", r->file);
		nf = flrc_phy_decode_buffer(&rx, iq, n, 4000U, got, ARRAY_LEN(got));
		if (nf != 1U || got[0].len != r->len || memcmp(got[0].payload, &rec_pay[r->pay_off], r->len) != 0 ||
		    !got[0].crc_ok) {
			printk("FAILED %s: %zu frames (syncs %u aborted %u)\n", r->file, nf, rx.stats.syncs, rx.stats.aborted);
			bad++;
			continue;
		}
		printk("%s: err %u cfo %d Hz (reference %d) rate %u power %d cdB\n", r->file, got[0].sync_err,
		       got[0].cfo_hz, r->cfo_hz, got[0].rate_hz, got[0].power_cdb);
		/* The reference fits the burst's whole waveform, the receiver the marker and sync bits:
		 * measured differences are up to 750 Hz (0.3% of the bit rate), so 1000 Hz. */
		if (abs(got[0].cfo_hz - r->cfo_hz) > 1000) {
			printk("CFO %s: %d Hz, reference %d Hz\n", r->file, got[0].cfo_hz, r->cfo_hz);
			bad++;
		}
	}
	zassert_equal(bad, 0U, "%u recordings did not decode", bad);
}

/* The limiter and the power floor must not care about the signal level (in_shift 0). */
ZTEST(flrc_phy, test_amplitude)
{
	static const double amps[] = {300, 1000, 3000, 10000, 20000, 31000};
	static const struct scen base[] = {
		{.mode = FLRC_PHY_MODE_FLRC, .rate = 650000, .fs = 4000000, .bt = 0.5, .header = true,
		 .crc = 2, .len = 24},
		{.mode = FLRC_PHY_MODE_GFSK, .rate = 1000000, .fs = 4000000, .h = 0.5, .bt = 0.5,
		 .header = true, .crc = 2, .len = 24},
	};

	for (size_t i = 0; i < ARRAY_LEN(base); i++) {
		for (size_t a = 0; a < ARRAY_LEN(amps); a++) {
			struct scen s = base[i];
			const uint8_t *p = test_payload(s.len, 9);
			size_t n;
			char what[48];

			s.amp = amps[a];
			s.ebn0_db = 20.0;
			n = receive(&s, p, 0);
			snprintf(what, sizeof(what), "mode %d amp %.0f", (int)s.mode, s.amp);
			expect_one(&s, n, p, what);
		}
	}
}

/* ------------------------------------------------------------------ sync words, preambles, clock */

static void run_variants(const struct scen *v, size_t nv, const char *tag)
{
	for (size_t i = 0; i < nv; i++) {
		struct scen s = v[i];
		const uint8_t *p = test_payload(s.len, 60U + (unsigned int)i);
		char what[48];

		snprintf(what, sizeof(what), "%s %zu", tag, i);
		expect_one(&s, receive(&s, p, 0), p, what);
	}
}

ZTEST(flrc_phy, test_gfsk_sync_pre)
{
	static const struct scen v[] = {
		{.mode = FLRC_PHY_MODE_GFSK, .rate = 500000, .fs = 4000000, .h = 0.5, .bt = 0.5, .header = true, .crc = 2,
		 .len = 20, .ebn0_db = 17, .slen = 1, .sw = {0xD3}},
		/* words the preamble's alternation (with the 0101 tail) comes within the default tolerance 3 of, or
		 * reproduces: the tolerance is lowered (0xD3, 0xAA, 0x5557) or the last match of the run taken (0x55) */
		{.mode = FLRC_PHY_MODE_GFSK, .rate = 500000, .fs = 4000000, .h = 0.5, .bt = 0.5, .header = true, .crc = 2,
		 .len = 20, .ebn0_db = 17, .slen = 1, .sw = {0x55}},
		{.mode = FLRC_PHY_MODE_GFSK, .rate = 500000, .fs = 4000000, .h = 0.5, .bt = 0.5, .header = true, .crc = 2,
		 .len = 20, .ebn0_db = 17, .slen = 1, .sw = {0xAA}},
		{.mode = FLRC_PHY_MODE_GFSK, .rate = 500000, .fs = 4000000, .h = 0.5, .bt = 0.5, .header = true, .crc = 2,
		 .len = 20, .ebn0_db = 17, .slen = 2, .sw = {0x55, 0x57}},
		{.mode = FLRC_PHY_MODE_GFSK, .rate = 1000000, .fs = 4000000, .h = 0.5, .bt = 0.5, .header = true, .crc = 1,
		 .len = 20, .ebn0_db = 17, .slen = 2, .sw = {0x55, 0x55}, .pre = 16},
		{.mode = FLRC_PHY_MODE_GFSK, .rate = 500000, .fs = 4000000, .h = 0.5, .bt = 0.5, .header = true, .crc = 2,
		 .len = 20, .ebn0_db = 17, .slen = 2, .sw = {0xD3, 0x91}, .pre = 8},
		{.mode = FLRC_PHY_MODE_GFSK, .rate = 1000000, .fs = 4000000, .h = 0.5, .bt = 0.5, .header = true,
		 .whiten = true, .crc = 1, .len = 20, .ebn0_db = 17, .slen = 2, .sw = {0xD3, 0x91}, .pre = 32},
		{.mode = FLRC_PHY_MODE_GFSK, .rate = 1000000, .fs = 4000000, .h = 0.5, .bt = 0.5, .crc = 1, .len = 20,
		 .ebn0_db = 17, .slen = 1, .sw = {0x2D}, .pre = 8, .cfo = 60000},
		{.mode = FLRC_PHY_MODE_GFSK, .rate = 1000000, .fs = 4000000, .h = 0.5, .bt = 0.5, .header = true, .crc = 2,
		 .len = 20, .ebn0_db = 17, .pre = 32, .cfo = -120000},
		{.mode = FLRC_PHY_MODE_GFSK, .rate = 1000000, .fs = 4000000, .h = 0.5, .bt = 0.5, .header = true, .crc = 2,
		 .len = 20, .ebn0_db = 17, .pre = 8, .cfo = 120000},
	};

	run_variants(v, ARRAY_LEN(v), "gfsk sync/pre");
}

ZTEST(flrc_phy, test_flrc_sync_pre)
{
	static const struct scen v[] = {
		/* sync word off: the 21 bit preamble is the marker, the CRC covers header and payload only */
		{.mode = FLRC_PHY_MODE_FLRC, .rate = 650000, .fs = 4000000, .bt = 0.5, .header = true, .crc = 2,
		 .len = 20, .ebn0_db = 17, .slen = SYNC_OFF},
		{.mode = FLRC_PHY_MODE_FLRC, .rate = 1300000, .fs = 4000000, .bt = 0.5, .crc = 3, .len = 20,
		 .ebn0_db = 17, .slen = SYNC_OFF, .pre = 32},
		{.mode = FLRC_PHY_MODE_FLRC, .rate = 650000, .fs = 4000000, .bt = 0.5, .header = true, .crc = 1,
		 .len = 20, .ebn0_db = 17, .slen = SYNC_OFF, .pre = 8, .cfo = 60000},
		{.mode = FLRC_PHY_MODE_FLRC, .rate = 650000, .fs = 4000000, .bt = 0.5, .header = true, .crc = 2,
		 .len = 20, .ebn0_db = 17, .pre = 8, .cfo = 60000},
		{.mode = FLRC_PHY_MODE_FLRC, .rate = 650000, .fs = 4000000, .bt = 0.5, .header = true, .crc = 2,
		 .len = 20, .ebn0_db = 17, .pre = 32, .cfo = -60000},
		{.mode = FLRC_PHY_MODE_FLRC, .rate = 650000, .fs = 4000000, .bt = 0.5, .header = true, .crc = 2,
		 .len = 20, .ebn0_db = 17, .slen = 4, .sw = {0x12, 0x34, 0x56, 0x78}},
	};

	run_variants(v, ARRAY_LEN(v), "flrc sync/pre");
}

/* ------------------------------------------------------------------ words the preamble can reproduce */

#define GS(r, ...) .mode = FLRC_PHY_MODE_GFSK, .rate = (r), .fs = 4000000, .h = 0.5, .bt = 0.5, __VA_ARGS__

/* The expected tolerances are those of flrc_phy_sync_tol(): (distance - 1) / 2 at most. */
ZTEST(flrc_phy, test_sync_tol_values)
{
	static const struct {
		uint8_t len, w[2];
		uint8_t tol;
	} v[] = {
		{1, {0xD3}, 0}, {1, {0x55}, 0}, {1, {0xAA}, 0}, {2, {0x55, 0x57}, 0}, {1, {0x2D}, 1},
	};

	for (size_t i = 0; i < ARRAY_LEN(v); i++) {
		struct flrc_phy_cfg cfg;

		flrc_phy_cfg_default(&cfg, FLRC_PHY_MODE_GFSK, 500000U);
		cfg.sync[0].len = v[i].len;
		memcpy(cfg.sync[0].word, v[i].w, 2);
		zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), NULL, NULL), 0);
		zassert_equal(flrc_phy_sync_tol(&rx, 0), v[i].tol, "word %zu: tol %u", i, flrc_phy_sync_tol(&rx, 0));
		zassert_equal(flrc_phy_sync_tol(&rx, 1), 0U); /* an unused slot */
		zassert_equal(flrc_phy_sync_tol(&rx, 9), 0U);
	}
}

/* The search tolerance (widened beyond cfg.sync_tol) stays below the distance to a window of the
 * preamble: a word at distance 7 with tolerance 3 must not be searched at 8, it would match every
 * preamble. */
ZTEST(flrc_phy, test_search_tol_below_distance)
{
	unsigned int at_seven = 0;

	for (unsigned int w = 0; w < 65536U; w += 3U) {
		struct flrc_phy_cfg cfg;

		flrc_phy_cfg_default(&cfg, FLRC_PHY_MODE_GFSK, 500000U);
		cfg.sync[0].len = 2;
		cfg.sync[0].word[0] = (uint8_t)(w >> 8);
		cfg.sync[0].word[1] = (uint8_t)w;
		cfg.sync_tol = 3;
		zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), NULL, NULL), 0);
		zassert_true(rx.sync.slot[0].max_err <= MAX(rx.reach[0], rx.tol[0]),
			     "word %02x: search %u reach %u", w, rx.sync.slot[0].max_err,
			     rx.reach[0]);
		if (rx.reach[0] == 6U &&
		    rx.tol[0] == 3U) { /* distance 7, widened to 8 without the cap */
			zassert_equal(rx.sync.slot[0].max_err, 6U, "word %02x searched at %u", w,
				      rx.sync.slot[0].max_err);
			at_seven++;
		}
	}
	zassert_true(at_seven > 0U, "no word at distance 7");
}

/* A sync word the preamble reproduces in the opposite phase: the true one comes 24 bits after the last
 * look-alike (3 bytes of 0xAA behind 26 to 32 bits of preamble). */
ZTEST(flrc_phy, test_sync_aaaaaa)
{
	for (unsigned int pre = 26; pre <= 32U; pre += 2U) {
		for (unsigned int hdr = 0; hdr < 2U; hdr++) {
			struct scen s = {GS(500000, .header = hdr != 0U, .crc = 2, .len = 20, .ebn0_db = 17,
					   .slen = 3, .sw = {0xAA, 0xAA, 0xAA}, .pre = (uint8_t)pre)};
			const uint8_t *p = test_payload(s.len, 90U + pre);
			char what[48];

			snprintf(what, sizeof(what), "aaaaaa pre %u hdr %u", pre, hdr);
			expect_one(&s, receive(&s, p, 0), p, what);
			zassert_equal(rx.stats.syncs, 1U, "%s: %u syncs", what, rx.stats.syncs);
		}
	}
}

/* Header or payload bits that continue the alternation after the word 0x55: the frame must not start late. */
ZTEST(flrc_phy, test_sync_55_continued)
{
	static const uint8_t len[] = {64, 100, 20, 127};

	for (size_t i = 0; i < ARRAY_LEN(len); i++) { /* header bits 0, 1 for lengths 64 to 127 */
		struct scen s = {GS(500000, .header = true, .crc = 2, .len = len[i], .ebn0_db = 20, .slen = 1,
				   .sw = {0x55})};
		const uint8_t *p = test_payload(s.len, 100U + (unsigned int)i);
		char what[48];

		snprintf(what, sizeof(what), "55 hdr len %u", len[i]);
		expect_one(&s, receive(&s, p, 0), p, what);
		zassert_equal(rx.stats.syncs, 1U, "%s: %u syncs", what, rx.stats.syncs);
	}
	for (unsigned int first = 0; first < 3U; first++) { /* no header: the first byte 0x55, 0x7F, 0x2A */
		static const uint8_t b[] = {0x55, 0x7F, 0x2A};
		struct scen s = {GS(500000, .crc = 2, .len = 20, .ebn0_db = 20, .slen = 1, .sw = {0x55})};
		uint8_t p[20];
		char what[48];

		memcpy(p, test_payload(s.len, 110U + first), sizeof(p));
		p[0] = b[first];
		snprintf(what, sizeof(what), "55 no hdr first %02x", b[first]);
		expect_one(&s, receive(&s, p, 0), p, what);
	}
	/* whitened header (the bits depend on the seed) */
	for (size_t i = 0; i < 2U; i++) {
		struct scen s = {GS(500000, .header = true, .whiten = true, .crc = 1, .len = len[i], .ebn0_db = 20,
				   .slen = 1, .sw = {0x55})};
		const uint8_t *p = test_payload(s.len, 120U + (unsigned int)i);

		expect_one(&s, receive(&s, p, 0), p, "55 whitened");
	}
}

/* An ambiguous slot does not block the others, and a word of the other slot is found in the same symbol. */
ZTEST(flrc_phy, test_sync_two_slots)
{
	static const uint8_t dflt[4] = {0x2D, 0xD4, 0x2D, 0xD4};

	for (unsigned int swap = 0; swap < 2U; swap++) {
		for (unsigned int word = 0; word < 2U; word++) { /* send 0x55, or the default word */
			struct scen s = {GS(500000, .header = true, .crc = 2, .len = 20, .ebn0_db = 20)};
			const uint8_t *p = test_payload(s.len, 130U + word);
			char what[48];

			if (word == 0U) { /* the transmitter: 0x55 */
				s.slen = 1;
				s.sw[0] = 0x55;
				s.xlen = 4;
				memcpy(s.xw, dflt, 4);
			} else { /* the transmitter: the default word; the receiver's other word is 0x55 */
				s.slen = 4;
				memcpy(s.sw, dflt, 4);
				s.xlen = 1;
				s.xw[0] = 0x55;
			}
			s.swap = swap != 0U; /* the 0x55 slot first or second */
			snprintf(what, sizeof(what), "two slots swap %u word %u", swap, word);
			expect_one(&s, receive(&s, p, 0), p, what);
			zassert_equal(got[0].sync_slot, swap != 0U ? 1U : 0U, "%s: slot", what);
		}
	}
}

/* Near the preamble, at low SNR (Eb/N0 10 dB: many frames fail their CRC): the words the preamble comes
 * close to must not start more frames than the bursts sent, out of noise and preamble, than the default
 * word does. */
ZTEST(flrc_phy, test_sync_false_rate)
{
	static const struct {
		uint8_t len, w[4];
	} words[] = {{4, {0x2D, 0xD4, 0x2D, 0xD4}}, {1, {0x55}}, {1, {0xD3}}, {1, {0xAA}}, {2, {0x55, 0x57}}};
	unsigned int extra[ARRAY_LEN(words)];

	for (size_t w = 0; w < ARRAY_LEN(words); w++) {
		extra[w] = 0;
		for (unsigned int k = 0; k < 8U; k++) {
			struct scen s = {GS(500000, .header = true, .crc = 2, .len = 12, .ebn0_db = 10, .pre = 32)};
			const uint8_t *p = test_payload(s.len, 140U + k);
			struct flrc_phy_cfg cfg;

			s.slen = words[w].len;
			memcpy(s.sw, words[w].w, words[w].len);
			cfg = rx_cfg(&s);
			test_rng_seed(0x5151ULL + k);
			render(&s, p);
			zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), NULL, NULL), 0);
			(void)flrc_phy_decode_buffer(&rx, iq, n_samples, 0, got, ARRAY_LEN(got));
			extra[w] += rx.stats.syncs > 1U ? rx.stats.syncs - 1U : 0U; /* syncs beyond the burst's own */
		}
	}
	for (size_t w = 1; w < ARRAY_LEN(words); w++) {
		zassert_true(extra[w] <= extra[0], "word %zu: %u extra syncs, default word %u", w, extra[w], extra[0]);
	}
}

/* Two slots whose words differ by one bit: a frame of one is never credited to the other (the tolerance goes
 * to 0), whatever the order of the slots; in FLRC the CRC covers the word, so a wrong slot also fails the CRC. */
ZTEST(flrc_phy, test_sync_close_slots)
{
	static const uint8_t g[2][4] = {{0x2D, 0xD4, 0x2D, 0xD4}, {0x2D, 0xD4, 0x2D, 0xD5}};
	static const uint8_t f[2][4] = {{0x8C, 0x43, 0x2E, 0x8C}, {0x8C, 0x43, 0x2E, 0x8D}};

	for (unsigned int flrc = 0; flrc < 2U; flrc++) {
		for (unsigned int send = 0; send < 2U; send++) {
			for (unsigned int swap = 0; swap < 2U; swap++) {
				struct scen s = flrc != 0U ?
					(struct scen){.mode = FLRC_PHY_MODE_FLRC, .rate = 650000, .fs = 4000000, .bt = 0.5,
						      .header = true, .crc = 2, .len = 20, .ebn0_db = 20, .slen = 4,
						      .xlen = 4} :
					(struct scen){GS(500000, .header = true, .crc = 2, .len = 20, .ebn0_db = 20,
							 .slen = 4, .xlen = 4)};
				const uint8_t(*w)[4] = flrc != 0U ? f : g;
				const uint8_t *p = test_payload(s.len, 150U + send);
				struct flrc_phy_cfg cfg;
				char what[48];

				memcpy(s.sw, w[send], 4); /* the transmitter's word, in slot 0 (swap: slot 1) */
				memcpy(s.xw, w[1U - send], 4);
				s.swap = swap != 0U;
				snprintf(what, sizeof(what), "close %s send %u swap %u", flrc != 0U ? "flrc" : "gfsk", send, swap);
				cfg = rx_cfg(&s);
				zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), NULL, NULL), 0);
				zassert_equal(flrc_phy_sync_tol(&rx, 0), 0U, "%s: tol 0 %u", what, flrc_phy_sync_tol(&rx, 0));
				zassert_equal(flrc_phy_sync_tol(&rx, 1), 0U, "%s: tol 1 %u", what, flrc_phy_sync_tol(&rx, 1));
				expect_one(&s, receive(&s, p, 0), p, what);
				zassert_equal(got[0].sync_slot, swap != 0U ? 1U : 0U, "%s: slot %u", what, got[0].sync_slot);
				zassert_equal(got[0].sync_err, 0U, "%s: sync errors", what);
			}
		}
	}
}

/* The frame of @p s with its payload @p p, and what a report of it should say. */
static void expect_late(const struct scen *s, const uint8_t *p, const char *what, int *end_err, int32_t *cfo)
{
	uint8_t bits[MAXB];
	int nb = scen_bits(s, p, bits, sizeof(bits));
	double spb = (double)s->fs / (double)s->rate;
	double lead = floor((double)LEAD * s->fs / s->rate);

	expect_one(s, receive(s, p, 0), p, what);
	*end_err = (int)lrint((double)got[0].end_sample - (lead + nb * spb));
	*cfo = got[0].cfo_hz;
}

/*
 * More candidates than the list holds: the alternation continues through the first payload bytes (0x55),
 * behind the word 0x55 (and its preamble): the true end must be among the candidates kept. The frame is
 * found, and a frame decoded again from the record reports the stamp and the offsets of its own end.
 */
ZTEST(flrc_phy, test_sync_cand_overflow)
{
	uint8_t p[255];
	struct scen s = {GS(500000, .crc = 2, .len = 20, .ebn0_db = 20, .slen = 1, .sw = {0x55}, .pre = 32,
			    .cfo = 30000)};
	struct scen ref = {GS(500000, .crc = 2, .len = 20, .ebn0_db = 20, .pre = 32, .cfo = 30000)};
	int e0, e1;
	int32_t c0, c1;

	memcpy(p, test_payload(20, 160U), 20);
	memcpy(p, "\x55\x55", 2); /* the reviewer's case: 55 55 */
	expect_one(&s, receive(&s, p, 0), p, "55 55 no header");
	memset(p, 0x55, 20); /* the alternation runs through the whole payload */
	expect_late(&s, p, "55 x20", &e0, &c0);
	expect_late(&ref, p, "default word", &e1, &c1);
	zassert_true(abs(e0 - e1) <= 12, "end sample off by %d against %d", e0, e1);
	zassert_true(abs(c0 - 30000) < 6000 && abs(c0 - c1) < 6000, "cfo %d, default word %d", c0, c1);
	{ /* a header (length 85 reads 0 1010 1010) and a payload of 0x55 */
		struct scen h = {GS(500000, .header = true, .crc = 2, .len = 85, .ebn0_db = 20, .slen = 1,
				    .sw = {0x55}, .pre = 32)};

		memset(p, 0x55, sizeof(p));
		expect_one(&h, receive(&h, p, 0), p, "55 header len 85");
		h.crc = 1;
		h.len = 20;
		expect_one(&h, receive(&h, p, 0), p, "55 header len 20 payload 55");
	}
}

/* A frame that fails its CRC from the first candidate, and the next frame in the same burst (no gap). */
ZTEST(flrc_phy, test_sync_alt_two_frames)
{
	struct scen s = {GS(500000, .crc = 2, .len = 20, .ebn0_db = 20, .slen = 1, .sw = {0x55}, .pre = 32)};
	uint8_t p1[20], p2[20];
	int n1, n2;

	memcpy(p1, test_payload(20, 170U), 20);
	memcpy(p1, "\x55\x55", 2);
	memcpy(p2, test_payload(20, 171U), 20);
	memcpy(p2, "\x55\x55", 2);
	n1 = scen_bits(&s, p1, txbits, sizeof(txbits));
	n2 = scen_bits(&s, p2, txbits + n1, sizeof(txbits) - (size_t)n1);
	zassert_true(n1 > 0 && n2 > 0);
	test_rng_seed(0x7777ULL);
	render_bits(&s, n1 + n2);
	{
		struct flrc_phy_cfg cfg = rx_cfg(&s);
		size_t n;

		zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), NULL, NULL), 0);
		n = flrc_phy_decode_buffer(&rx, iq, n_samples, 0, got, ARRAY_LEN(got));
		zassert_equal(n, 2U, "%zu frames (syncs %u, aborted %u)", n, rx.stats.syncs, rx.stats.aborted);
		zassert_true(got[0].crc_ok && got[1].crc_ok);
		zassert_mem_equal(got[0].payload, p1, 20);
		zassert_mem_equal(got[1].payload, p2, 20);
		zassert_true(got[1].end_sample > got[0].end_sample);
	}
}

/* A near word at the burst's end does not count a sync that is not one (a pending run of another slot). */
ZTEST(flrc_phy, test_sync_forced_judge)
{
	struct scen s = {GS(500000, .header = true, .crc = 2, .len = 12, .ebn0_db = 20, .slen = 4,
			    .sw = {0x2D, 0xD4, 0x2D, 0xD4}, .xlen = 1, .xw = {0x55})};
	const uint8_t *p = test_payload(s.len, 190U);

	expect_one(&s, receive(&s, p, 0), p, "near slot beside the default");
	zassert_equal(rx.stats.syncs, 1U, "%u syncs", rx.stats.syncs);
	zassert_equal(rx.stats.aborted, 0U, "%u aborted", rx.stats.aborted);
}

ZTEST(flrc_phy, test_fe_attach_checks)
{
	static int16_t ring_mem[16];
	static struct flrc_phy_ring r;
	struct flrc_phy_cfg cfg;

	flrc_phy_cfg_default(&cfg, FLRC_PHY_MODE_GFSK, 500000U);
	zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), NULL, NULL), 0);
	zassert_equal(flrc_phy_fe_attach(&rx, &r, ring_mem, 0U), -EINVAL);
	zassert_equal(flrc_phy_fe_attach(&rx, &r, ring_mem, 3U), -EINVAL);
	zassert_equal(flrc_phy_fe_attach(&rx, &r, ring_mem, 1U << 29), -EINVAL);
	zassert_equal(flrc_phy_fe_attach(&rx, NULL, ring_mem, 8U), -EINVAL);
	zassert_equal(flrc_phy_fe_attach(&rx, &r, NULL, 8U), -EINVAL);
	zassert_equal(flrc_phy_fe_attach(&rx, &r, ring_mem, 8U), 0);
	flrc_phy_fe_detach(&rx);
}

/* The timing loop's clock estimate (gfsk_d2_clock_ppm(): the mean of the loop's frequency term over the
 * frame, then a running average of 256 symbols) on a 127 byte frame: within 20% of the transmit clock
 * offset at 300 and 1000 ppm, near zero for none. The loop's frequency term is limited to 1465 ppm, which
 * is also the most the estimate can report. */
ZTEST(flrc_phy, test_clock)
{
	static const double ppm[] = {-1000.0, -300.0, 0.0, 300.0, 1000.0};

	for (size_t m = 0; m < 2U; m++) {
		for (size_t k = 0; k < ARRAY_LEN(ppm); k++) {
			struct scen s = {.mode = m == 0U ? FLRC_PHY_MODE_FLRC : FLRC_PHY_MODE_GFSK, .rate = 500000,
					 .fs = 4000000, .h = 0.5, .bt = 0.5, .header = true, .crc = 2, .len = 127,
					 .ebn0_db = 20, .ppm = ppm[k]};
			const uint8_t *p = test_payload(s.len, 70U);
			int32_t c;

			expect_one(&s, receive(&s, p, 0), p, "clock");
			c = got[0].clock_ppm;
			/* the bit rate follows: the nominal one stretched by the clock offset */
			zassert_within((int32_t)got[0].rate_hz, (int32_t)lrint(500000.0 / (1.0 + c * 1e-6)), 1,
				       "mode %zu set %.0f: rate %u", m, ppm[k], got[0].rate_hz);
			zassert_within((int32_t)got[0].rate_hz, (int32_t)lrint(500000.0 / (1.0 + ppm[k] * 1e-6)),
				       (int32_t)(500000.0 * (fabs(ppm[k]) * 0.2 + 120.0) * 1e-6) + 1, "mode %zu rate", m);
			zassert_within(c, (int32_t)ppm[k], ppm[k] == 0.0 ? 120 : (int32_t)(fabs(ppm[k]) * 0.2),
				       "mode %zu set %.0f: %d", m, ppm[k], c);
		}
	}
}

/* ------------------------------------------------------------------ live producer API */

#define NREF 8U
static struct flrc_phy_frame ref[NREF], live[NREF];
static unsigned int n_live;
static unsigned int n_yield;

static void live_cb(const struct flrc_phy_frame *f, void *user)
{
	ARG_UNUSED(user);
	if (n_live < NREF) {
		live[n_live] = *f;
	}
	n_live++;
}

static void yield_cb(void *ctx)
{
	ARG_UNUSED(ctx);
	n_yield++;
}

static void same_frames(unsigned int n, const char *what)
{
	zassert_equal(n_live, n, "%s: %u frames, expected %u", what, n_live, n);
	for (unsigned int i = 0; i < n; i++) {
		zassert_equal(live[i].len, ref[i].len, "%s %u", what, i);
		zassert_mem_equal(live[i].payload, ref[i].payload, ref[i].len, "%s %u payload", what, i);
		zassert_equal(live[i].crc_ok, ref[i].crc_ok);
		zassert_equal(live[i].cfo_hz, ref[i].cfo_hz, "%s %u: cfo %d vs %d", what, i, live[i].cfo_hz, ref[i].cfo_hz);
		zassert_equal(live[i].clock_ppm, ref[i].clock_ppm, "%s %u clock", what, i);
		zassert_equal(live[i].power_cdb, ref[i].power_cdb, "%s %u power", what, i);
		zassert_equal(live[i].sync_sample, ref[i].sync_sample, "%s %u sync sample", what, i);
		zassert_equal(live[i].end_sample, ref[i].end_sample, "%s %u end sample", what, i);
		zassert_equal(live[i].sync_err, ref[i].sync_err);
	}
}

/* Producer in uneven pieces, the consumer drains it in between (pump or work). */
static void live_run(struct flrc_phy *r, bool use_pump)
{
	static const size_t piece[] = {1, 37, 300, 64, 999, 5, 640};
	size_t off = 0, k = 0;

	n_live = 0;
	while (off < n_samples) {
		size_t n = MIN(n_samples - off, piece[k++ % ARRAY_LEN(piece)]);
		uint32_t put = flrc_phy_fe_produce(r, &iq[2U * off], (uint32_t)n);

		zassert_equal(put, n, "ring dropped %zu of %zu", n - put, n);
		off += n;
		if (use_pump) {
			(void)flrc_phy_pump(r, 1000000U);
		} else {
			while (flrc_phy_work(r)) {
			}
		}
	}
	flrc_phy_flush(r);
}

ZTEST(flrc_phy, test_live_equals_feed)
{
	struct scen s = {.mode = FLRC_PHY_MODE_FLRC, .rate = 650000, .fs = 4000000, .bt = 0.5, .header = true, .crc = 2,
			 .len = 40, .ebn0_db = 16, .cfo = 25000, .ppm = 150};
	const uint8_t *p = test_payload(s.len, 5U);
	struct flrc_phy_cfg cfg = rx_cfg(&s);
	size_t nref, hot, ringb, one;
	static uint8_t hotmem[8192] __aligned(16), ringmem[8192] __aligned(16);
	static int16_t extring[2048 * 2];
	static struct flrc_phy_ring ext;

	test_rng_seed(0x1234567ULL);
	render(&s, p);
	one = n_samples;
	/* a second burst, with a different carrier offset and noise, after the first */
	zassert_true(2U * one <= MAXN);
	memcpy(&iq[2U * one], iq, 2U * one * sizeof(int16_t)); /* same burst again */
	n_samples = 2U * one;
	cfg.ring_samples = 1024; /* smaller than one burst: the ring wraps many times */

	zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), NULL, NULL), 0);
	nref = flrc_phy_decode_buffer(&rx, iq, n_samples, 0, ref, NREF);
	zassert_equal(nref, 2U, "feed: %zu frames", nref);
	zassert_true(ref[0].crc_ok && ref[1].crc_ok);

	/* 1: the receiver's own ring, ingest/work */
	zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), live_cb, NULL), 0);
	live_run(&rx, false);
	same_frames(2U, "work");
	zassert_equal(rx.stats.overrun, 0U);

	/* 2: pump with a yield hook, memory in two regions */
	zassert_equal(flrc_phy_mem_split(&cfg, &hot, &ringb), 0);
	zassert_true(hot <= sizeof(hotmem) && ringb <= sizeof(ringmem), "%zu %zu", hot, ringb);
	zassert_equal(flrc_phy_init_split(&rx, &cfg, hotmem, hot, ringmem, ringb, live_cb, NULL), 0);
	flrc_phy_set_yield(&rx, yield_cb, NULL);
	n_yield = 0;
	live_run(&rx, true);
	same_frames(2U, "pump");
	zassert_true(n_yield > 100U, "yield %u", n_yield);
	zassert_equal(rx.stats.overrun, 0U);

	/* 3: the producer's own ring, attached */
	zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), live_cb, NULL), 0);
	zassert_equal(flrc_phy_fe_attach(&rx, &ext, extring, 2048U), 0);
	live_run(&rx, true);
	same_frames(2U, "attached");
	flrc_phy_fe_detach(&rx);

	/* 4: overflow is counted, never silently corrupts: the producer outruns the consumer */
	zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), live_cb, NULL), 0);
	n_live = 0;
	zassert_true(flrc_phy_fe_produce(&rx, iq, 5000U) < 5000U);
	zassert_true(flrc_phy_fe_avail(&rx) <= 1024U);
	(void)flrc_phy_pump(&rx, 1000000U);
	zassert_true(rx.stats.overrun > 0U);
}

/* A flush ends the stream: the next one decodes as if from the start (noise floor and all). */
ZTEST(flrc_phy, test_flush_restart)
{
	struct scen s = {.mode = FLRC_PHY_MODE_GFSK, .rate = 500000, .fs = 4000000, .h = 0.5, .bt = 0.5, .header = true,
			 .crc = 2, .len = 16, .ebn0_db = 17};
	const uint8_t *p = test_payload(s.len, 8U);
	struct flrc_phy_cfg cfg = rx_cfg(&s);

	test_rng_seed(42U);
	render(&s, p);
	zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), NULL, NULL), 0);
	uint32_t total = 0;

	for (unsigned int round = 0; round < 3U; round++) {
		size_t cut = n_samples * (round == 1U ? 55U : 100U) / 100U; /* round 1: cut inside the frame */
		size_t nf;
		uint32_t frames0 = rx.stats.frames;

		flrc_phy_feed(&rx, iq, cut);
		flrc_phy_flush(&rx);
		nf = rx.stats.frames - frames0;
		total += (uint32_t)nf;
		if (round == 1U) {
			zassert_true(nf <= 1U);
		} else {
			zassert_equal(nf, 1U, "round %u: %zu frames", round, nf);
		}
	}
	zassert_equal(rx.stats.frames, total, "counters survive the flushes"); /* what each round delivered */
	zassert_true(rx.stats.frames >= 2U);
}

/* The bits on air of a coded frame: the uncoded start, then header, payload, CRC and the 6 tail
 * bits at the coding rate. rx_burst sizes its burst window from this count, so a frame must not
 * come out at twice its length. */
ZTEST(flrc_phy, test_coded_air_length)
{
	static const uint8_t lens[] = {6, 64, 127};
	static const uint8_t pay[127];
	static uint8_t bits[MAXB];
	struct flrc_phy_cfg cfg;

	flrc_phy_cfg_default(&cfg, FLRC_PHY_MODE_FLRC, 260000U);
	cfg.crc = 2;
	for (unsigned int hdr = 0; hdr < 2U; hdr++) {
		for (size_t i = 0; i < ARRAY_LEN(lens); i++) {
			const unsigned int start = (cfg.pre_bits ? cfg.pre_bits : 16U) + 21U + 32U;
			unsigned int info;
			int plain;

			cfg.header = hdr != 0U;
			cfg.length = lens[i];
			cfg.cr = FLRC_PHY_CR_1;
			plain = flrc_phy_data_bits(&cfg, pay, lens[i], bits, sizeof(bits));
			zassert_true(plain > 0);
			info = (unsigned int)plain - start + 6U;
			cfg.cr = FLRC_PHY_CR_1_2;
			zassert_equal(flrc_phy_data_bits(&cfg, pay, lens[i], bits, sizeof(bits)),
				      (int)(start + 2U * info), "1/2 hdr %u len %u", hdr, lens[i]);
			cfg.cr = FLRC_PHY_CR_3_4;
			zassert_equal(flrc_phy_data_bits(&cfg, pay, lens[i], bits, sizeof(bits)),
				      (int)(start + (info * 4U + 2U) / 3U), "3/4 hdr %u len %u", hdr,
				      lens[i]);
		}
	}
}

/* ------------------------------------------------------------------ coding rates 1/2 and 3/4 */

static const enum flrc_phy_cr coded_rates[] = {FLRC_PHY_CR_3_4, FLRC_PHY_CR_1_2};

/* The recorded coded frames (the model of the radio's air bits) through the coded receiver. */
ZTEST(flrc_phy, test_coded_recordings)
{
	unsigned int coded = 0;

	for (size_t i = 0; i < ARRAY_LEN(frame_vecs); i++) {
		const struct frame_vec *v = &frame_vecs[i];
		const struct flrc_phy_cfg cfg = cfg_of_frame(v);
		struct scen s = {.mode = FLRC_PHY_MODE_FLRC, .rate = 260000U, .fs = 4000000U, .bt = 0.5,
				 .header = v->header, .crc = v->crc, .len = v->len, .ebn0_db = 99};
		size_t n;

		if (v->mode != 0 || v->cr == 0) {
			continue;
		}
		coded++;
		memcpy(txbits, &frame_air[v->air_off], v->nbits);
		render_bits(&s, (int)v->nbits);
		zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), NULL, NULL), 0);
		n = flrc_phy_decode_buffer(&rx, iq, n_samples, 0, got, ARRAY_LEN(got));
		zassert_equal(n, 1U, "frame %zu: %zu frames (syncs %u)", i, n, rx.stats.syncs);
		zassert_equal(got[0].len, v->len, "frame %zu: length %u", i, got[0].len);
		zassert_mem_equal(got[0].payload, &frame_pay[v->pay_off], v->len, "frame %zu", i);
		zassert_true(got[0].crc_ok, "frame %zu: crc", i);
	}
	zassert_true(coded > 0U, "no coded frames among the vectors");
}

/* Every rate and header type, the shortest and the longest payload, every CRC width. */
ZTEST(flrc_phy, test_coded_scenarios)
{
	static const uint8_t lens[] = {6, 64, 127};

	for (size_t r = 0; r < ARRAY_LEN(coded_rates); r++) {
		for (unsigned int var = 0; var < 2U; var++) {
			for (size_t i = 0; i < ARRAY_LEN(lens); i++) {
				for (uint8_t crc = 1; crc <= 3U; crc++) {
					struct scen s = {.mode = FLRC_PHY_MODE_FLRC, .rate = 1300000U,
							 .fs = 4000000U, .bt = 0.5, .header = var != 0U,
							 .crc = crc, .len = lens[i], .cr = coded_rates[r],
							 .ebn0_db = 99};
					const uint8_t *p = test_payload(s.len, crc + var);
					char what[64];

					snprintf(what, sizeof(what), "cr %d hdr %u len %u crc %u",
						 (int)s.cr, var, s.len, crc);
					expect_one(&s, receive(&s, p, 0), p, what);
				}
			}
		}
	}
}

/* Noise: weak frames may be lost, none may come out wrong; at 18 dB and more all are received. */
ZTEST(flrc_phy, test_coded_noise)
{
	unsigned int ok_high = 0;

	for (size_t r = 0; r < ARRAY_LEN(coded_rates); r++) {
		for (unsigned int db = 12; db <= 20U; db += 2U) {
			for (unsigned int seed = 0; seed < 4U; seed++) {
				struct scen s = {.mode = FLRC_PHY_MODE_FLRC, .rate = 650000U,
						 .fs = 4000000U, .bt = 0.5, .header = true, .crc = 2,
						 .len = 40, .cr = coded_rates[r], .ebn0_db = db};
				const uint8_t *p = test_payload(s.len, seed);
				size_t n;

				n = receive(&s, p, 0);
				for (size_t k = 0; k < n; k++) {
					zassert_false(got[k].crc_ok && (got[k].len != s.len ||
						      memcmp(got[k].payload, p, s.len) != 0),
						      "wrong frame accepted at %u dB", db);
				}
				ok_high += db >= 18U && n == 1U && got[0].crc_ok ? 1U : 0U;
			}
		}
	}
	zassert_equal(ok_high, 16U, "only %u of 16 frames at 18 and 20 dB", ok_high);
}

/* A header whose length the noise changed must not give a frame that passes its CRC with
 * another payload, nor stop the receiver from taking the next frame. */
ZTEST(flrc_phy, test_coded_header_damage)
{
	for (size_t r = 0; r < ARRAY_LEN(coded_rates); r++) {
		for (unsigned int first = 0; first < 6U; first++) {
			struct scen s = {.mode = FLRC_PHY_MODE_FLRC, .rate = 1300000U, .fs = 4000000U,
					 .bt = 0.5, .header = true, .crc = 2, .len = 20,
					 .cr = coded_rates[r], .ebn0_db = 99};
			const uint8_t *p = test_payload(s.len, first);
			struct flrc_phy_cfg cfg = rx_cfg(&s);
			const unsigned int start = 16U + 21U + 32U;
			size_t n;
			int nb = scen_bits(&s, p, txbits, sizeof(txbits));

			/* a burst of errors across the coded header (up to 8 bits of it) */
			for (unsigned int k = 0; k < 8U; k++) {
				txbits[start + first + k] ^= 1U;
			}
			render_bits(&s, nb);
			zassert_equal(flrc_phy_init(&rx, &cfg, memory, sizeof(memory), NULL, NULL), 0);
			n = flrc_phy_decode_buffer(&rx, iq, n_samples, 0, got, ARRAY_LEN(got));
			zassert_true(n <= 1U, "%zu frames", n);
			zassert_false(n == 1U && got[0].crc_ok &&
				      (got[0].len != s.len || memcmp(got[0].payload, p, s.len) != 0),
				      "wrong frame accepted");
		}
	}
}

/* A sync word that goes on with the preamble's alternation leaves several candidates; the header
 * does not tell them apart at the coded start. */
ZTEST(flrc_phy, test_coded_candidates)
{
	for (size_t r = 0; r < ARRAY_LEN(coded_rates); r++) {
		for (unsigned int pre = 8; pre <= 32U; pre += 8U) {
			struct scen s = {.mode = FLRC_PHY_MODE_FLRC, .rate = 520000U, .fs = 4000000U,
					 .bt = 0.5, .header = true, .crc = 2, .len = 20,
					 .cr = coded_rates[r], .ebn0_db = 17, .slen = 4,
					 .sw = {0xAA, 0xAA, 0xAA, 0xAA}, .pre = (uint8_t)pre};
			const uint8_t *p = test_payload(s.len, 130U + pre);
			char what[48];

			snprintf(what, sizeof(what), "aaaa cr %d pre %u", (int)s.cr, pre);
			expect_one(&s, receive(&s, p, 0), p, what);
		}
	}
}
