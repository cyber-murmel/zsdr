/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of lib/flrc/flrc_tx.c (flrc_tx.h): the bits on air against flrc_ref.py (bit exact),
 * the IQ against the exact-time model of flrc_tx_vectors.py (within IQ_TOL), chunk split
 * invariance of the render, and a round trip through the C receiver (flrc_phy.h).
 */

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/ztest.h>

#include <zsdr/flrc_phy.h>
#include <zsdr/flrc_tx.h>

#include "tx_vectors.h"

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

/* The C modulator against the float model of flrc_tx_vectors.py: the largest difference of a
 * component, in LSB (0.4% of the 16000 amplitude, measured 48; the 4096 entry cosine table's phase step is
 * 1.5 mrad, which is up to 24 LSB, and the Q15 rounding and the phase table add a few).
 */
#define IQ_TOL_LSB 64

#define MAXN 70000U
#define PI_D 3.14159265358979323846

static struct flrc_tx tx;
static struct zsdr_iq16 frame[MAXN];
static struct zsdr_iq16 frame2[MAXN];
static int16_t iq[2U * MAXN];
static uint8_t memory[32768] __aligned(8);
static struct flrc_phy rx;
static struct flrc_phy_frame got[4];

ZTEST_SUITE(flrc_tx, NULL, NULL, NULL, NULL, NULL);

static struct flrc_tx_cfg cfg_of(const struct tx_frame *v)
{
	struct flrc_tx_cfg c;

	memset(&c, 0, sizeof(c));
	flrc_phy_cfg_default(&c.phy, (enum flrc_phy_mode)v->mode, v->rate);
	memset(&c.phy.sync[0], 0, sizeof(c.phy.sync[0]));
	c.phy.sync[0].len = v->sync_len;
	memcpy(c.phy.sync[0].word, v->sync, 5);
	c.phy.header = v->header;
	c.phy.crc = v->crc;
	c.phy.whiten = v->whiten;
	c.phy.length = v->len;
	c.phy.pre_bits = v->pre;
	c.phy.h_q12 = v->mode == FLRC_PHY_MODE_GFSK ? v->h_q12 : 0U;
	c.out_hz = 4000000U;
	return c;
}

ZTEST(flrc_tx, test_bits_exact)
{
	for (size_t i = 0; i < ARRAY_LEN(tx_frames); i++) {
		const struct tx_frame *v = &tx_frames[i];
		struct flrc_tx_cfg c = cfg_of(v);
		int n = flrc_tx_init(&tx, &c, &tx_pay[v->pay_off], v->len);

		zassert_true(n > 0, "frame %zu: init %d", i, n);
		zassert_equal(tx.nbits, v->nbits, "frame %zu: %u bits, reference %u", i, tx.nbits, v->nbits);
		zassert_mem_equal(tx.packed, &tx_bits[v->bits_off], (v->nbits + 7U) / 8U, "frame %zu: bits", i);
	}
}

ZTEST(flrc_tx, test_refuses)
{
	const struct tx_frame *v = &tx_frames[1];
	struct flrc_tx_cfg c = cfg_of(v);

	zassert_equal(flrc_tx_init(&tx, &c, tx_pay, 0), -EINVAL);
	c.out_hz = c.phy.rate_hz; /* below twice the bit rate */
	zassert_equal(flrc_tx_init(&tx, &c, &tx_pay[v->pay_off], v->len), -EINVAL);
	c = cfg_of(v);
	c.phy.cr = (enum flrc_phy_cr)3;
	zassert_equal(flrc_tx_init(&tx, &c, &tx_pay[v->pay_off], v->len), -EINVAL);
	c = cfg_of(v);
	c.bt_q8 = 64; /* BT 0.25 */
	zassert_equal(flrc_tx_init(&tx, &c, &tx_pay[v->pay_off], v->len), -EINVAL);
	c = cfg_of(&tx_frames[0]); /* no header: the length must be the configured one */
	zassert_equal(flrc_tx_init(&tx, &c, tx_pay, 7), -EINVAL);
}

