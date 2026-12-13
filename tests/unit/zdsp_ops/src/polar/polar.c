/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The C reference of lib/dsp/polar against the exact angle and square root (double precision): the bound of the
 * phase, the rounded magnitude, the edges (axes, corners, zero), every sample of a +-300 square and a fixed
 * seed random walk over the whole int16 plane. Also that the public name is the reference here (native_sim has
 * no CORDIC unit).
 */

#include <math.h>
#include <string.h>

#include <zephyr/ztest.h>

#include <zdsp/atan2.h>
#include <zdsp/polar.h>

#define BLOCK_SAMPLES 512
#define SQUARE_RADIUS 300
#define RANDOM_BLOCKS 400
#define TURN_STEPS 65536.0
#define PI 3.14159265358979323846

static int16_t block_i[BLOCK_SAMPLES], block_q[BLOCK_SAMPLES];
static int16_t block_phase[BLOCK_SAMPLES];
static uint16_t block_magnitude[BLOCK_SAMPLES];

static double exact_phase_steps(int32_t real, int32_t imag)
{
	return atan2((double)imag, (double)real) / (2.0 * PI) * TURN_STEPS;
}

/* The distance between two binary angles, around the turn. */
static double angle_distance_steps(double first, double second)
{
	double distance = fabs(first - second);

	distance = fmod(distance, TURN_STEPS);
	return distance > TURN_STEPS / 2.0 ? TURN_STEPS - distance : distance;
}

struct worst {
	double phase_steps;
	double magnitude_steps;
	uint32_t samples;
};

static void check_block(uint32_t sample_count, struct worst *worst)
{
	zdsp_polar_run_c(block_i, block_q, block_phase, block_magnitude, sample_count);
	for (uint32_t k = 0; k < sample_count; k++) {
		const double true_magnitude = sqrt((double)block_i[k] * block_i[k] + (double)block_q[k] * block_q[k]);
		const double phase_error = angle_distance_steps(block_phase[k], exact_phase_steps(block_i[k], block_q[k]));
		const double magnitude_error = fabs(block_magnitude[k] - true_magnitude);

		worst->phase_steps = fmax(worst->phase_steps, phase_error);
		worst->magnitude_steps = fmax(worst->magnitude_steps, magnitude_error);
		zassert_true(magnitude_error <= 0.5 + 1e-9, "magnitude of (%d, %d): %u, exact %d/1000", block_i[k],
			     block_q[k], block_magnitude[k], (int)(true_magnitude * 1000.0));
	}
	worst->samples += sample_count;
}

static void report(const char *name, const struct worst *worst)
{
	printk("zdsp_polar %s: %u samples, phase at most %d/1000 steps, magnitude at most %d/1000 steps\n", name,
	       worst->samples, (int)(worst->phase_steps * 1000.0), (int)(worst->magnitude_steps * 1000.0));
	zassert_true(worst->phase_steps <= ZDSP_POLAR_REF_PHASE_STEPS, "phase bound, %d/1000 steps", (int)(worst->phase_steps * 1000.0));
}

ZTEST(zdsp_polar, test_edges_axes_corners_and_zero)
{
	static const int16_t values[] = {-32768, -32767, -23170, -23169, -1, 0, 1, 23169, 23170, 32766, 32767};
	struct worst worst = {0};
	uint32_t count = 0;

	for (uint32_t a = 0; a < ARRAY_SIZE(values); a++) {
		for (uint32_t b = 0; b < ARRAY_SIZE(values); b++) {
			block_i[count] = values[a];
			block_q[count] = values[b];
			count++;
		}
	}
	check_block(count, &worst);
	report("edges", &worst);
}

ZTEST(zdsp_polar, test_zero_is_phase_zero_magnitude_zero)
{
	const int16_t zero = 0;
	int16_t phase = 1;
	uint16_t magnitude = 1;

	zdsp_polar_run_c(&zero, &zero, &phase, &magnitude, 1);
	zassert_equal(phase, 0);
	zassert_equal(magnitude, 0);
}

ZTEST(zdsp_polar, test_the_square_around_zero)
{
	struct worst worst = {0};
	uint32_t count = 0;

	for (int32_t real = -SQUARE_RADIUS; real <= SQUARE_RADIUS; real++) {
		for (int32_t imag = -SQUARE_RADIUS; imag <= SQUARE_RADIUS; imag++) {
			block_i[count] = (int16_t)real;
			block_q[count] = (int16_t)imag;
			if (++count == BLOCK_SAMPLES) {
				check_block(count, &worst);
				count = 0;
			}
		}
	}
	check_block(count, &worst);
	report("square", &worst);
}

ZTEST(zdsp_polar, test_random_samples_of_the_whole_plane)
{
	struct worst worst = {0};
	uint32_t state = 0x1234567U;

	for (uint32_t block = 0; block < RANDOM_BLOCKS; block++) {
		for (uint32_t k = 0; k < BLOCK_SAMPLES; k++) {
			/* a quarter of the blocks at a small radius (both parts in -2048 .. 2047), where the angle is coarsest */
			const int shift = block % 4U == 0U ? 4 : 0;

			state = state * 1664525U + 1013904223U;
			block_i[k] = (int16_t)(state >> 16) >> shift;
			state = state * 1664525U + 1013904223U;
			block_q[k] = (int16_t)(state >> 16) >> shift;
		}
		check_block(BLOCK_SAMPLES, &worst);
	}
	report("random", &worst);
}

ZTEST(zdsp_polar, test_the_public_name_is_the_reference_on_the_host)
{
	static int16_t phase_c[BLOCK_SAMPLES];
	static uint16_t magnitude_c[BLOCK_SAMPLES];

	for (uint32_t k = 0; k < BLOCK_SAMPLES; k++) {
		block_i[k] = (int16_t)(k * 131 - 20000);
		block_q[k] = (int16_t)(15000 - k * 97);
	}
	zdsp_polar_run(block_i, block_q, block_phase, block_magnitude, BLOCK_SAMPLES);
	zdsp_polar_run_c(block_i, block_q, phase_c, magnitude_c, BLOCK_SAMPLES);
	zassert_mem_equal(block_phase, phase_c, sizeof(phase_c));
	zassert_mem_equal(block_magnitude, magnitude_c, sizeof(magnitude_c));
}

ZTEST_SUITE(zdsp_polar, NULL, NULL, NULL, NULL, NULL);
