/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of zdsp_rotate_q15 (include/zdsp/zdsp.h) on native_sim: x exp(-j phi) in Q15 gives what the
 * expressions of gfsk_fe_run and of the LoRa scalar front end gave before they shared it, bit for bit.
 * The CRCs are of the outputs of those expressions at commit d80656b9, over the same inputs (the edge
 * values at ten phases, a random stream under a running NCO, full scale on every table phase).
 */

#include <zephyr/ztest.h>
#include <zephyr/sys/crc.h>

#include <zdsp/zdsp.h>

#define GOLDEN_EDGE   0x5b033045U
#define GOLDEN_RANDOM 0xaeacebc3U
#define GOLDEN_FULL   0xe972227dU

static int16_t cos_tab[ZDSP_COS_N];

static const int32_t edge_values[] = {0, 1, -1, 32767, -32768, 32766, -32767, 16384, -16384, 12345, -23456};
static const uint32_t edge_phases[] = {0,          0x40000000U, 0x80000000U, 0xC0000000U, 0x00200000U,
				       0x001FFFFFU, 0x12345678U, 0xFFFFFFFFU, 0x20000000U, 0xA0000000U};

static uint32_t random_state = 12345;

static uint32_t next_random(void)
{
	random_state = random_state * 1664525U + 1013904223U;
	return random_state >> 8;
}

static uint32_t crc_of_rotated(uint32_t crc, int32_t re, int32_t im, uint32_t phase)
{
	int16_t out[2];

	zdsp_rotate_q15(cos_tab, phase, &re, &im);
	out[0] = (int16_t)re;
	out[1] = (int16_t)im;
	return crc32_ieee_update(crc, (const uint8_t *)out, sizeof(out));
}

static void *setup(void)
{
	zdsp_cos_init(cos_tab);
	return NULL;
}

ZTEST(zdsp_rotate, test_edge_values_at_axis_and_odd_phases)
{
	uint32_t crc = 0;

	for (size_t p = 0; p < ARRAY_SIZE(edge_phases); p++) {
		for (size_t a = 0; a < ARRAY_SIZE(edge_values); a++) {
			for (size_t b = 0; b < ARRAY_SIZE(edge_values); b++) {
				crc = crc_of_rotated(crc, edge_values[a], edge_values[b], edge_phases[p]);
			}
		}
	}
	zassert_equal(crc, GOLDEN_EDGE, "crc 0x%08x", crc);
}

ZTEST(zdsp_rotate, test_random_stream_under_a_running_nco)
{
	const uint32_t nco_step = 0x01234567U;
	uint32_t crc = 0, phase = 0;

	for (uint32_t k = 0; k < 8192U; k++) {
		int32_t re = (int32_t)(next_random() & 0xFFFFU) - 32768;
		int32_t im = (int32_t)(next_random() & 0xFFFFU) - 32768;

		re = k % 7U == 0U ? 32767 : re;
		im = k % 11U == 0U ? -32768 : im;
		crc = crc_of_rotated(crc, re, im, phase);
		phase += nco_step;
	}
	zassert_equal(crc, GOLDEN_RANDOM, "crc 0x%08x", crc);
}

ZTEST(zdsp_rotate, test_full_scale_on_every_table_phase)
{
	uint32_t crc = 0;

	for (uint32_t k = 0; k < 4096U; k++) {
		crc = crc_of_rotated(crc, (k & 1U) ? 32767 : -32768, (k & 2U) ? 32767 : -32768, k << 20);
	}
	zassert_equal(crc, GOLDEN_FULL, "crc 0x%08x", crc);
}

ZTEST_SUITE(zdsp_rotate, NULL, setup, NULL, NULL, NULL);