static size_t render_all(const struct flrc_tx_cfg *c, const struct tx_frame *v, struct zsdr_iq16 *out)
{
	int n = flrc_tx_init(&tx, c, &tx_pay[v->pay_off], v->len);
	size_t got_n;

	zassert_true(n > 0 && (size_t)n <= MAXN, "init %d", n);
	got_n = flrc_tx_render(&tx, out, MAXN);
	zassert_equal(got_n, (size_t)n, "rendered %zu of %d", got_n, n);
	zassert_equal(flrc_tx_render(&tx, out, 4), 0U, "samples after the end");
	return got_n;
}

ZTEST(flrc_tx, test_iq_vs_reference)
{
	int worst_all = 0;

	for (size_t k = 0; k < ARRAY_LEN(tx_iqs); k++) {
		const struct tx_iq *r = &tx_iqs[k];
		const struct tx_frame *v = &tx_frames[r->frame];
		struct flrc_tx_cfg c = cfg_of(v);
		size_t n;
		int worst = 0;

		c.out_hz = r->out_hz;
		c.bt_q8 = r->bt_q8;
		c.if_hz = r->if_hz;
		c.ramp_samples = r->ramp;
		c.amp = r->amp;
		n = render_all(&c, v, frame);
		zassert_equal(n, r->nsamp, "case %zu: %zu samples, reference %u", k, n, r->nsamp);
		for (size_t s = 0; s < n; s++) {
			int di = abs(frame[s].i - tx_iq_data[r->off + 2U * s]);
			int dq = abs(frame[s].q - tx_iq_data[r->off + 2U * s + 1U]);

			worst = MAX(worst, MAX(di, dq));
		}
		if (worst > worst_all) {
			worst_all = worst;
		}
		zassert_true(worst <= IQ_TOL_LSB, "case %zu (frame %u, %u Hz, bt %u): max |diff| %d LSB", k,
			     r->frame, r->out_hz, r->bt_q8, worst);
	}
	printk("IQ vs model: largest difference %d LSB (tolerance %d)\n", worst_all, IQ_TOL_LSB);
}

static double envelope(const struct zsdr_iq16 *s)
{
	return sqrt((double)s->i * s->i + (double)s->q * s->q);
}

/* The phase step of sample k to k + 1, in rad (-pi to pi). */
static double phase_step(const struct zsdr_iq16 *s, size_t k)
{
	double step = atan2((double)s[k + 1U].q, s[k + 1U].i) - atan2((double)s[k].q, s[k].i);

	return step > PI_D ? step - 2.0 * PI_D : (step < -PI_D ? step + 2.0 * PI_D : step);
}

/* The burst's shape from first principles, not from the model of flrc_tx_vectors.py: the sample
 * count from the time on air (bits plus a lead and tail of the ramp's whole symbols), zero at the
 * first and last sample, a raised cosine rise and fall, a constant envelope in between and a phase
 * that runs on through the ramp's end.
 */
ZTEST(flrc_tx, test_burst_shape)
{
	const struct tx_frame *v = &tx_frames[2];
	const uint32_t ramp = 40U;
	struct flrc_tx_cfg c = cfg_of(v);
	const double amp = 16000.0, tol = amp / 100.0;
	uint64_t pad_syms, expect;
	size_t n;

	c.bt_q8 = FLRC_TX_BT_0_5;
	c.if_hz = 0;
	c.ramp_samples = ramp;
	c.amp = (int16_t)amp;
	n = render_all(&c, v, frame);
	pad_syms = ((uint64_t)ramp * v->rate + c.out_hz - 1U) / c.out_hz;
	expect = ((uint64_t)(tx.nbits + 2U * pad_syms) * c.out_hz + v->rate - 1U) / v->rate;
	zassert_equal(n, expect, "%zu samples, the time on air makes %llu", n, (unsigned long long)expect);
	zassert_equal(frame[0].i, 0, "first sample i");
	zassert_equal(frame[0].q, 0, "first sample q");
	zassert_equal(frame[n - 1U].i, 0, "last sample i");
	zassert_equal(frame[n - 1U].q, 0, "last sample q");
	for (uint32_t k = 0; k < ramp; k++) {
		double want = amp * 0.5 * (1.0 - cos(PI_D * k / ramp));

		zassert_within(envelope(&frame[k]), want, tol, "rise %u", k);
		zassert_within(envelope(&frame[n - 1U - k]), want, tol, "fall %u", k);
		if (k > 0U) {
			zassert_true(envelope(&frame[k]) >= envelope(&frame[k - 1U]) - 2.0, "rise not monotonic at %u", k);
			zassert_true(envelope(&frame[n - 1U - k]) >= envelope(&frame[n - k]) - 2.0,
				     "fall not monotonic at %u", k);
		}
	}
	for (size_t k = ramp; k < n - ramp; k++) {
		zassert_within(envelope(&frame[k]), amp, tol, "body %zu", k);
	}
	/* Across the end of the rise, where the envelope is large enough to read the phase and the
	 * carrier lead (43 samples, no data yet) still holds the frequency constant.
	 */
	for (uint32_t k = ramp / 2U; k < ramp + 2U; k++) {
		zassert_within(phase_step(frame, k), phase_step(frame, k + 1U), 0.06, "phase jump at %u", k);
	}
}

