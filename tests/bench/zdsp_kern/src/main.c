/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The lib/dsp kernels that have a backend besides C (core, rs, fe, copy, pow): the public function
 * and its C model (<name>_c) on the same fixed-seed random data, 16 byte aligned buffers, the
 * results equal to the last bit. Prints the cycles per sample of both. On the host the public names
 * are the models (the test then checks the aliases and the data layout), on the ESP32-S3 they are
 * the PIE kernels. The cases follow the pietest of apps/lora.
 */

#include <math.h>
#include <string.h>

#include <zephyr/ztest.h>

#include <zdsp/copy.h>
#include <zdsp/fe.h>
#include <zdsp/pow.h>
#include <zdsp/rs.h>
#include <zdsp/zdsp.h>
#include <zsdr/util/cycles.h>

#define PLANE_SAMPLES 1088
#define TAP_VECTORS_MAX 16
#define TAP_SAMPLES (129 * 8 * TAP_VECTORS_MAX)
#define OUT_SAMPLES 64
#define HIST_SAMPLES 2048
#define TAB_SAMPLES 1024
#define FE_COEF_SAMPLES 56
#define FE_IQ_SAMPLES 700
#define HB_INPUT_SAMPLES 300
#define HB_STATE_SAMPLES 384
#define HB_OUT_SAMPLES 160
#define POW_BINS_MAX 1024

static uint32_t rng_state;

static ZDSP_ALIGN int16_t plane_i[PLANE_SAMPLES];
static ZDSP_ALIGN int16_t plane_q[PLANE_SAMPLES];
static ZDSP_ALIGN int16_t taps[TAP_SAMPLES];
static ZDSP_ALIGN int16_t out_i[2][OUT_SAMPLES];
static ZDSP_ALIGN int16_t out_q[2][OUT_SAMPLES];
static ZDSP_ALIGN int16_t hist[2][HIST_SAMPLES];
static ZDSP_ALIGN int16_t cos_tab[TAB_SAMPLES];
static ZDSP_ALIGN int16_t fe_coef[FE_COEF_SAMPLES];
static ZDSP_ALIGN int16_t fe_iq[FE_IQ_SAMPLES];
static ZDSP_ALIGN int16_t hb_input[HB_INPUT_SAMPLES];
static ZDSP_ALIGN int16_t hb_even[2][HB_STATE_SAMPLES];
static ZDSP_ALIGN int16_t hb_odd[2][HB_STATE_SAMPLES];
static ZDSP_ALIGN int16_t hb_out[2][HB_OUT_SAMPLES];
static ZDSP_ALIGN int16_t hb_taps[16] = {-584, 662, -1074, 1773, -3282, 10364, 10364, -3282, 1773,
					 -1074, 662, -584, 16384, 0, 0, 0};
static ZDSP_ALIGN int16_t spectrum[2 * POW_BINS_MAX];

/* A value of at most +-range, one in 16 an extreme of the int16 range when asked. */
static int16_t random_value(int32_t range, bool extremes)
{
	int32_t value;

	rng_state = rng_state * 1664525U + 1013904223U;
	value = ((int32_t)(rng_state >> 8) & 0xFFFF) % (2 * range + 1) - range;
	rng_state = rng_state * 1664525U + 1013904223U;
	if (extremes && ((rng_state >> 8) & 15U) == 0U) {
		value = ((rng_state >> 12) & 1U) ? 32767 : -32768;
	}
	return (int16_t)value;
}

static void fill(int16_t *values, size_t count, int32_t range, bool extremes)
{
	for (size_t i = 0; i < count; i++) {
		values[i] = random_value(range, extremes);
	}
}

static unsigned int differences(const int16_t *first, const int16_t *second, size_t count)
{
	unsigned int different = 0;

	for (size_t i = 0; i < count; i++) {
		different += first[i] != second[i];
	}
	return different;
}

/* The cycles of the public function and of its model, per sample; for the report. */
struct cost {
	uint32_t kernel_cycles;
	uint32_t model_cycles;
	uint32_t samples;
};

