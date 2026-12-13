/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The lib/dsp kernels that have a backend besides C (core, rs, fe, copy, pow, fft16, pack, fs4): the public function
 * and its C model (<name>_c) on the same fixed-seed random data, 16 byte aligned buffers, the
 * results equal to the last bit. Prints the cycles per sample of both. On the host the public names
 * are the models (the test then checks the aliases and the data layout), on a chip with a vector unit they are
 * its PIE kernels. The cases follow the pietest of apps/lora.
 */

#include <math.h>
#include <string.h>

#include <zephyr/ztest.h>
#include <zephyr/sys/crc.h>

#include <zdsp/copy.h>
#include <zdsp/fe.h>
#include <zdsp/fft16.h>
#include <zdsp/fs4.h>
#include <zdsp/pack.h>
#include <zdsp/pow.h>
#include <zdsp/rs.h>
#include <zdsp/zdsp.h>
#include <zsdr/util/cycles.h>
#include <zsdr/zsdr_dsp.h>

#include "../../../unit/zdsp_fft16/src/golden.h"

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
#define FFT_POINTS_MAX 4096
#define PACK_SAMPLES 320
#define PACK_GUARD 16
#define FS4_GROUPS_MAX 40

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
static ZDSP_ALIGN int16_t fft_table[FFT_POINTS_MAX];
/* The transforms' data (two of 2 * FFT_POINTS_MAX values) is the tap buffer: its test runs on its own. */
BUILD_ASSERT(sizeof(taps) >= 2U * 2U * FFT_POINTS_MAX * sizeof(int16_t));
static int16_t *const fft_data[2] = {taps, taps + 2 * FFT_POINTS_MAX};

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

/*
 * The vector unit of a chip may be one core's only (the policy of zdsp_vec_begin(), lib/dsp/Kconfig): the
 * tests pin their thread to the core that has it, and one test moves to the other. A running thread
 * cannot be pinned, so it suspends itself and a helper thread pins it and resumes it.
 */
#define PIE_CPU 1
#define HAS_CPU_PIN (IS_ENABLED(CONFIG_ZDSP_CAP_PIE_V2P2) && IS_ENABLED(CONFIG_SCHED_CPU_MASK))

#if HAS_CPU_PIN
static K_THREAD_STACK_DEFINE(pinner_stack, 1024);
static struct k_thread pinner_thread;
static K_SEM_DEFINE(pin_request, 0, 1);
static k_tid_t pin_target;
static int pin_cpu;

static void pinner_entry(void *unused1, void *unused2, void *unused3)
{
	ARG_UNUSED(unused1);
	ARG_UNUSED(unused2);
	ARG_UNUSED(unused3);
	for (;;) {
		k_sem_take(&pin_request, K_FOREVER);
		/* refused (-EINVAL) until the target is suspended */
		while (k_thread_cpu_pin(pin_target, pin_cpu) != 0) {
			k_usleep(100);
		}
		k_thread_resume(pin_target);
	}
}

static void pin_current_thread(int cpu)
{
	pin_target = k_current_get();
	pin_cpu = cpu;
	k_sem_give(&pin_request);
	k_thread_suspend(pin_target);
	zassert_equal(arch_curr_cpu()->id, (unsigned int)cpu, "thread is not on CPU %d after the pin", cpu);
}

static void start_pinner(void)
{
	k_thread_create(&pinner_thread, pinner_stack, K_THREAD_STACK_SIZEOF(pinner_stack), pinner_entry,
			NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT);
}

static void before_each(void *fixture)
{
	ARG_UNUSED(fixture);
	pin_current_thread(PIE_CPU);
}
#else
#define start_pinner()
#define before_each NULL
#endif

static void *suite_setup(void)
{
	zsdr_cycles_enable();
	start_pinner();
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

ZTEST_SUITE(zdsp_kern, NULL, suite_setup, before_each, after_each, NULL);

#define HAS_PIE (IS_ENABLED(CONFIG_ZDSP_CAP_PIE_S3) || IS_ENABLED(CONFIG_ZDSP_CAP_PIE_V2P1) || \
		 IS_ENABLED(CONFIG_ZDSP_CAP_PIE_V2P2))

/* One vector instruction through zdsp_vec_begin()/end(): the self test's value comes back unchanged. */
ZTEST(zdsp_kern, test_core_smoke)
{
	static ZDSP_ALIGN int16_t in[8] = {1, -2, 32767, -32768, 300, -400, 5000, -6000};
	static ZDSP_ALIGN int16_t out[8], model[8];
	unsigned int key;

	if (!HAS_PIE) {
		ztest_test_skip();
	}
	zdsp_core_smoke_c(model, in);
	zassert_mem_equal(model, in, sizeof(in), "the model is not a copy");
	key = zdsp_vec_begin();
	zdsp_core_smoke(out, in);
	zdsp_vec_end(key);
	zassert_mem_equal(out, in, sizeof(in), "the vector unit changed the value");
	assert_interrupts_on();
}

