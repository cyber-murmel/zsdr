/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of lib/dsp/pack (include/zdsp/pack.h) on native_sim: the block pack's model, the widening and
 * the saturations give what the callers' own code gave before they moved there, bit for bit (golden.h,
 * recorded from commit 8ef5f7e0). native_sim has no S3 vector unit: the kernel is proven equal to
 * zdsp_pack_planes_shr6_c by tests/bench/zdsp_kern on the board. Also: the public pack is the model on this
 * build, and the saturations at their edges.
 */

#include <string.h>

#include <zephyr/ztest.h>
#include <zephyr/sys/crc.h>

#include <zdsp/pack.h>

#include "golden.h"

#define GUARD 16U
#define PLANE_MAX 600U

static int16_t src_i16[PLANE_MAX], src_q16[PLANE_MAX];
static int8_t src_i8[PLANE_MAX], src_q8[PLANE_MAX], src_iq8[2U * PLANE_MAX];
/* The recorded planes are PLANE_MAX bytes each, back to back; the pack needs both output planes at the same
 * alignment modulo 16, so it writes into planes of a 16 byte multiple and the result is copied to dst8. */
#define PLANE_STRIDE 608U
static int8_t dst8[2][PLANE_MAX];
static int8_t pack_planes[2][PLANE_STRIDE] __aligned(16);
static int16_t dst16[2][PLANE_MAX];
static int16_t dst_iq16[2U * PLANE_MAX];

typedef void (*pack_fn)(int8_t *di, int8_t *dq, const int16_t *i, const int16_t *q, size_t count);

static void check_pack(pack_fn pack)
{
	for (uint32_t k = 0; k < ARRAY_SIZE(pack_recs); k++) {
		const struct block_rec *rec = &pack_recs[k];

		pattern_fill16(src_i16, PLANE_MAX, rec->pattern, 1);
		pattern_fill16(src_q16, PLANE_MAX, rec->pattern, 2);
		memset(pack_planes, 0x5a, sizeof(pack_planes));
		pack(&pack_planes[0][GUARD + rec->dst_off], &pack_planes[1][GUARD + rec->dst_off],
		     &src_i16[rec->src_off], &src_q16[rec->src_off], rec->n);
		memcpy(dst8[0], pack_planes[0], PLANE_MAX);
		memcpy(dst8[1], pack_planes[1], PLANE_MAX);
		zassert_equal(crc32_ieee((const uint8_t *)dst8, sizeof(dst8)), rec->crc,
			      "record %u pattern %d n %u dst %u src %u", k, rec->pattern, rec->n, rec->dst_off,
			      rec->src_off);
	}
}

ZTEST(zdsp_pack, test_pack_model_matches_the_ring_sink)
{
	check_pack(zdsp_pack_planes_shr6_c);
}

ZTEST(zdsp_pack, test_public_pack_matches_the_ring_sink)
{
	/* The model on this build, the kernel (on the board, bench) elsewhere. */
	check_pack(zdsp_pack_planes_shr6);
}

ZTEST(zdsp_pack, test_widen_planes_matches_the_ring_reader)
{
	for (uint32_t k = 0; k < ARRAY_SIZE(widen_planes_recs); k++) {
		const struct block_rec *rec = &widen_planes_recs[k];

		pattern_fill8(src_i8, PLANE_MAX, rec->pattern, 3);
		pattern_fill8(src_q8, PLANE_MAX, rec->pattern, 4);
		memset(dst16, 0x5a, sizeof(dst16));
		zdsp_pack_widen_planes(&dst16[0][GUARD + rec->dst_off], &dst16[1][GUARD + rec->dst_off],
				       &src_i8[rec->src_off], &src_q8[rec->src_off], rec->n,
				       ZDSP_PACK_SHIFT, 1 << (ZDSP_PACK_SHIFT - 1));
		zassert_equal(crc32_ieee((const uint8_t *)dst16, sizeof(dst16)), rec->crc,
			      "record %u pattern %d n %u", k, rec->pattern, rec->n);
	}
}