ZTEST(flrc_tx, test_chunk_invariance)
{
	static const size_t sizes_extra[] = {64, 100, 511, 512, 513, 1000};

	for (size_t k = 0; k < ARRAY_LEN(tx_iqs); k++) {
		const struct tx_iq *r = &tx_iqs[k];

		if (k % 3U != 0U && r->ramp == 0U) {
			continue; /* every third case, and every ramp case */
		}
		const struct tx_frame *v = &tx_frames[r->frame];
		struct flrc_tx_cfg c = cfg_of(v);
		size_t total;

		c.out_hz = r->out_hz;
		c.bt_q8 = r->bt_q8;
		c.if_hz = r->if_hz;
		c.ramp_samples = r->ramp;
		c.amp = r->amp;
		total = render_all(&c, v, frame);
		for (size_t m = 0; m < 40U + ARRAY_LEN(sizes_extra); m++) {
			size_t chunk = m < 40U ? m + 1U : sizes_extra[m - 40U];
			size_t pos = 0;

			zassert_true(flrc_tx_source_init(&tx, &c, &tx_pay[v->pay_off], v->len) > 0);
			while (pos < total) {
				size_t want = MIN(chunk, MAXN - pos);
				size_t g = flrc_tx_source_render(&tx, &frame2[pos], want);

				zassert_true(g == want || pos + g == total, "case %zu chunk %zu: got %zu", k, chunk, g);
				pos += g;
			}
			zassert_equal(flrc_tx_source_render(&tx, frame2, chunk), 0U);
			zassert_mem_equal(frame, frame2, total * sizeof(frame[0]), "case %zu chunk %zu", k, chunk);
		}
	}
}

/* ------------------------------------------------------------------ round trip through the C receiver */

#define LEAD  40U /* symbols of silence before and after the burst */
#define AMP   8000

static unsigned int rt_run, rt_fail;

static void payload_fill(uint8_t *p, unsigned int len, unsigned int salt)
{
	for (unsigned int i = 0; i < len; i++) {
		p[i] = (uint8_t)(0x35U * (i + 1U) + salt * 0x6bU + (i * i >> 2));
	}
}

/* A deterministic gaussian (the sum of 12 uniforms), xorshift32. */
static uint32_t prng_state;

static float prng_gauss(void)
{
	float sum = -6.0f;

	for (int i = 0; i < 12; i++) {
		prng_state ^= prng_state << 13;
		prng_state ^= prng_state >> 17;
		prng_state ^= prng_state << 5;
		sum += (float)(prng_state >> 8) / 16777216.0f;
	}
	return sum;
}

/*
 * Transmit one frame with the configuration and receive it; false (and a message) on a failure.
 * rx_if_hz is the intermediate frequency the receiver is told, snr_db (0: none) the signal to noise
 * ratio over the whole sample rate of white noise on the burst and the silence around it. The
 * transmitter's if_hz carries the intermediate frequency and any carrier offset. quiet: no message.
 */