static void report(const char *name, const struct cost *cost)
{
	const uint32_t samples = cost->samples ? cost->samples : 1U;

	printk("zdsp_kern %s backend=%u.%02u c=%u.%02u cycles/sample\n", name,
	       cost->kernel_cycles / samples, cost->kernel_cycles * 100U / samples % 100U,
	       cost->model_cycles / samples, cost->model_cycles * 100U / samples % 100U);
}

static void *suite_setup(void)
{
	zsdr_cycles_enable();
	rng_state = 0xC0FFEEU;
	fill(plane_i, PLANE_SAMPLES, 16383, true);
	fill(plane_q, PLANE_SAMPLES, 16383, true);
	return NULL;
}

/* The interrupts are on: a fresh lock key says whether they were. */
static void assert_interrupts_on(void)
{
	const unsigned int key = arch_irq_lock();
	const bool were_on = arch_irq_unlocked(key);

	arch_irq_unlock(key);
	zassert_true(were_on, "interrupts are off after zdsp_vec_end");
}

static void after_each(void *fixture)
{
	ARG_UNUSED(fixture);
	assert_interrupts_on();
}

ZTEST_SUITE(zdsp_kern, NULL, suite_setup, NULL, after_each, NULL);

ZTEST(zdsp_kern, test_core_begin_end)
{
	unsigned int key = zdsp_vec_begin();

	zdsp_vec_end(key);
	key = zdsp_vec_begin_c();
	zdsp_vec_end_c(key);
	assert_interrupts_on();
	/* the pair is balanced: a second pair runs, and interrupts are on again */
	key = zdsp_vec_begin();
	zdsp_vec_end(key);
	assert_interrupts_on();
}

ZTEST(zdsp_kern, test_rs_vec)
{
	struct cost cost = {0};

	for (uint32_t vectors = 1; vectors <= 3; vectors++) {
		for (int offset = 0; offset < 8; offset++) {
			uint32_t start;
			unsigned int key;

			fill(taps, 24, 16383, true);
			key = zdsp_vec_begin();
			start = zsdr_cycles();
			zdsp_rs_vec(plane_i + offset, plane_q + offset, taps, vectors, out_i[0], out_q[0]);
			cost.kernel_cycles += zsdr_cycles() - start;
			zdsp_vec_end(key);
			start = zsdr_cycles();
			zdsp_rs_vec_c(plane_i + offset, plane_q + offset, taps, vectors, out_i[1], out_q[1]);
			cost.model_cycles += zsdr_cycles() - start;
			cost.samples += 8U * vectors;
			zassert_equal(out_i[0][0], out_i[1][0], "rs_vec I, %u vectors, offset %d", vectors, offset);
			zassert_equal(out_q[0][0], out_q[1][0], "rs_vec Q, %u vectors, offset %d", vectors, offset);
		}
	}
	report("rs_vec", &cost);
}

static struct zdsp_rs_job rs_job_random(uint32_t vectors, int repetition, int16_t *oi, int16_t *oq)
{
	const uint32_t phase_start = ((uint32_t)random_value(500, false) + 500U + 1000U) << 22;
	const uint32_t fraction = ((uint32_t)random_value(32767, false) * 127U) & 0x3FFFFFU;
	const uint32_t step = (2U << 22) + (uint32_t)random_value(1000, false) * 4096U + 0x1E0000U;
	const uint32_t limit = phase_start + ((repetition & 1) ? 70U << 22 : 400U << 22);

	return (struct zdsp_rs_job){phase_start | fraction, step, limit, 37, plane_i, plane_q, taps,
				    vectors, oi, oq, 0};
}

