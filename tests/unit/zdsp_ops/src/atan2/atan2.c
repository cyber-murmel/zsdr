/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of lib/dsp/atan2 (include/zdsp/atan2.h) on native_sim: each variant gives what the code it replaced
 * gave, bit for bit (golden.h, recorded from commit 36be4d04), on the edge pairs and the random pairs of every
 * magnitude (pattern.h). Also: the reciprocal quotient equals the divide for every 15 bit major and every minor
 * up to it, the float leading zero count equals the instruction's, and the angles at the axes and the
 * diagonals. native_sim has neither ZDSP_CAP_RECIP_DIV nor ZDSP_CAP_CLZ_FLOAT: both variants are called by name.
 */

#include <string.h>

#include <zephyr/ztest.h>
#include <zephyr/sys/crc.h>

#include <zdsp/atan2.h>

#include "golden.h"

#define OUT_MAX (ATAN_PER_LEVEL > ATAN_EDGE_COUNT ? ATAN_PER_LEVEL : ATAN_EDGE_COUNT)

static uint32_t out[OUT_MAX];

typedef uint32_t (*pair_fn)(int32_t real, int32_t imag);

static uint32_t fn_div(int32_t real, int32_t imag)
{
	return (uint32_t)zdsp_atan2_bangle_div(imag, real);
}

static uint32_t fn_recip(int32_t real, int32_t imag)
{
	return (uint32_t)zdsp_atan2_bangle_recip(imag, real);
}

static uint32_t fn_public(int32_t real, int32_t imag)
{
	return (uint32_t)zdsp_atan2_bangle(imag, real);
}

static uint32_t fn_down(int32_t real, int32_t imag)
{
	return (uint32_t)zdsp_atan2_wrap(zdsp_atan2_bangle_div(imag, real));
}

/* The float arctangent at two scales of the pair, folded (the record's). */
static uint32_t fn_rad(int32_t real, int32_t imag)
{
	float scaled = zdsp_atan2_rad((float)imag * 0.37f, (float)real * 0.37f);
	float plain = zdsp_atan2_rad((float)imag, (float)real);
	uint32_t scaled_bits, plain_bits;

	memcpy(&scaled_bits, &scaled, sizeof(scaled_bits));
	memcpy(&plain_bits, &plain, sizeof(plain_bits));
	return scaled_bits * 31U + plain_bits;
}

/* The int32 pairs: the edge set, then every level of random pairs. */
static void check32(pair_fn fn, uint32_t edge_crc, const uint32_t *level_crc, uint32_t per_level, const char *name)
{
	for (uint32_t k = 0; k < ATAN_EDGE_COUNT; k++) {
		int32_t real, imag;

		atan_edge_pair(k, &real, &imag);
		out[k] = fn(real, imag);
	}
	zassert_equal(crc32_ieee((const uint8_t *)out, ATAN_EDGE_COUNT * sizeof(out[0])), edge_crc, "%s edges", name);
	for (uint32_t level = 1; level <= ATAN_LEVELS32; level++) {
		uint32_t state = atan_seed(level, name[0] == 'b' ? 1U : (name[0] == 'd' ? 3U : 5U));

		for (uint32_t k = 0; k < per_level; k++) {
			int32_t real, imag;

			atan_pair32(&state, level, &real, &imag);
			out[k] = fn(real, imag);
		}
		zassert_equal(crc32_ieee((const uint8_t *)out, per_level * sizeof(out[0])), level_crc[level - 1U],
			      "%s level %u", name, level);
	}
}

ZTEST(zdsp_atan2, test_bangle_div_matches_dec_angle)
{
	check32(fn_div, BANGLE_EDGE_CRC, bangle_level_crc, ATAN_PER_LEVEL, "bangle");
}

/* The P4's path: recorded from the old code with the table and the float count, the same bits as the divide. */
ZTEST(zdsp_atan2, test_bangle_recip_matches_dec_angle)
{
	check32(fn_recip, BANGLE_EDGE_CRC, bangle_level_crc, ATAN_PER_LEVEL, "bangle");
}