static bool round_trip_ex(const struct flrc_tx_cfg *c, unsigned int len, unsigned int salt, const char *what,
			  int32_t rx_if_hz, unsigned int snr_db, bool quiet)
{
	uint8_t p[255];
	struct flrc_phy_cfg rc = c->phy;
	size_t n, lead = (size_t)((uint64_t)LEAD * c->out_hz / c->phy.rate_hz), total, nf;
	int ret;

	payload_fill(p, len, salt);
	ret = flrc_tx_init(&tx, c, p, len);
	zassert_true(ret > 0, "%s: tx init %d", what, ret);
	n = flrc_tx_render(&tx, frame, MAXN);
	total = lead + n + lead;
	zassert_true(total <= MAXN, "%s: %zu samples", what, total);
	memset(iq, 0, 2U * total * sizeof(iq[0]));
	for (size_t s = 0; s < n; s++) {
		iq[2U * (lead + s)] = frame[s].i;
		iq[2U * (lead + s) + 1U] = frame[s].q;
	}
	if (snr_db != 0U) {
		/* the burst's power is amp^2 (constant envelope), the noise sigma per component amp / sqrt(2 snr) */
		float sigma = (float)(c->amp != 0 ? c->amp : 16000) / sqrtf(2.0f * powf(10.0f, (float)snr_db / 10.0f));

		prng_state = 0x9e3779b9U ^ salt;
		for (size_t s = 0; s < 2U * total; s++) {
			iq[s] = (int16_t)CLAMP((int)lroundf((float)iq[s] + sigma * prng_gauss()), -32768, 32767);
		}
	}
	rc.fs_hz = c->out_hz;
	rc.if_hz = rx_if_hz;
	rc.in_shift = 0;
	ret = flrc_phy_init(&rx, &rc, memory, sizeof(memory), NULL, NULL);
	zassert_equal(ret, 0, "%s: rx init %d", what, ret);
	nf = flrc_phy_decode_buffer(&rx, iq, total, 4000U, got, ARRAY_LEN(got));
	rt_run++;
	if (nf != 1U || got[0].len != len || memcmp(got[0].payload, p, len) != 0 || !got[0].crc_ok) {
		rt_fail++;
		if (!quiet) {
			printk("ROUND TRIP FAIL %s: %zu frames (syncs %u, aborted %u)", what, nf, rx.stats.syncs,
			       rx.stats.aborted);
			if (nf > 0U) {
				printk(", len %u, crc_ok %d, payload %s", got[0].len, got[0].crc_ok,
				       memcmp(got[0].payload, p, MIN(len, (unsigned int)got[0].len)) == 0 ? "same" : "differs");
			}
			printk("\n");
		}
		return false;
	}
	return true;
}

static bool round_trip(const struct flrc_tx_cfg *c, unsigned int len, unsigned int salt, const char *what)
{
	return round_trip_ex(c, len, salt, what, 0, 0U, false);
}

static const unsigned int plens[] = {6, 64, 117};

ZTEST(flrc_tx, test_roundtrip_flrc)
{
	static const uint32_t rates[] = {260000, 325000, 520000, 650000, 1040000, 1300000};
	static const uint16_t bts[] = {FLRC_TX_BT_OFF, FLRC_TX_BT_0_5, FLRC_TX_BT_1_0};

	rt_run = rt_fail = 0;
	for (size_t i = 0; i < ARRAY_LEN(rates); i++) {
		for (size_t b = 0; b < ARRAY_LEN(bts); b++) {
			for (size_t l = 0; l < ARRAY_LEN(plens); l++) {
				struct flrc_tx_cfg c;
				char what[64];

				memset(&c, 0, sizeof(c));
				flrc_phy_cfg_default(&c.phy, FLRC_PHY_MODE_FLRC, rates[i]);
				c.phy.header = (l != 1U);
				c.phy.length = (uint8_t)plens[l];
				c.phy.crc = (uint8_t)(1U + (i + l) % 3U);
				c.out_hz = 4000000U;
				c.bt_q8 = bts[b];
				c.amp = AMP;
				snprintk(what, sizeof(what), "FLRC %u b/s bt_q8 %u %u B", rates[i], bts[b], plens[l]);
				round_trip(&c, plens[l], (unsigned int)(i + b), what);
			}
		}
	}
	printk("FLRC round trips: %u run, %u failed\n", rt_run, rt_fail);
	zassert_equal(rt_fail, 0U, "%u of %u round trips failed", rt_fail, rt_run);
}