/* The CPU policy: usable on the core that has the unit, and where the policy lets the others run the model, not there. */
ZTEST(zdsp_kern, test_core_vec_usable_where_the_unit_is)
{
	if (!HAS_CPU_PIN) {
		ztest_test_skip();
	}
	zassert_true(zdsp_vec_usable(), "not usable on the core with the unit");
}

#if HAS_CPU_PIN
ZTEST(zdsp_kern, test_core_other_core_runs_the_model)
{
	static ZDSP_ALIGN int16_t in[8] = {7, -8, 9, -10, 11, -12, 13, -14};
	static ZDSP_ALIGN int16_t out[8];
	unsigned int key;

	if (!IS_ENABLED(CONFIG_ZDSP_VEC_OFF_CORE_FALLBACK_C)) {
		ztest_test_skip();
	}
	pin_current_thread(0);
	key = zdsp_vec_begin();
	const bool usable = zdsp_vec_usable();

	zdsp_core_smoke(out, in);
	zdsp_vec_end(key);
	zassert_false(usable, "usable on the core without the unit");
	zassert_mem_equal(out, in, sizeof(in), "the model's value is wrong on the other core");
	assert_interrupts_on();
	pin_current_thread(PIE_CPU);
	zassert_true(zdsp_vec_usable(), "not usable after the move back");
}
#endif