ZTEST(zdsp_atan2, test_public_bangle_is_the_divide_here)
{
	check32(fn_public, BANGLE_EDGE_CRC, bangle_level_crc, ATAN_PER_LEVEL, "bangle");
}

ZTEST(zdsp_atan2, test_wrapped_bangle_matches_the_fsk_modem)
{
	check32(fn_down, DOWN_EDGE_CRC, down_level_crc, ATAN_PER_LEVEL, "down");
}

ZTEST(zdsp_atan2, test_rad_matches_the_rate_estimate)
{
	check32(fn_rad, RAD_EDGE_CRC, rad_level_crc, ATAN_PER_LEVEL_FLOAT, "rad");
}

ZTEST(zdsp_atan2, test_q16_matches_the_d2_receiver)
{
	for (uint32_t k = 0; k < ATAN_EDGE_COUNT64; k++) {
		out[k] = (uint32_t)zdsp_atan2_q16(atan_edges64[k % ATAN_EDGES64], atan_edges64[k / ATAN_EDGES64]);
	}
	zassert_equal(crc32_ieee((const uint8_t *)out, ATAN_EDGE_COUNT64 * sizeof(out[0])), Q16_EDGE_CRC, "edges");
	for (uint32_t level = 1; level <= ATAN_LEVELS64; level++) {
		uint32_t state = atan_seed(level, 7);

		for (uint32_t k = 0; k < ATAN_PER_LEVEL64; k++) {
			int64_t real, imag;

			atan_pair64(&state, level, &real, &imag);
			out[k] = (uint32_t)zdsp_atan2_q16(imag, real);
		}
		zassert_equal(crc32_ieee((const uint8_t *)out, ATAN_PER_LEVEL64 * sizeof(out[0])), q16_level_crc[level - 1U],
			      "level %u", level);
	}
}

ZTEST(zdsp_atan2, test_step_matches_dec_step)
{
	for (uint32_t k = 0; k < ATAN_EDGE_COUNT_STEP; k++) {
		int16_t quad[4];

		atan_edge_quad(k, quad);
		out[k] = (uint32_t)zdsp_atan2_step(quad[0], quad[1], quad[2], quad[3]);
	}
	zassert_equal(crc32_ieee((const uint8_t *)out, ATAN_EDGE_COUNT_STEP * sizeof(out[0])), STEP_EDGE_CRC, "edges");
	for (uint32_t level = 1; level <= ATAN_LEVELS16; level++) {
		uint32_t state = atan_seed(level, 11);

		for (uint32_t k = 0; k < ATAN_PER_LEVEL_STEP; k++) {
			int16_t quad[4];

			atan_quad(&state, level, quad);
			out[k] = (uint32_t)zdsp_atan2_step(quad[0], quad[1], quad[2], quad[3]);
		}
		zassert_equal(crc32_ieee((const uint8_t *)out, ATAN_PER_LEVEL_STEP * sizeof(out[0])), step_level_crc[level - 1U],
			      "level %u", level);
	}
}

/* The table's quotient is the divide's, for every normalised 15 bit major and every minor up to it. */
ZTEST(zdsp_atan2, test_reciprocal_quotient_equals_the_divide_for_every_pair)
{
	uint32_t wrong = 0;

	for (uint32_t major15 = 1U << 14; major15 < (1U << 15); major15++) {
		for (uint32_t minor15 = 0; minor15 <= major15; minor15++) {
			uint32_t major_norm = major15 << 17, minor_norm = minor15 << 17;

			wrong += (uint32_t)(zdsp_atan2_ratio_recip(major_norm, minor_norm) !=
					    zdsp_atan2_ratio_div(major_norm, minor_norm));
		}
	}
	zassert_equal(wrong, 0U, "%u pairs differ", wrong);
}