/* The coding rates 1/2 and 3/4: the transmitter's frames through the receiver's Viterbi decoder. */
ZTEST(flrc_tx, test_roundtrip_coded)
{
	static const uint32_t rates[] = {260000, 650000, 1300000};
	static const enum flrc_phy_cr crs[] = {FLRC_PHY_CR_1_2, FLRC_PHY_CR_3_4};

	rt_run = rt_fail = 0;
	for (size_t i = 0; i < ARRAY_LEN(rates); i++) {
		for (size_t r = 0; r < ARRAY_LEN(crs); r++) {
			for (size_t l = 0; l < ARRAY_LEN(plens); l++) {
				struct flrc_tx_cfg c;
				char what[64];

				memset(&c, 0, sizeof(c));
				flrc_phy_cfg_default(&c.phy, FLRC_PHY_MODE_FLRC, rates[i]);
				c.phy.header = (l != 1U);
				c.phy.length = (uint8_t)plens[l];
				c.phy.crc = (uint8_t)(1U + (i + l) % 3U);
				c.phy.cr = crs[r];
				c.out_hz = 4000000U;
				c.bt_q8 = FLRC_TX_BT_0_5;
				c.amp = AMP;
				snprintk(what, sizeof(what), "FLRC %u b/s cr %d %u B", rates[i],
					 (int)crs[r], plens[l]);
				round_trip(&c, plens[l], (unsigned int)(i + r), what);
			}
		}
	}
	printk("FLRC coded round trips: %u run, %u failed\n", rt_run, rt_fail);
	zassert_equal(rt_fail, 0, "%u of %u coded round trips failed", rt_fail, rt_run);
}

ZTEST(flrc_tx, test_roundtrip_gfsk)
{
	static const uint32_t rates[] = {250000, 1000000, 2000000};
	static const uint16_t hs[] = {2048, 4096};
	static const uint16_t bts[] = {FLRC_TX_BT_OFF, FLRC_TX_BT_0_5};

	rt_run = rt_fail = 0;
	for (size_t i = 0; i < ARRAY_LEN(rates); i++) {
		for (size_t h = 0; h < ARRAY_LEN(hs); h++) {
			for (unsigned int wh = 0; wh < 2U; wh++) {
				for (size_t b = 0; b < ARRAY_LEN(bts); b++) {
					for (size_t l = 0; l < ARRAY_LEN(plens); l++) {
						struct flrc_tx_cfg c;
						char what[80];

						memset(&c, 0, sizeof(c));
						flrc_phy_cfg_default(&c.phy, FLRC_PHY_MODE_GFSK, rates[i]);
						c.phy.h_q12 = hs[h];
						c.phy.whiten = wh != 0U;
						c.phy.header = (l != 1U);
						c.phy.length = (uint8_t)plens[l];
						c.phy.crc = (uint8_t)(1U + (l & 1U));
						/* h = 1.0 at 2 Mb/s needs more than 4 MS/s at the receiver */
						c.out_hz = rates[i] >= 2000000U ? 8000000U : 4000000U;
						c.bt_q8 = bts[b];
						c.amp = AMP;
						snprintk(what, sizeof(what), "GFSK %u b/s h %u wh %u bt_q8 %u %u B", rates[i],
							 hs[h], wh, bts[b], plens[l]);
						round_trip(&c, plens[l], (unsigned int)(i + h + wh + b), what);
					}
				}
			}
		}
	}
	printk("GFSK round trips: %u run, %u failed\n", rt_run, rt_fail);
	zassert_equal(rt_fail, 0U, "%u of %u round trips failed", rt_fail, rt_run);
}

/*
 * The transmitter as an app would run it: 5 MS/s, an IF of 1.2 MHz that the receiver is told, a ramp
 * of one symbol, a carrier offset of tens of kHz and noise. The receiver takes 5 MS/s itself (2 to
 * 21 samples per bit), so no resampler is needed.
 */
#define IMP_FS     5000000U
#define IMP_IF_HZ  1200000
#define IMP_SNR_DB 10U

static struct flrc_tx_cfg imp_cfg(enum flrc_phy_mode mode, uint32_t rate, int32_t cfo, uint16_t bt)
{
	struct flrc_tx_cfg c;