ZTEST(zdsp_kern, test_rs_vec)
{
	struct cost cost = {0};

	for (uint32_t vectors = 0; vectors <= 3; vectors++) {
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
			zassert_equal(out_i[0][0], out_i[1][0], "rs_vec I %d, model %d, %u vectors, offset %d", out_i[0][0],
				      out_i[1][0], vectors, offset);
			zassert_equal(out_q[0][0], out_q[1][0], "rs_vec Q %d, model %d, %u vectors, offset %d", out_q[0][0],
				      out_q[1][0], vectors, offset);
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

/* A job on the kernel (out_i[0], out_q[0]) and on the model (out_i[1], out_q[1]): the same results. */
static void rs_run_check(struct zdsp_rs_job kernel_job, struct cost *cost, const char *what)
{
	struct zdsp_rs_job model_job = kernel_job;
	uint32_t start;
	unsigned int key;

	model_job.oi = out_i[1];
	model_job.oq = out_q[1];
	key = zdsp_vec_begin();
	start = zsdr_cycles();
	zdsp_rs_run(&kernel_job);
	cost->kernel_cycles += zsdr_cycles() - start;
	zdsp_vec_end(key);
	start = zsdr_cycles();
	zdsp_rs_run_c(&model_job);
	cost->model_cycles += zsdr_cycles() - start;
	cost->samples += kernel_job.n;
	zassert_equal(kernel_job.n, model_job.n, "rs_run %s count", what);
	zassert_equal(kernel_job.pos, model_job.pos, "rs_run %s position", what);
	zassert_equal(differences(out_i[0], out_i[1], model_job.n), 0, "rs_run %s I", what);
	zassert_equal(differences(out_q[0], out_q[1], model_job.n), 0, "rs_run %s Q", what);
}

ZTEST(zdsp_kern, test_rs_run)
{
	static const uint8_t vector_counts[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 16};
	struct cost cost = {0};

	for (unsigned int index = 0; index < ARRAY_SIZE(vector_counts); index++) {
		for (int repetition = 0; repetition < 4; repetition++) {
			fill(taps, 129 * 8 * vector_counts[index], 16383, true);
			rs_run_check(rs_job_random(vector_counts[index], repetition, out_i[0], out_q[0]), &cost,
				     "random");
		}
	}
	report("rs_run", &cost);
}

/* Full scale taps and history (the sums saturate both ways), no output (nmax 0, pmax before pos), one, and a
 * position that wraps past 2^32. */
ZTEST(zdsp_kern, test_rs_run_edges)
{
	static const uint8_t vector_counts[] = {0, 1, 2, 3, 4, 5, 8, 16};
	struct cost cost = {0};

	fill(plane_i, PLANE_SAMPLES, 32767, true);
	fill(plane_q, PLANE_SAMPLES, 32767, true);
	for (unsigned int index = 0; index < ARRAY_SIZE(vector_counts); index++) {
		struct zdsp_rs_job job;

		fill(taps, 129 * 8 * vector_counts[index], 32767, true);
		job = rs_job_random(vector_counts[index], 0, out_i[0], out_q[0]);
		rs_run_check(job, &cost, "full scale");
		job.nmax = 0;
		rs_run_check(job, &cost, "nmax 0");
		job.nmax = 1;
		rs_run_check(job, &cost, "nmax 1");
		job.nmax = 37;
		job.pmax = job.pos - 1U;
		rs_run_check(job, &cost, "pmax before pos");
		job.pos = (1023U << 22) | 0x2ABCDEU;
		job.pmax = job.pos + (70U << 22);
		rs_run_check(job, &cost, "position wrap");
	}
	report("rs_run_edges", &cost);
}

/* One output on planes and taps of one extreme value each: the sum is +-2^37 at most, the result saturates. */
ZTEST(zdsp_kern, test_rs_vec_extremes)
{
	static const uint8_t vector_counts[] = {0, 1, 2, 3, 4, 5, 8, 16, ZDSP_RS_NVEC_MAX};
	static const int16_t extremes[] = {INT16_MIN, INT16_MAX};
	struct cost cost = {0};

	for (unsigned int index = 0; index < ARRAY_SIZE(vector_counts); index++) {
		for (unsigned int data = 0; data < 2; data++) {
			for (unsigned int tap = 0; tap < 2; tap++) {
				const uint32_t vectors = vector_counts[index];
				const int offset = (int)(data + 2U * tap) * 3;
				uint32_t start;
				unsigned int key;

				for (uint32_t sample = 0; sample < 8U * vectors + 8U; sample++) {
					plane_i[offset + sample] = extremes[data];
					plane_q[offset + sample] = extremes[1U - data];
				}
				for (uint32_t sample = 0; sample < 8U * vectors; sample++) {
					taps[sample] = extremes[tap];
				}
				key = zdsp_vec_begin();
				start = zsdr_cycles();
				zdsp_rs_vec(plane_i + offset, plane_q + offset, taps, vectors, out_i[0], out_q[0]);
				cost.kernel_cycles += zsdr_cycles() - start;
				zdsp_vec_end(key);
				start = zsdr_cycles();
				zdsp_rs_vec_c(plane_i + offset, plane_q + offset, taps, vectors, out_i[1], out_q[1]);
				cost.model_cycles += zsdr_cycles() - start;
				cost.samples += 8U * vectors;
				zassert_equal(out_i[0][0], out_i[1][0], "rs_vec I, %u vectors, %d %d", vectors, data, tap);
				zassert_equal(out_q[0][0], out_q[1][0], "rs_vec Q, %u vectors, %d %d", vectors, data, tap);
			}
		}
	}
	report("rs_vec_extremes", &cost);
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

/* The job on the kernel (hist[0]) and on the model (hist[1]), the constants set: the same histories. */
static void fe_run_check(uint32_t blocks, uint32_t flags, uint32_t mirror, struct cost *cost, const char *what)
{
	struct zdsp_fe_job kernel_job = fe_job(blocks, flags, mirror, hist[0]);
	struct zdsp_fe_job model_job = fe_job(blocks, flags, mirror, hist[1]);
	uint32_t start;
	unsigned int key;

	key = zdsp_vec_begin();
	start = zsdr_cycles();
	zdsp_fe_run(&kernel_job);
	cost->kernel_cycles += zsdr_cycles() - start;
	zdsp_vec_end(key);
	start = zsdr_cycles();
	zdsp_fe_run_c(&model_job);
	cost->model_cycles += zsdr_cycles() - start;
	cost->samples += 8U * blocks;
	zassert_equal(differences(hist[0], hist[1], HIST_SAMPLES), 0, "fe_run %s, %u blocks, flags %u, mirror %u",
		      what, blocks, flags, mirror);
}

ZTEST(zdsp_kern, test_fe_run)
{
	static const int gains[] = {128, 256, 3000, 7680};
	static const uint32_t mirrors[] = {512U, 0U, 200U, 8U, 24U};
	struct cost cost = {0};

	for (int gain_index = 0; gain_index < 4; gain_index++) {
		for (int flag_set = 0; flag_set < 20; flag_set++) {
			const int gain = gains[gain_index];
			const uint32_t blocks = (flag_set & 3) == 0 ? 8U : 40U;

			fe_prepare(gain, MIN(32767, 32767 * 256 / gain), 0x00ab1234U);
			fe_run_check(blocks, (uint32_t)(flag_set & 3), mirrors[flag_set >> 2], &cost, "gain");
		}
	}
	report("fe_run", &cost);
}

/* The extremes in every stage, at the gain 1 whose product cannot overflow: the DC subtraction saturates
 * (the DC at the opposite extreme), the phasors are -32768 (its product with -32768 is 32768, the model
 * wraps it where the vector multiply saturates), the inverted Q saturates, and no block, one block. */
ZTEST(zdsp_kern, test_fe_run_extremes)
{
	static const uint32_t block_counts[] = {0, 1, 3, 8};
	struct cost cost = {0};

	for (unsigned int pattern = 0; pattern < 4; pattern++) {
		for (unsigned int flag_set = 0; flag_set < 4; flag_set++) {
			for (unsigned int index = 0; index < ARRAY_SIZE(block_counts); index++) {
				const bool negative = pattern != 1U;

				fe_prepare(256, 32767, 0x00ab1234U);
				for (int k = 0; k < 8; k++) {
					fe_coef[8 + k] = INT16_MIN;
					fe_coef[16 + k] = pattern == 3U ? 150 : (negative ? INT16_MAX : INT16_MIN);
					fe_coef[24 + k] = pattern == 3U ? -90 : (negative ? INT16_MAX : INT16_MIN);
					fe_coef[40 + k] = pattern == 2U ? INT16_MAX : INT16_MIN;
					fe_coef[48 + k] = INT16_MIN;
				}
				for (int i = 0; i < TAB_SAMPLES; i++) {
					cos_tab[i] = pattern == 2U ? INT16_MAX : INT16_MIN;
				}
				if (pattern == 3U) {
					fill(fe_iq + 2, 2 * 8 * 40, 32767, true);
				} else {
					for (int i = 0; i < 2 * 8 * 40; i++) {
						fe_iq[2 + i] = negative ? INT16_MIN : INT16_MAX;
					}
				}
				fe_run_check(block_counts[index], flag_set, 512U, &cost, "extremes");
			}
		}
	}
	report("fe_run_extremes", &cost);
}

/* The kernel and the model on hb_input and the scratch arrays hb_even[0], hb_odd[0] (the model's get a copy). */
static void hb_run_check(uint32_t blocks, uint32_t groups, int offset, struct cost *cost)
{
	struct zdsp_fe_hb_job jobs[2];
	uint32_t start;
	unsigned int key;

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
	zassert_equal(differences(hb_even[0], hb_even[1], HB_STATE_SAMPLES), 0, "fe_hb even, %u blocks, %u groups, offset %u", blocks,
		      groups, offset);
	zassert_equal(differences(hb_odd[0], hb_odd[1], HB_STATE_SAMPLES), 0, "fe_hb odd");
	zassert_equal(differences(hb_out[0], hb_out[1], HB_OUT_SAMPLES), 0, "fe_hb out");
}

static void hb_case(uint32_t blocks, uint32_t groups, int offset, struct cost *cost)
{
	fill(hb_input, HB_INPUT_SAMPLES, ((blocks + groups) & 1U) ? 32767 : 4095, true);
	fill(hb_even[0], HB_STATE_SAMPLES, ((blocks + groups) & 2U) ? 32767 : 4095, true);
	fill(hb_odd[0], HB_STATE_SAMPLES, ((blocks + groups) & 2U) ? 32767 : 4095, true);
	hb_run_check(blocks, groups, offset, cost);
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

/* The samples that make every tap's product of output 0 as large as it can be (the sign of the tap, at the
 * extreme: the sum is 51862 times 2^15 and saturates, both ways), the first group's later outputs random
 * extremes; the scratch arrays are the whole window, so no input blocks. */
ZTEST(zdsp_kern, test_fe_hb_saturation)
{
	struct cost cost = {0};

	for (unsigned int sign_set = 0; sign_set < 2; sign_set++) {
		for (uint32_t groups = 1; groups <= 3; groups++) {
			fill(hb_even[0], HB_STATE_SAMPLES, 32767, true);
			fill(hb_odd[0], HB_STATE_SAMPLES, 32767, true);
			for (uint32_t k = 0; k < 12U; k++) {
				for (uint32_t part = 0; part < 2U; part++) {
					const bool positive = (hb_taps[k] > 0) == (sign_set == 0U);

					hb_even[0][2U * (k + 1U) + part] = positive ? INT16_MAX : INT16_MIN;
				}
			}
			for (uint32_t part = 0; part < 2U; part++) {
				hb_odd[0][4U + part] = sign_set == 0U ? INT16_MAX : INT16_MIN;
			}
			hb_run_check(0, groups, 0, &cost);
			zassert_equal(hb_out[0][8], sign_set == 0U ? INT16_MAX : INT16_MIN, "output 0 does not saturate");
		}
	}
	report("fe_hb_saturation", &cost);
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

static ZDSP_ALIGN int16_t pack_src[2][PACK_SAMPLES];
static ZDSP_ALIGN int8_t pack_dst[2][2][PACK_SAMPLES + 2 * PACK_GUARD];

/* The block pack against its model: lengths around the 16 sample block and with odd tails, every source alignment
 * (q at another one than i), the output at offsets 0, 5, 10 and 15 (the same for both planes), over the int16 range with its extremes, the ring's +-8192 and the values at the shift's steps. */
ZTEST(zdsp_kern, test_pack_planes_shr6)
{
	static const uint32_t lengths[] = {0, 1, 2, 3, 15, 16, 17, 31, 32, 33, 47, 63, 64, 65, 99, 100, 127, 257};
	struct cost cost = {0};

	for (uint32_t round = 0; round < 3U; round++) {
		/* Full range with extremes, then +-8192 (one past int8 at the top), then +-130 * 64. */
		const int32_t range = round == 0U ? 32767 : (round == 1U ? 8192 : 130 * 64);

		fill(pack_src[0], PACK_SAMPLES, range, round == 0U);
		fill(pack_src[1], PACK_SAMPLES, range, round == 0U);
		pack_src[0][5] = 8191;
		pack_src[1][6] = -8192;
		pack_src[0][7] = INT16_MIN;
		pack_src[1][8] = INT16_MAX;
		for (uint32_t k = 0; k < ARRAY_SIZE(lengths); k++) {
			for (uint32_t src_offset = 0; src_offset < 4U; src_offset++) {
				for (uint32_t dst_offset = 0; dst_offset < 18U; dst_offset += 5U) {
					const uint32_t count = lengths[k];
					uint32_t start;
					unsigned int key;

					memset(pack_dst, 0x5a, sizeof(pack_dst));
					key = zdsp_vec_begin();
					start = zsdr_cycles();
					zdsp_pack_planes_shr6(pack_dst[0][0] + PACK_GUARD + dst_offset,
							      pack_dst[0][1] + PACK_GUARD + dst_offset,
							      pack_src[0] + src_offset,
							      pack_src[1] + (src_offset + 1U) % 4U, count);
					cost.kernel_cycles += zsdr_cycles() - start;
					zdsp_vec_end(key);
					start = zsdr_cycles();
					zdsp_pack_planes_shr6_c(pack_dst[1][0] + PACK_GUARD + dst_offset,
								pack_dst[1][1] + PACK_GUARD + dst_offset,
								pack_src[0] + src_offset,
								pack_src[1] + (src_offset + 1U) % 4U, count);
					cost.model_cycles += zsdr_cycles() - start;
					cost.samples += count;
					zassert_mem_equal(pack_dst[0], pack_dst[1], sizeof(pack_dst[0]),
							  "pack range %d count %u src %u dst %u", range, count,
							  src_offset, dst_offset);
				}
			}
		}
	}
	report("pack_planes_shr6", &cost);
}

static ZDSP_ALIGN int16_t fs4_plane[2][2][8 * FS4_GROUPS_MAX];

/* The -fs/4 mixer against its model: group counts from one to the plane size, over the int16 range with its extremes
 * (the minimum wraps when negated, the vector multiply truncates), every input at 16 byte alignment. */
ZTEST(zdsp_kern, test_fs4_rotate_planes)
{
	static const uint32_t groups_list[] = {0, 1, 2, 3, 4, 5, 7, 8, 16, 33, FS4_GROUPS_MAX};
	struct cost cost = {0};

	for (uint32_t round = 0; round < 3U; round++) {
		const int32_t range = round == 0U ? 32767 : (round == 1U ? 8192 : 130 * 64);

		for (uint32_t k = 0; k < ARRAY_SIZE(groups_list); k++) {
			const uint32_t groups = groups_list[k];
			uint32_t start;
			unsigned int key;

			fill(fs4_plane[0][0], 8U * FS4_GROUPS_MAX, range, round == 0U);
			fill(fs4_plane[0][1], 8U * FS4_GROUPS_MAX, range, round == 0U);
			/* the minimum in every lane phase of both planes: its negation wraps */
			for (uint32_t lane = 0; lane < 4U; lane++) {
				fs4_plane[0][0][lane] = INT16_MIN;
				fs4_plane[0][1][lane + 2U] = INT16_MIN;
			}
			memcpy(fs4_plane[1], fs4_plane[0], sizeof(fs4_plane[0]));
			key = zdsp_vec_begin();
			start = zsdr_cycles();
			zdsp_fs4_rotate_planes(fs4_plane[0][0], fs4_plane[0][1], groups);
			cost.kernel_cycles += zsdr_cycles() - start;
			zdsp_vec_end(key);
			start = zsdr_cycles();
			zdsp_fs4_rotate_planes_c(fs4_plane[1][0], fs4_plane[1][1], groups);
			cost.model_cycles += zsdr_cycles() - start;
			cost.samples += 8U * groups;
			zassert_mem_equal(fs4_plane[0], fs4_plane[1], sizeof(fs4_plane[0]),
					  "fs4 range %d groups %u", range, groups);
		}
	}
	report("fs4_rotate_planes", &cost);
}

/* The kernel's sum and the model's on spectrum[0 .. 2 bins), asserted equal. */
static void pow_check(uint32_t bins, struct cost *cost, const char *what)
{
	uint32_t start, kernel_sum, model_sum;
	unsigned int key;

	key = zdsp_vec_begin();
	start = zsdr_cycles();
	kernel_sum = zdsp_pow_sum(spectrum, bins);
	cost->kernel_cycles += zsdr_cycles() - start;
	zdsp_vec_end(key);
	start = zsdr_cycles();
	model_sum = zdsp_pow_sum_c(spectrum, bins);
	cost->model_cycles += zsdr_cycles() - start;
	cost->samples += bins;
	zassert_equal(kernel_sum, model_sum, "pow_sum %s, %u bins: %u, model %u", what, bins, kernel_sum,
		      model_sum);
}

ZTEST(zdsp_kern, test_pow_sum)
{
	struct cost cost = {0};

	for (uint32_t bins = 64; bins <= POW_BINS_MAX; bins *= 4) {
		fill(spectrum, 2 * bins, 2047, false);
		pow_check(bins, &cost, "small");
	}
	report("pow_sum", &cost);
}

/* The int16 value at the start of the exact sum's terms, see pow_exact_case(). */
static const int16_t pow_exact_terms[4] = {32767, 362, 32767, 5};

/* Four values whose squares sum to 2^31 - 1 (32767^2 twice, 362^2, 5^2) in zeros: at the start of the spectrum
 * (place 0), at its end (1) or spread by 266 values, a different chunk of the P4 and S31 kernels each (2); then the
 * last one a little less (the sum stays exact), and one more value 1 (the sum saturates). */
static void pow_exact_case(uint32_t bins, uint32_t place, struct cost *cost)
{
	static const uint32_t spread[3] = {8, 8, 266};
	const uint32_t values = 2U * bins;

	memset(spectrum, 0, sizeof(spectrum[0]) * values);
	for (uint32_t term = 0; term < 4; term++) {
		const uint32_t at = place == 1U ? values - 4U + term : (term * spread[place]) % values;

		spectrum[at] = pow_exact_terms[term];
	}
	pow_check(bins, cost, "2^31 - 1");
	spectrum[place == 1U ? values - 1U : (3U * spread[place]) % values] = 4;
	pow_check(bins, cost, "just below 2^31 - 1");
	spectrum[place == 1U ? values - 1U : (3U * spread[place]) % values] = 5;
	spectrum[1] = 1;
	pow_check(bins, cost, "2^31");
}

/* Counts of vectors around the loop's pair step and the chunk of the P4 and S31 kernels (32 vectors, 128 bins), the
 * minimum and maximum in every lane, and sums at 2^31. The S3's 40 bit accumulator wraps from 2^39 on, so
 * full scale data stays at 128 bins there (the P4 and S31 kernels sum in chunks and saturate for any count). */
ZTEST(zdsp_kern, test_pow_sum_edges)
{
	static const uint32_t bin_counts[] = {0, 4, 8, 12, 16, 20, 124, 128, 132, 136, 144, 148, 152, 260, 272, 276, 516, 1024};
	const uint32_t full_scale_bins_max = (IS_ENABLED(CONFIG_ZDSP_CAP_PIE_V2P1) || IS_ENABLED(CONFIG_ZDSP_CAP_PIE_V2P2)) ?
						   POW_BINS_MAX : 128U;
	struct cost cost = {0};

	for (uint32_t index = 0; index < ARRAY_SIZE(bin_counts); index++) {
		const uint32_t bins = bin_counts[index];

		for (uint32_t pattern = 0; pattern < 3 && bins <= full_scale_bins_max; pattern++) {
			for (uint32_t value = 0; value < 2U * bins; value++) {
				spectrum[value] = pattern == 0 ? INT16_MIN
						  : (pattern == 1 ? INT16_MAX : random_value(32767, true));
			}
			pow_check(bins, &cost, "full scale");
		}
		for (uint32_t place = 0; place < 3 && bins >= 16U; place++) {
			pow_exact_case(bins, place, &cost);
		}
	}
	report("pow_sum_edges", &cost);
}

/* Loop counts of one and two vectors in a row, across kernels. A P4 hardware loop of count 1 would make the next
 * loop that runs do one iteration only (doc/dev/_chips/02-p4.md), a fault that shows in the call after. */
ZTEST(zdsp_kern, test_loop_counts_back_to_back)
{
	static const uint32_t bin_counts[] = {4, 8, 4, 12, 16, 4, 20, 8, 144, 4, 148, 152};
	static const uint32_t rs_counts[] = {1, 2, 1, 3, 2, 1, 1, 4};
	struct cost cost = {0};

	for (uint32_t round = 0; round < ARRAY_SIZE(bin_counts); round++) {
		fill(spectrum, 2 * bin_counts[round], 2047, false);
		pow_check(bin_counts[round], &cost, "back to back");
		fill(taps, 129 * 8 * 4, 16383, true);
		rs_run_check(rs_job_random(rs_counts[round % ARRAY_SIZE(rs_counts)], (int)round, out_i[0], out_q[0]),
			     &cost, "back to back");
		memset(hist, 0x5a, sizeof(hist));
		zdsp_copy_mirror_c(plane_i, plane_q, hist[1], hist[1] + 1024, 1U + round % 3U);
		{
			const unsigned int key = zdsp_vec_begin();

			zdsp_copy_mirror(plane_i, plane_q, hist[0], hist[0] + 1024, 1U + round % 3U);
			zdsp_vec_end(key);
		}
		zassert_equal(differences(hist[0], hist[1], HIST_SAMPLES), 0, "copy_mirror back to back, round %u",
			      round);
		{
			const uint32_t points = 8U << (round % 3U);

			zdsp_fft16_twiddles(fft_table, points);
			fill(fft_data[0], 2U * points, 2047, false);
			memcpy(fft_data[1], fft_data[0], 2U * points * sizeof(int16_t));
			zdsp_fft16_run_c(fft_data[1], points, fft_table);
			{
				const unsigned int key = zdsp_vec_begin();

				zdsp_fft16_run(fft_data[0], points, fft_table);
				zdsp_vec_end(key);
			}
			zassert_equal(differences(fft_data[0], fft_data[1], 2U * points), 0,
				      "fft16 back to back, round %u", round);
		}
	}
}

#if HAS_CPU_PIN
/* Under the policy "C model on the other core" every public kernel of the S31 gives the model's bits on CPU 0
 * (and does not fault there): one case of each against its _c, between begin and end as the callers do. */
static void other_core_copy_pack_fs4(void)
{
	static ZDSP_ALIGN int16_t planes[2][2][8 * 3];
	unsigned int key;

	memset(hist, 0x5a, sizeof(hist));
	zdsp_copy_mirror_c(plane_i, plane_q, hist[1], hist[1] + 1024, 3);
	key = zdsp_vec_begin();
	zdsp_copy_mirror(plane_i, plane_q, hist[0], hist[0] + 1024, 3);
	zdsp_vec_end(key);
	zassert_equal(differences(hist[0], hist[1], HIST_SAMPLES), 0, "copy_mirror on CPU 0");

	fill(planes[0][0], 8 * 3, 32767, true);
	fill(planes[0][1], 8 * 3, 32767, true);
	memcpy(planes[1], planes[0], sizeof(planes[0]));
	zdsp_fs4_rotate_planes_c(planes[1][0], planes[1][1], 3);
	key = zdsp_vec_begin();
	zdsp_fs4_rotate_planes(planes[0][0], planes[0][1], 3);
	zdsp_vec_end(key);
	zassert_mem_equal(planes[0], planes[1], sizeof(planes[0]), "fs4 on CPU 0");

	fill(pack_src[0], PACK_SAMPLES, 32767, true);
	fill(pack_src[1], PACK_SAMPLES, 32767, true);
	memset(pack_dst, 0x5a, sizeof(pack_dst));
	zdsp_pack_planes_shr6_c(pack_dst[1][0] + PACK_GUARD + 3, pack_dst[1][1] + PACK_GUARD + 3, pack_src[0] + 1,
				pack_src[1] + 2, 100);
	key = zdsp_vec_begin();
	zdsp_pack_planes_shr6(pack_dst[0][0] + PACK_GUARD + 3, pack_dst[0][1] + PACK_GUARD + 3, pack_src[0] + 1,
			      pack_src[1] + 2, 100);
	zdsp_vec_end(key);
	zassert_mem_equal(pack_dst[0], pack_dst[1], sizeof(pack_dst[0]), "pack on CPU 0");
}

static void other_core_rs_pow_fe(void)
{
	struct cost cost = {0};
	unsigned int key;

	fill(taps, 24, 16383, true);
	zdsp_rs_vec_c(plane_i + 3, plane_q + 3, taps, 3, out_i[1], out_q[1]);
	key = zdsp_vec_begin();
	zdsp_rs_vec(plane_i + 3, plane_q + 3, taps, 3, out_i[0], out_q[0]);
	zdsp_vec_end(key);
	zassert_equal(out_i[0][0], out_i[1][0], "rs_vec I on CPU 0");
	zassert_equal(out_q[0][0], out_q[1][0], "rs_vec Q on CPU 0");
	fill(taps, 129 * 8 * 4, 16383, true);
	rs_run_check(rs_job_random(4, 0, out_i[0], out_q[0]), &cost, "on CPU 0");
	fill(spectrum, 2 * 144, 2047, false);
	pow_check(144, &cost, "on CPU 0");
	fe_prepare(256, 32767, 0x00ab1234U);
	fe_run_check(8, 3, 24, &cost, "on CPU 0");
	hb_case(3, 3, 1, &cost);
}

ZTEST(zdsp_kern, test_every_kernel_on_the_other_core)
{
	if (!IS_ENABLED(CONFIG_ZDSP_VEC_OFF_CORE_FALLBACK_C)) {
		ztest_test_skip();
	}
	pin_current_thread(0);
	other_core_copy_pack_fs4();
	other_core_rs_pow_fe();
	pin_current_thread(PIE_CPU);
}
#endif

/* The transform of the kernel and of its model on every size the callers use: 8 points (the link app's
 * smallest receive FFT) to 4096 (the soft LoRa receiver at spreading factor 12), small values and full
 * scale ones, and on the P4 the 2 and 4 points that the kernel leaves to the model. The cycles of each
 * size are printed too (a line each: the cost of a run varies with its size). */
ZTEST(zdsp_kern, test_fft16)
{
	struct cost cost = {0};
	char size_name[16];

	for (uint32_t points = IS_ENABLED(CONFIG_ZDSP_CAP_PIE_V2P1) ? 2U : 8U; points <= FFT_POINTS_MAX;
	     points *= 2U) {
		struct cost size_cost = {0};

		zdsp_fft16_twiddles(fft_table, points);
		for (int extremes = 0; extremes < 2; extremes++) {
			uint32_t start;
			unsigned int key;

			fill(fft_data[0], 2U * points, extremes ? 32767 : 2047, extremes);
			memcpy(fft_data[1], fft_data[0], 2U * points * sizeof(int16_t));
			key = zdsp_vec_begin();
			start = zsdr_cycles();
			zdsp_fft16_run(fft_data[0], points, fft_table);
			size_cost.kernel_cycles += zsdr_cycles() - start;
			zdsp_vec_end(key);
			start = zsdr_cycles();
			zdsp_fft16_run_c(fft_data[1], points, fft_table);
			size_cost.model_cycles += zsdr_cycles() - start;
			size_cost.samples += points;
			zassert_equal(differences(fft_data[0], fft_data[1], 2U * points), 0,
				      "fft16, %u points, extremes %d", points, extremes);
		}
		snprintk(size_name, sizeof(size_name), "fft16_%u", points);
		report(size_name, &size_cost);
		cost.kernel_cycles += size_cost.kernel_cycles;
		cost.model_cycles += size_cost.model_cycles;
		cost.samples += size_cost.samples;
	}
	report("fft16", &cost);
}

/* The table of the library against the formulas the callers had before it, in the single precision of
 * this target's libm (the golden of tests/unit/zdsp_fft16 was recorded with the host's):
 * - apps/link: lrintf(32767 cosf(tau r / n)), the same with sinf, tau as a float, n 8 to 256;
 * - the MicroPython Scan: its q15() of cosf and sinf at n 256, the angle from tau 6.2831853f;
 * - apps/ubertooth's constant table and the soft LoRa receiver's double formula: the records of golden.h. */
static int16_t q15_scan(float value)
{
	const float scaled = value * 32767.0f;
	const int32_t rounded = (int32_t)(scaled < 0.0f ? scaled - 0.5f : scaled + 0.5f);

	return (int16_t)(rounded > 32767 ? 32767 : (rounded < -32768 ? -32768 : rounded));
}

static uint32_t reversed_bits(uint32_t value, uint32_t bits)
{
	uint32_t reversed = 0;

	for (uint32_t bit = 0; bit < bits; bit++) {
		reversed |= ((value >> bit) & 1U) << (bits - 1U - bit);
	}
	return reversed;
}

ZTEST(zdsp_kern, test_fft16_twiddles_equal_the_old_float_formulas)
{
	static int16_t old_table[FFT_POINTS_MAX];

	for (uint32_t points = 8; points <= 256; points *= 2U) {
		const uint32_t bits = 31U - (uint32_t)__builtin_clz(points);

		for (uint32_t i = 0; i < points / 2U; i++) {
			const float angle = ZSDR_TAU_F * (float)reversed_bits(i, bits - 1U) / (float)points;

			old_table[2U * i] = (int16_t)lrintf(32767.0f * cosf(angle));
			old_table[2U * i + 1U] = (int16_t)lrintf(32767.0f * sinf(angle));
		}
		zdsp_fft16_twiddles(fft_table, points);
		zassert_equal(differences(fft_table, old_table, points), 0, "link table, %u points",
			      points);
	}
	for (uint32_t i = 0; i < 128U; i++) {
		const float angle = 6.2831853f * (float)reversed_bits(i, 7U) / 256.0f;

		old_table[2U * i] = q15_scan(cosf(angle));
		old_table[2U * i + 1U] = q15_scan(sinf(angle));
	}
	zdsp_fft16_twiddles(fft_table, 256U);
	zassert_equal(differences(fft_table, old_table, 256U), 0, "scan table");
}

static uint32_t pair_at(const int16_t *values, uint32_t index)
{
	return (uint16_t)values[index] | ((uint32_t)(uint16_t)values[index + 1U] << 16);
}

/* Every table the callers made before, as recorded on the host (the CRC of the table and its first and last
 * pair): with the target's double libm too. */
ZTEST(zdsp_kern, test_fft16_twiddles_equal_the_recorded_tables)
{
	for (uint32_t i = 0; i < ARRAY_SIZE(tab_recs); i++) {
		const struct tab_rec *rec = &tab_recs[i];

		zdsp_fft16_twiddles(fft_table, rec->n);
		zassert_equal(crc32_ieee((const uint8_t *)fft_table, rec->n * sizeof(int16_t)), rec->crc,
			      "table %d, %u points", rec->table, rec->n);
		zassert_equal(pair_at(fft_table, 0U), rec->first, "table %d, %u points, first", rec->table,
			      rec->n);
		zassert_equal(pair_at(fft_table, rec->n - 2U), rec->last, "table %d, %u points, last",
			      rec->table, rec->n);
	}
}
