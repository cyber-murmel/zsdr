/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of lib/dsp/fs4 (include/zdsp/fs4.h) on native_sim: the C model of the block rotation and the
 * per sample step give what the ring's scalar step gave before the module existed, bit for bit (golden.h,
 * recorded from commit d80656b9, inputs.h). native_sim has no S3 vector unit: the kernel is proven equal
 * to zdsp_fs4_rotate_planes_c by tests/bench/zdsp_kern on the board. Also: the public rotation is the model
 * on this build, the four phases by hand, and the wrap of -(-32768).
 */

#include <zephyr/ztest.h>
#include <zephyr/sys/crc.h>

#include <zdsp/fs4.h>

#include "inputs.h"
#include "golden.h"

#define GROUPS_MAX 33U
#define SAMPLES_MAX (8U * GROUPS_MAX)

static uint32_t words[SAMPLES_MAX];
static int16_t plane_i[SAMPLES_MAX] __aligned(16), plane_q[SAMPLES_MAX] __aligned(16);

typedef void (*rotate_planes_fn)(int16_t *wi, int16_t *wq, unsigned int groups8);

static void load_planes(const struct fs4_rec *rec)
{
	fs4_fill_words(words, 8U * rec->groups, rec->pattern);
	for (uint32_t k = 0; k < 8U * rec->groups; k++) {
		plane_i[k] = fs4_word_i(words[k]);
		plane_q[k] = fs4_word_q(words[k]);
	}
}

static uint32_t crc_of_planes(unsigned int samples)
{
	const uint32_t crc = crc32_ieee((const uint8_t *)plane_i, 2U * samples);

	return crc32_ieee_update(crc, (const uint8_t *)plane_q, 2U * samples);
}

static void check_planes(rotate_planes_fn rotate)
{
	for (size_t k = 0; k < ARRAY_SIZE(fs4_recs); k++) {
		const struct fs4_rec *rec = &fs4_recs[k];

		if (rec->offset != 0U) {
			continue;
		}
		load_planes(rec);
		rotate(plane_i, plane_q, rec->groups);
		zassert_equal(crc_of_planes(8U * rec->groups), rec->crc, "record %u groups %u pattern %d", k,
			      rec->groups, rec->pattern);
	}
}

ZTEST(zdsp_fs4, test_model_matches_the_ring_step)
{
	check_planes(zdsp_fs4_rotate_planes_c);
}

ZTEST(zdsp_fs4, test_public_rotation_matches_the_ring_step)
{
	/* The model on this build, the kernel (on the board, bench) elsewhere. */
	check_planes(zdsp_fs4_rotate_planes);
}

ZTEST(zdsp_fs4, test_sample_step_matches_the_ring_step_at_every_phase)
{
	for (size_t k = 0; k < ARRAY_SIZE(fs4_recs); k++) {
		const struct fs4_rec *rec = &fs4_recs[k];

		load_planes(rec);
		for (uint32_t n = 0; n < 8U * rec->groups; n++) {
			zdsp_fs4_rotate(&plane_i[n], &plane_q[n], rec->offset + n);
		}
		zassert_equal(crc_of_planes(8U * rec->groups), rec->crc, "record %u groups %u offset %u", k,
			      rec->groups, rec->offset);
	}
}

ZTEST(zdsp_fs4, test_the_four_phases)
{
	static const int16_t expected[4][2] = {{100, -200}, {200, 100}, {-100, 200}, {-200, -100}};

	for (uint32_t phase = 0; phase < 4U; phase++) {
		int16_t re = 100, im = -200;

		zdsp_fs4_rotate(&re, &im, phase + 4U);
		zassert_equal(re, expected[phase][0], "phase %u re", phase);
		zassert_equal(im, expected[phase][1], "phase %u im", phase);
	}
}

ZTEST(zdsp_fs4, test_the_negation_of_the_minimum_wraps)
{
	int16_t wi[8] __aligned(16) = {INT16_MIN, INT16_MIN, INT16_MIN, INT16_MIN, INT16_MAX, INT16_MAX, INT16_MAX,
				       INT16_MAX};
	int16_t wq[8] __aligned(16) = {INT16_MIN, INT16_MIN, INT16_MIN, INT16_MIN, INT16_MIN, INT16_MIN, INT16_MIN,
				       INT16_MIN};

	zdsp_fs4_rotate_planes_c(wi, wq, 1);
	for (size_t k = 0; k < 4U; k++) {
		zassert_equal(wi[k], INT16_MIN, "index %u", k);
		zassert_equal(wq[k], INT16_MIN, "index %u", k);
	}
	/* (MAX, MIN) at phases 0 to 3 of the second half: (MAX, MIN), (-MIN = MIN, MAX), (-MAX, -MIN = MIN), (MIN, -MAX) */
	zassert_equal(wi[4], INT16_MAX);
	zassert_equal(wq[4], INT16_MIN);
	zassert_equal(wi[5], INT16_MIN);
	zassert_equal(wq[5], INT16_MAX);
	zassert_equal(wi[6], -INT16_MAX);
	zassert_equal(wq[6], INT16_MIN);
	zassert_equal(wi[7], INT16_MIN);
	zassert_equal(wq[7], -INT16_MAX);
}

ZTEST_SUITE(zdsp_fs4, NULL, NULL, NULL, NULL, NULL);