	memset(&c, 0, sizeof(c));
	flrc_phy_cfg_default(&c.phy, mode, rate);
	c.phy.header = true;
	c.phy.length = 40;
	c.phy.crc = 2;
	c.out_hz = IMP_FS;
	c.bt_q8 = bt;
	c.if_hz = IMP_IF_HZ + cfo;
	c.ramp_samples = (uint16_t)((IMP_FS + rate - 1U) / rate);
	c.amp = AMP;
	return c;
}

ZTEST(flrc_tx, test_roundtrip_impaired)
{
	static const struct {
		enum flrc_phy_mode mode;
		uint32_t rate;
		uint16_t bt;
	} cases[] = {
		{FLRC_PHY_MODE_FLRC, 260000, FLRC_TX_BT_0_5},  {FLRC_PHY_MODE_FLRC, 650000, FLRC_TX_BT_1_0},
		{FLRC_PHY_MODE_FLRC, 1040000, FLRC_TX_BT_0_5}, {FLRC_PHY_MODE_FLRC, 1300000, FLRC_TX_BT_OFF},
		{FLRC_PHY_MODE_GFSK, 250000, FLRC_TX_BT_0_5},  {FLRC_PHY_MODE_GFSK, 1000000, FLRC_TX_BT_OFF},
	};
	static const int32_t cfos[] = {-30000, 0, 40000};

	rt_run = rt_fail = 0;
	for (size_t i = 0; i < ARRAY_LEN(cases); i++) {
		for (size_t f = 0; f < ARRAY_LEN(cfos); f++) {
			struct flrc_tx_cfg c = imp_cfg(cases[i].mode, cases[i].rate, cfos[f], cases[i].bt);
			char what[80];

			snprintk(what, sizeof(what), "%s %u b/s IF %d cfo %d snr %u dB bt_q8 %u",
				 cases[i].mode == FLRC_PHY_MODE_FLRC ? "FLRC" : "GFSK", cases[i].rate, IMP_IF_HZ,
				 cfos[f], IMP_SNR_DB, cases[i].bt);
			round_trip_ex(&c, 40U, (unsigned int)(i * 3U + f), what, IMP_IF_HZ, IMP_SNR_DB, false);
		}
	}
	printk("Impaired round trips: %u run, %u failed\n", rt_run, rt_fail);
	zassert_equal(rt_fail, 0U, "%u of %u round trips failed", rt_fail, rt_run);
}

ZTEST(flrc_tx, test_roundtrip_wrong_if_sign)
{
	/* the same bursts, the receiver told the IF with the other sign: none may decode */
	static const struct {
		enum flrc_phy_mode mode;
		uint32_t rate;
	} cases[] = {{FLRC_PHY_MODE_FLRC, 650000}, {FLRC_PHY_MODE_GFSK, 250000}};

	for (size_t i = 0; i < ARRAY_LEN(cases); i++) {
		struct flrc_tx_cfg c = imp_cfg(cases[i].mode, cases[i].rate, 0, FLRC_TX_BT_0_5);

		zassert_true(round_trip_ex(&c, 40U, 1U, "control", IMP_IF_HZ, 0U, false), "control %zu", i);
		zassert_false(round_trip_ex(&c, 40U, 1U, "flipped IF", -IMP_IF_HZ, 0U, true), "flipped IF decoded, %zu", i);
	}
	rt_fail = 0; /* the negative cases are expected failures */
}

/* The check the S3 app makes before it transmits: bandwidth at the stream rate, size of the frame. */
#define STREAM_HZ 5000000U
#define IF_1MHZ   1000000

static struct flrc_tx_cfg stream_cfg(enum flrc_phy_mode mode, uint32_t rate, uint16_t h_q12)
{
	struct flrc_tx_cfg c;

	memset(&c, 0, sizeof(c));
	flrc_phy_cfg_default(&c.phy, mode, rate);
	c.phy.h_q12 = h_q12;
	c.phy.header = true;
	c.phy.crc = mode == FLRC_PHY_MODE_GFSK ? 2 : 1;
	c.out_hz = STREAM_HZ;
	c.if_hz = IF_1MHZ;
	c.ramp_samples = (uint16_t)(STREAM_HZ / rate);
	return c;
}