/* The bits below the top 15 of the normalised pair do not matter to either quotient. */
ZTEST(zdsp_atan2, test_quotients_ignore_the_low_bits)
{
	uint32_t state = 77;

	for (uint32_t k = 0; k < 200000U; k++) {
		uint32_t major_norm = atan_next(&state) | 0x80000000U, minor_norm = atan_next(&state) % (major_norm >> 1);

		zassert_equal(zdsp_atan2_ratio_recip(major_norm, minor_norm), zdsp_atan2_ratio_div(major_norm, minor_norm),
			      "major %08x minor %08x", major_norm, minor_norm);
	}
}

static void check_clz(uint32_t value)
{
	zassert_equal(zdsp_clz32_float(value), __builtin_clz(value), "value %u", value);
}

/* 1 .. 2^31, the domain (the major of a pair of int32). Every value to 2^24, then the powers' neighbourhoods. */
ZTEST(zdsp_atan2, test_float_clz_equals_the_instruction)
{
	uint32_t state = 99;

	for (uint32_t value = 1; value <= (1U << 24); value++) {
		check_clz(value);
	}
	for (uint32_t bits = 25; bits <= 31; bits++) {
		uint32_t power = 1U << bits;

		/* The float of 2^k - d is 2^k for d up to half a step: the exponent carries one too far. */
		for (uint32_t delta = 0; delta < 1024U; delta++) {
			check_clz(power - 1U - delta);
			check_clz(power + delta);
		}
		for (uint32_t k = 0; k < 20000U; k++) {
			check_clz(power - 1U - (atan_next(&state) >> (32U - (bits - 22U))));
			check_clz(power | (atan_next(&state) >> (32U - bits)));
		}
	}
	check_clz(1U << 31);
	for (uint32_t k = 0; k < 4000000U; k++) {
		uint32_t value = (atan_next(&state) >> (atan_next(&state) % 32U)) | 1U;

		check_clz(value & 0x80000000U ? 0x80000000U : value);
	}
}

ZTEST(zdsp_atan2, test_public_clz_is_the_instruction_here)
{
	for (uint32_t bits = 0; bits < 32U; bits++) {
		zassert_equal(zdsp_clz32(1U << bits), 31 - (int)bits);
	}
}

ZTEST(zdsp_atan2, test_angles_at_the_axes_and_diagonals)
{
	zassert_equal(zdsp_atan2_bangle(0, 0), 0);
	zassert_equal(zdsp_atan2_bangle(0, 1000), 0);
	zassert_equal(zdsp_atan2_bangle(1000, 0), 16384);
	zassert_equal(zdsp_atan2_bangle(0, -1000), 32768);
	zassert_equal(zdsp_atan2_bangle(-1000, 0), -16384);
	zassert_equal(zdsp_atan2_bangle(1000, 1000), 8192);
	zassert_equal(zdsp_atan2_bangle(1000, -1000), 24576);
	zassert_equal(zdsp_atan2_bangle(-1000, -1000), -24576);
	zassert_equal(zdsp_atan2_bangle(INT32_MIN, INT32_MIN), -24576);
	zassert_equal(zdsp_atan2_wrap(32768), -32768);
	zassert_equal(zdsp_atan2_wrap(-32768), -32768);
	zassert_equal(zdsp_atan2_wrap(32767), 32767);
	zassert_equal(zdsp_atan2_q16(0, -5), 32768);
	zassert_equal(zdsp_atan2_q16(5, 0), 16384);
	zassert_equal(zdsp_atan2_q16(0, 0), 0);
	zassert_within(zdsp_atan2_rad(1.0f, 1.0f), 0.7853982f, 1e-2f);
	zassert_within(zdsp_atan2_rad(-1.0f, -1.0f), -2.3561945f, 1e-2f);
	zassert_equal(zdsp_atan2_rad(0.0f, 0.0f), 0.0f);
}

ZTEST_SUITE(zdsp_atan2, NULL, NULL, NULL, NULL, NULL);