ZTEST(zdsp_kern, test_rs_run)
{
	static const uint8_t vector_counts[] = {1, 2, 3, 4, 5, 6, 7, 8, 16};
	struct cost cost = {0};

	for (unsigned int index = 0; index < ARRAY_SIZE(vector_counts); index++) {
		for (int repetition = 0; repetition < 4; repetition++) {
			struct zdsp_rs_job kernel_job, model_job;
			uint32_t start;
			unsigned int key;

			fill(taps, 129 * 8 * vector_counts[index], 16383, true);
			kernel_job = rs_job_random(vector_counts[index], repetition, out_i[0], out_q[0]);
			model_job = kernel_job;
			model_job.oi = out_i[1];
			model_job.oq = out_q[1];
			key = zdsp_vec_begin();
			start = zsdr_cycles();
			zdsp_rs_run(&kernel_job);
			cost.kernel_cycles += zsdr_cycles() - start;
			zdsp_vec_end(key);
			start = zsdr_cycles();
			zdsp_rs_run_c(&model_job);
			cost.model_cycles += zsdr_cycles() - start;
			cost.samples += kernel_job.n;
			zassert_equal(kernel_job.n, model_job.n, "rs_run count");
			zassert_equal(kernel_job.pos, model_job.pos, "rs_run position");
			zassert_equal(differences(out_i[0], out_i[1], model_job.n), 0, "rs_run I");
			zassert_equal(differences(out_q[0], out_q[1], model_job.n), 0, "rs_run Q");
		}
	}
	report("rs_run", &cost);
}

static void fe_prepare(int gain, int limit, uint32_t phase_step)
{
	for (int i = 0; i < TAB_SAMPLES; i++) {
		cos_tab[i] = (int16_t)lrint(32767.0 * cos(6.283185307179586 * i / 1024.0));
	}
	fill(fe_iq + 2, 2 * 8 * 40, 20000, true);
	for (int k = 0; k < 8; k++) {
		const uint32_t index = ((uint32_t)k * phase_step + (1U << 21)) >> 22;

		fe_coef[k] = (int16_t)limit;
		fe_coef[8 + k] = (int16_t)-limit;
		fe_coef[16 + k] = 150;
		fe_coef[24 + k] = -90;
		fe_coef[32 + k] = (int16_t)gain;
		fe_coef[40 + k] = cos_tab[index & 1023U];
		fe_coef[48 + k] = cos_tab[(index - 256U) & 1023U];
	}
	memset(hist, 0, sizeof(hist));
}

static struct zdsp_fe_job fe_job(uint32_t blocks, uint32_t flags, uint32_t mirror, int16_t *history)
{
	const uint32_t phase_step = 0x00ab1234U;

	return (struct zdsp_fe_job){fe_iq + 2, blocks, history, history + 1024, flags, 0x12345678U,
				    8U * phase_step, cos_tab, fe_coef, mirror};
}

ZTEST(zdsp_kern, test_fe_run)
{
	static const int gains[] = {128, 256, 3000, 7680};
	static const uint32_t mirrors[] = {512U, 0U, 200U};
	struct cost cost = {0};

	for (int gain_index = 0; gain_index < 4; gain_index++) {
		for (int flag_set = 0; flag_set < 12; flag_set++) {
			const int gain = gains[gain_index];
			const uint32_t blocks = (flag_set & 3) == 0 ? 8U : 40U;
			struct zdsp_fe_job kernel_job, model_job;
			uint32_t start;
			unsigned int key;

			fe_prepare(gain, MIN(32767, 32767 * 256 / gain), 0x00ab1234U);
			kernel_job = fe_job(blocks, (uint32_t)(flag_set & 3), mirrors[flag_set >> 2], hist[0]);
			model_job = fe_job(blocks, (uint32_t)(flag_set & 3), mirrors[flag_set >> 2], hist[1]);
			key = zdsp_vec_begin();
			start = zsdr_cycles();
			zdsp_fe_run(&kernel_job);
			cost.kernel_cycles += zsdr_cycles() - start;
			zdsp_vec_end(key);
			start = zsdr_cycles();
			zdsp_fe_run_c(&model_job);
			cost.model_cycles += zsdr_cycles() - start;
			cost.samples += 8U * blocks;
			zassert_equal(differences(hist[0], hist[1], HIST_SAMPLES), 0,
				      "fe_run gain %d flags %d", gain, flag_set);
		}
	}
	report("fe_run", &cost);
}

