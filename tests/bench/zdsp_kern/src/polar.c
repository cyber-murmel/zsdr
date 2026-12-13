/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The approximate phase and magnitude of lib/dsp/polar: the public name (the CORDIC unit where the chip has
 * one, else the C reference) against the C reference and the bit exact zdsp_atan2_bangle(), over the corners,
 * the axes and zero, every sample of the +-300 square and random samples of the whole int16 plane; and the
 * cycles per sample of the public name, of the reference and of the bit exact angle alone. On a chip without
 * the unit the public name is the reference: the test then holds the reference to the bit exact angle.
 */

#include <zephyr/ztest.h>

#include <zdsp/atan2.h>
#include <zdsp/polar.h>
#include <zsdr/util/cycles.h>

#define BLOCK_SAMPLES 512
#define SQUARE_RADIUS 300
#define RANDOM_BLOCKS 64
#define TIMED_REPEATS 8
#define HALVED_ABOVE 23169
#define TURN 65536
/* The unit is within ZDSP_POLAR_CORDIC_EXACT_PHASE_STEPS of the exact angle; the model is as far as the bit exact atan2. */
#define EXACT_PHASE_BOUND_STEPS \
	(IS_ENABLED(CONFIG_ZDSP_CAP_CORDIC) && !IS_ENABLED(CONFIG_ZDSP_POLAR_FORCE_C) \
		 ? ZDSP_POLAR_CORDIC_EXACT_PHASE_STEPS \
		 : ZDSP_POLAR_REF_PHASE_STEPS)

static int16_t in_i[BLOCK_SAMPLES], in_q[BLOCK_SAMPLES];
static int16_t phase_out[BLOCK_SAMPLES], phase_ref[BLOCK_SAMPLES], phase_exact[BLOCK_SAMPLES];
static uint16_t magnitude_out[BLOCK_SAMPLES], magnitude_ref[BLOCK_SAMPLES];
static uint32_t polar_rng = 0xBADC0DEU;

struct worst {
	uint32_t samples;
	uint32_t phase_steps;
	uint32_t exact_phase_milli_steps;
	uint32_t small_magnitude_steps;
	uint32_t large_magnitude_steps;
};

/* The distance of two binary angles around the turn. */
static uint32_t angle_distance(int32_t first, int32_t second)
{
	const uint32_t distance = (uint32_t)(first - second) & (TURN - 1U);

	return distance > TURN / 2U ? TURN - distance : distance;
}

static uint32_t magnitude_distance(uint16_t first, uint16_t second)
{
	return first > second ? first - second : second - first;
}

static uint32_t max_of(uint32_t first, uint32_t second)
{
	return first > second ? first : second;
}

/* The phase of the exact angle (float arctangent, 1e-5 rad), in milli steps from the output's. */
static uint32_t exact_distance_milli_steps(int16_t phase, int16_t imag, int16_t real)
{
	const float steps_per_radian = TURN / (2.0f * 3.14159265f);
	float error = (float)phase - zdsp_atan2_rad(imag, real) * steps_per_radian;

	error = error - TURN * (float)(int)(error / TURN + (error < 0.0f ? -0.5f : 0.5f));
	return (uint32_t)((error < 0.0f ? -error : error) * 1000.0f);
}

static void check_block(uint32_t sample_count, struct worst *worst)
{
	zdsp_polar_run(in_i, in_q, phase_out, magnitude_out, sample_count);
	zdsp_polar_run_c(in_i, in_q, phase_ref, magnitude_ref, sample_count);
	for (uint32_t k = 0; k < sample_count; k++) {
		const bool large = in_i[k] > HALVED_ABOVE || in_i[k] < -HALVED_ABOVE || in_q[k] > HALVED_ABOVE ||
				   in_q[k] < -HALVED_ABOVE;
		const uint32_t magnitude_error = magnitude_distance(magnitude_out[k], magnitude_ref[k]);
		const uint32_t phase_error =
			angle_distance(phase_out[k], zdsp_atan2_bangle(in_q[k], in_i[k]));

		const uint32_t exact_error = exact_distance_milli_steps(phase_out[k], in_q[k], in_i[k]);

		worst->phase_steps = max_of(worst->phase_steps, phase_error);
		worst->exact_phase_milli_steps = max_of(worst->exact_phase_milli_steps, exact_error);
		zassert_true(exact_error <= EXACT_PHASE_BOUND_STEPS * 1000U, "phase of (%d, %d): %d, %u/1000 steps from exact",
			     in_i[k], in_q[k], phase_out[k], exact_error);
		if (large) {
			worst->large_magnitude_steps = max_of(worst->large_magnitude_steps, magnitude_error);
		} else {
			worst->small_magnitude_steps = max_of(worst->small_magnitude_steps, magnitude_error);
		}
		zassert_true(phase_error <= ZDSP_POLAR_CORDIC_PHASE_STEPS, "phase of (%d, %d): %d, bit exact %d",
			     in_i[k], in_q[k], phase_out[k], (int)zdsp_atan2_bangle(in_q[k], in_i[k]));
		zassert_true(magnitude_error <= (large ? ZDSP_POLAR_CORDIC_LARGE_MAGNITUDE_STEPS
						       : ZDSP_POLAR_CORDIC_MAGNITUDE_STEPS),
			     "magnitude of (%d, %d): %u, reference %u", in_i[k], in_q[k], magnitude_out[k],
			     magnitude_ref[k]);
	}
	worst->samples += sample_count;
}