ZTEST(zdsp_pack, test_widen_iq_matches_the_monitor)
{
	for (uint32_t k = 0; k < ARRAY_SIZE(widen_iq_recs); k++) {
		const struct block_rec *rec = &widen_iq_recs[k];

		pattern_fill8(src_iq8, 2U * PLANE_MAX, rec->pattern, 5);
		memset(dst_iq16, 0x5a, sizeof(dst_iq16));
		zdsp_pack_widen_iq(&dst_iq16[2U * rec->dst_off], &src_iq8[2U * rec->src_off], rec->n);
		zassert_equal(crc32_ieee((const uint8_t *)dst_iq16, sizeof(dst_iq16)), rec->crc,
			      "record %u pattern %d n %u", k, rec->pattern, rec->n);
	}
}

ZTEST(zdsp_pack, test_saturations_match_the_callers)
{
	static int8_t out[SWEEP_COUNT];
	static uint8_t out_unsigned[SWEEP_COUNT];

	for (uint32_t k = 0; k < SWEEP_COUNT; k++) {
		out[k] = zdsp_sat8(sweep_at(k));
		out_unsigned[k] = (uint8_t)zdsp_sat8_sym(sweep_at(k));
	}
	zassert_equal(crc32_ieee((const uint8_t *)out, SWEEP_COUNT), SAT8_CRC);
	zassert_equal(crc32_ieee(out_unsigned, SWEEP_COUNT), SAT8_SYM_CRC);
}

/* The 8 bit path of osmosdr's put_items: the rounding shift of a gain step, then zdsp_sat8. */
ZTEST(zdsp_pack, test_sat8_in_osmosdr_put_items)
{
	static int8_t out[2U * SWEEP_HALF + 1U];

	for (uint32_t shl = 0; shl < ARRAY_SIZE(osmo8_crc); shl++) {
		for (uint32_t k = 0; k <= 2U * SWEEP_HALF; k++) {
			out[k] = zdsp_sat8(((int32_t)((uint32_t)sweep_at(k) << shl) + 64) >> 7);
		}
		zassert_equal(crc32_ieee((const uint8_t *)out, sizeof(out)), osmo8_crc[shl], "shl %u", shl);
	}
}

/* osmosdr's serial rx_emit and rx_emit_burst, and lora's store_s8. */
ZTEST(zdsp_pack, test_sat8_in_osmosdr_serial_and_lora)
{
	static int8_t out[SWEEP_COUNT];

	for (uint32_t k = 0; k <= 2U * SWEEP_HALF; k++) {
		out[k] = zdsp_sat8_sym((sweep_at(k) + 128) >> 8);
	}
	zassert_equal(crc32_ieee((const uint8_t *)out, 2U * SWEEP_HALF + 1U), SERIAL_RX_CRC);
	for (uint32_t k = 0; k < SWEEP_COUNT; k++) {
		out[k] = zdsp_sat8(sweep_at(k) >> 6);
	}
	zassert_equal(crc32_ieee((const uint8_t *)out, SWEEP_COUNT), LORA_S8_CRC);
}

ZTEST(zdsp_pack, test_saturation_edges)
{
	zassert_equal(zdsp_sat8(127), 127);
	zassert_equal(zdsp_sat8(128), 127);
	zassert_equal(zdsp_sat8(-128), -128);
	zassert_equal(zdsp_sat8(-129), -128);
	zassert_equal(zdsp_sat8(INT32_MIN), -128);
	zassert_equal(zdsp_sat8_sym(127), 127);
	zassert_equal(zdsp_sat8_sym(128), 127);
	zassert_equal(zdsp_sat8_sym(-127), -127);
	zassert_equal(zdsp_sat8_sym(-128), -127);
	zassert_equal(zdsp_sat8_sym(INT32_MAX), 127);
	zassert_equal(zdsp_sat8_sym(INT32_MIN), -127);
}

ZTEST_SUITE(zdsp_pack, NULL, NULL, NULL, NULL, NULL);