static void hb_case(uint32_t blocks, uint32_t groups, int offset, struct cost *cost)
{
	struct zdsp_fe_hb_job jobs[2];
	uint32_t start;
	unsigned int key;

	fill(hb_input, HB_INPUT_SAMPLES, ((blocks + groups) & 1U) ? 32767 : 4095, true);
	fill(hb_even[0], HB_STATE_SAMPLES, ((blocks + groups) & 2U) ? 32767 : 4095, true);
	fill(hb_odd[0], HB_STATE_SAMPLES, ((blocks + groups) & 2U) ? 32767 : 4095, true);
	memcpy(hb_even[1], hb_even[0], sizeof(hb_even[0]));
	memcpy(hb_odd[1], hb_odd[0], sizeof(hb_odd[0]));
	memset(hb_out, 0x5a, sizeof(hb_out));
	for (int side = 0; side < 2; side++) {
		jobs[side] = (struct zdsp_fe_hb_job){hb_input + 2 * offset, blocks, hb_even[side] + 24,
						     hb_odd[side] + 16, groups, hb_even[side], hb_odd[side],
						     hb_out[side] + 8, hb_taps};
	}
	key = zdsp_vec_begin();
	start = zsdr_cycles();
	zdsp_fe_hb(&jobs[0]);
	cost->kernel_cycles += zsdr_cycles() - start;
	zdsp_vec_end(key);
	start = zsdr_cycles();
	zdsp_fe_hb_c(&jobs[1]);
	cost->model_cycles += zsdr_cycles() - start;
	cost->samples += 8U * blocks;
	zassert_equal(differences(hb_even[0], hb_even[1], HB_STATE_SAMPLES), 0, "fe_hb even");
	zassert_equal(differences(hb_odd[0], hb_odd[1], HB_STATE_SAMPLES), 0, "fe_hb odd");
	zassert_equal(differences(hb_out[0], hb_out[1], HB_OUT_SAMPLES), 0, "fe_hb out");
}

ZTEST(zdsp_kern, test_fe_hb)
{
	struct cost cost = {0};

	for (uint32_t blocks = 0; blocks <= 16; blocks += (blocks < 2 ? 1U : 7U)) {
		for (uint32_t groups = 0; groups <= 16; groups += (groups < 2 ? 1U : 7U)) {
			for (int offset = 0; offset < 4; offset++) {
				hb_case(blocks, groups, offset, &cost);
			}
		}
	}
	report("fe_hb", &cost);
}

ZTEST(zdsp_kern, test_copy_mirror)
{
	struct cost cost = {0};

	for (uint32_t blocks = 0; blocks <= 40; blocks = blocks < 3U ? blocks + 1U : blocks + 37U) {
		for (uint32_t offset = 0; offset < 3; offset++) {
			const int16_t *source_i = plane_i + 8U * offset;
			const int16_t *source_q = plane_q + 8U * offset;
			uint32_t start;
			unsigned int key;

			memset(hist, 0x5a, sizeof(hist));
			key = zdsp_vec_begin();
			start = zsdr_cycles();
			zdsp_copy_mirror(source_i, source_q, hist[0] + 8U * offset,
					 hist[0] + 1024 + 8U * offset, blocks);
			cost.kernel_cycles += zsdr_cycles() - start;
			zdsp_vec_end(key);
			start = zsdr_cycles();
			zdsp_copy_mirror_c(source_i, source_q, hist[1] + 8U * offset,
					   hist[1] + 1024 + 8U * offset, blocks);
			cost.model_cycles += zsdr_cycles() - start;
			cost.samples += 8U * blocks;
			zassert_equal(differences(hist[0], hist[1], HIST_SAMPLES), 0,
				      "copy_mirror %u blocks, offset %u", blocks, offset);
		}
	}
	report("copy_mirror", &cost);
}

ZTEST(zdsp_kern, test_pow_sum)
{
	struct cost cost = {0};

	for (uint32_t bins = 64; bins <= POW_BINS_MAX; bins *= 4) {
		uint32_t start, kernel_sum, model_sum;
		unsigned int key;

		fill(spectrum, 2 * bins, 2047, false);
		key = zdsp_vec_begin();
		start = zsdr_cycles();
		kernel_sum = zdsp_pow_sum(spectrum, bins);
		cost.kernel_cycles += zsdr_cycles() - start;
		zdsp_vec_end(key);
		start = zsdr_cycles();
		model_sum = zdsp_pow_sum_c(spectrum, bins);
		cost.model_cycles += zsdr_cycles() - start;
		cost.samples += bins;
		zassert_equal(kernel_sum, model_sum, "pow_sum, %u bins", bins);
	}
	report("pow_sum", &cost);
}