static void report_worst(const char *name, const struct worst *worst)
{
	printk("zdsp_kern polar %s: %u samples, phase %u steps from the bit exact angle, %u/1000 steps from the exact one, magnitude %u (small) "
	       "%u (large) from the reference\n",
	       name, worst->samples, worst->phase_steps, worst->exact_phase_milli_steps, worst->small_magnitude_steps,
	       worst->large_magnitude_steps);
}

/* A signed sample of the whole int16 range, or when small of -2048 .. 2047. */
static int16_t random_sample(bool small)
{
	polar_rng = polar_rng * 1664525U + 1013904223U;
	return (int16_t)((int16_t)(polar_rng >> 16) >> (small ? 4 : 0));
}

ZTEST(zdsp_kern, test_polar_edges_axes_corners_and_zero)
{
	static const int16_t values[] = {-32768, -32767, -23170, -23169, -1, 0, 1, 23169, 23170, 32766, 32767};
	struct worst worst = {0};
	uint32_t count = 0;

	for (uint32_t a = 0; a < ARRAY_SIZE(values); a++) {
		for (uint32_t b = 0; b < ARRAY_SIZE(values); b++) {
			in_i[count] = values[a];
			in_q[count] = values[b];
			count++;
		}
	}
	check_block(count, &worst);
	report_worst("edges", &worst);
}

ZTEST(zdsp_kern, test_polar_zero_is_exactly_zero)
{
	const int16_t zero = 0;
	int16_t phase = 1;
	uint16_t magnitude = 1;

	zdsp_polar_run(&zero, &zero, &phase, &magnitude, 1);
	zassert_equal(phase, 0);
	zassert_equal(magnitude, 0);
}

ZTEST(zdsp_kern, test_polar_square_around_zero)
{
	struct worst worst = {0};
	uint32_t count = 0;

	for (int32_t real = -SQUARE_RADIUS; real <= SQUARE_RADIUS; real++) {
		for (int32_t imag = -SQUARE_RADIUS; imag <= SQUARE_RADIUS; imag++) {
			in_i[count] = (int16_t)real;
			in_q[count] = (int16_t)imag;
			if (++count == BLOCK_SAMPLES) {
				check_block(count, &worst);
				count = 0;
			}
		}
	}
	check_block(count, &worst);
	report_worst("square", &worst);
}

ZTEST(zdsp_kern, test_polar_random_samples_of_the_whole_plane)
{
	struct worst worst = {0};

	for (uint32_t block = 0; block < RANDOM_BLOCKS; block++) {
		for (uint32_t k = 0; k < BLOCK_SAMPLES; k++) {
			in_i[k] = random_sample(block % 4U == 0U);
			in_q[k] = random_sample(block % 4U == 0U);
		}
		check_block(BLOCK_SAMPLES, &worst);
	}
	report_worst("random", &worst);
}

static void report_cycles(const char *name, uint32_t kernel_cycles, uint32_t model_cycles, uint32_t samples)
{
	printk("zdsp_kern %s backend=%u.%02u c=%u.%02u cycles/sample\n", name, kernel_cycles / samples,
	       kernel_cycles * 100U / samples % 100U, model_cycles / samples, model_cycles * 100U / samples % 100U);
}

ZTEST(zdsp_kern, test_polar_cycles)
{
	uint32_t polar_cycles = 0, reference_cycles = 0, exact_cycles = 0, start;

	for (uint32_t k = 0; k < BLOCK_SAMPLES; k++) {
		in_i[k] = random_sample(false);
		in_q[k] = random_sample(false);
	}
	for (uint32_t repeat = 0; repeat < TIMED_REPEATS; repeat++) {
		start = zsdr_cycles();
		zdsp_polar_run(in_i, in_q, phase_out, magnitude_out, BLOCK_SAMPLES);
		polar_cycles += zsdr_cycles() - start;
		start = zsdr_cycles();
		zdsp_polar_run_c(in_i, in_q, phase_ref, magnitude_ref, BLOCK_SAMPLES);
		reference_cycles += zsdr_cycles() - start;
		start = zsdr_cycles();
		for (uint32_t k = 0; k < BLOCK_SAMPLES; k++) {
			phase_exact[k] = (int16_t)zdsp_atan2_wrap(zdsp_atan2_bangle(in_q[k], in_i[k]));
		}
		exact_cycles += zsdr_cycles() - start;
	}
	report_cycles("polar", polar_cycles, reference_cycles, TIMED_REPEATS * BLOCK_SAMPLES);
	report_cycles("polar_atan2_bit_exact_alone", exact_cycles, exact_cycles, TIMED_REPEATS * BLOCK_SAMPLES);
	zassert_equal(phase_exact[0], phase_ref[0], "the reference is the bit exact angle");
}