ZTEST(flrc_tx, test_half_bandwidth)
{
	struct flrc_tx_cfg c = stream_cfg(FLRC_PHY_MODE_FLRC, 1300000, 0);

	zassert_equal(flrc_tx_half_bw_hz(&c), 975000U, "FLRC is h 0.5: 0.75 of the rate");
	c = stream_cfg(FLRC_PHY_MODE_GFSK, 2000000, 4096);
	zassert_equal(flrc_tx_half_bw_hz(&c), 2000000U, "h 1.0: the rate");
	c.phy.h_q12 = 0;
	zassert_equal(flrc_tx_half_bw_hz(&c), 1500000U, "h 0 means 0.5");
}

ZTEST(flrc_tx, test_check_bandwidth_at_5msps)
{
	static const uint8_t pay[16] = {1, 2, 3};
	static const uint32_t flrc_rates[] = {260000, 325000, 520000, 650000, 1040000, 1300000};

	for (size_t i = 0; i < ARRAY_LEN(flrc_rates); i++) {
		struct flrc_tx_cfg c = stream_cfg(FLRC_PHY_MODE_FLRC, flrc_rates[i], 0);

		c.bt_q8 = FLRC_TX_BT_0_5;
		zassert_true(flrc_tx_check(&tx, &c, pay, sizeof(pay), MAXN) > 0, "FLRC %u b/s fits 5 MS/s", flrc_rates[i]);
	}
	struct flrc_tx_cfg g = stream_cfg(FLRC_PHY_MODE_GFSK, 2000000, 4096);

	zassert_equal(flrc_tx_check(&tx, &g, pay, sizeof(pay), MAXN), -ERANGE, "GFSK 2 Mb/s h 1.0 does not");
	g = stream_cfg(FLRC_PHY_MODE_GFSK, 2000000, 2048);
	zassert_equal(flrc_tx_check(&tx, &g, pay, sizeof(pay), MAXN), -ERANGE, "GFSK 2 Mb/s h 0.5 does not");
	g = stream_cfg(FLRC_PHY_MODE_GFSK, 1000000, 4096);
	zassert_true(flrc_tx_check(&tx, &g, pay, sizeof(pay), MAXN) > 0, "GFSK 1 Mb/s h 1.0 does (edge 2 MHz)");
	g.if_hz = 1300000;
	zassert_equal(flrc_tx_check(&tx, &g, pay, sizeof(pay), MAXN), -ERANGE, "the same at IF 1.3 MHz does not");
	g.if_hz = -1300000;
	zassert_equal(flrc_tx_check(&tx, &g, pay, sizeof(pay), MAXN), -ERANGE, "negative IF counts by its size");
}

ZTEST(flrc_tx, test_check_prerender_size)
{
	static uint8_t pay[FLRC_PHY_MAX_PAYLOAD];
	struct flrc_tx_cfg c = stream_cfg(FLRC_PHY_MODE_FLRC, 260000, 0);
	int n;

	c.phy.header = false;
	c.phy.length = 127;
	n = flrc_tx_check(&tx, &c, pay, 127, MAXN);
	zassert_true(n > 20000 && n < 30000, "127 B at 0.26 Mb/s: %d samples", n);
	zassert_equal(flrc_tx_check(&tx, &c, pay, 127, (size_t)n - 1U), -ENOSPC, "one sample short");
	zassert_equal(tx.nbits, 0U, "a refused frame renders nothing");
	zassert_equal(flrc_tx_render(&tx, frame, 16), 0U);
	zassert_equal(flrc_tx_check(&tx, &c, pay, 127, (size_t)n), n, "exactly enough");
	zassert_equal(flrc_tx_render(&tx, frame, 16), 16U, "a pass leaves the frame ready");
	/* the largest frame of all: GFSK 255 B at 125 kb/s */
	c = stream_cfg(FLRC_PHY_MODE_GFSK, 125000, 2048);
	c.phy.sync[0].len = 5;
	n = flrc_tx_check(&tx, &c, pay, 255, 1U << 20);
	zassert_true(n > 80000 && n < 100000, "255 B at 125 kb/s: %d samples", n);
}
