/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The ring sink's samples to the sample ring's 8 bits (ubt_radio.c) run on the vector unit
 * (zdsp_pack_planes_shr6, lib/dsp/pack) once a check at boot found it equal to the C model, else in
 * the model. The check runs from flash: the flash code CPU 0 runs hot has a place of its own
 * (hot_text_s3.ld), which flash code added elsewhere no longer moves (doc/apps/ubertooth-internals.md).
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zsdr/zsdr_place.h>

#include <zdsp/pack.h>

#include "ubt_pack.h"

LOG_MODULE_REGISTER(ubt_pack, LOG_LEVEL_INF);

bool ubt_pack_vec ZSDR_DATA(STATE, pack_vec);

/*
 * At boot: random samples at every alignment of the ring slot and of the source, lengths 0 to 99,
 * over the int16 range and the stream's +-8192, the bytes around the output included. The vector
 * unit only if all 1600 cases agree.
 */
ZSDR_CODE(COLD, pack_selftest)
static int pack_selftest(void)
{
	/* PSRAM: internal RAM is short, and the check is not timed. */
	static ZSDR_DATA(BULK, si) int16_t si[160] __aligned(16);
	static ZSDR_DATA(BULK, sq) int16_t sq[160] __aligned(16);
	static ZSDR_DATA(BULK, a) int8_t a[2][144] __aligned(16);
	static ZSDR_DATA(BULK, b) int8_t b[2][144] __aligned(16);
	uint32_t rng_state = k_cycle_get_32() | 1U;
	uint32_t bad = 0;

	for (uint32_t round = 0; round < 1600U; round++) {
		size_t length_bytes = round % 100U, off = (round / 100U) % 16U, src = (round / 7U) % 8U;
		unsigned int key;

		for (size_t k = 0; k < ARRAY_SIZE(si); k++) {
			rng_state ^= rng_state << 13;
			rng_state ^= rng_state >> 17;
			rng_state ^= rng_state << 5;
			si[k] = (int16_t)rng_state;
			/* Every other case within the stream's +-8192. */
			sq[k] = (round & 1U) != 0U ? (int16_t)(rng_state >> 16) :
						 (int16_t)(((rng_state >> 16) % 16385U) - 8192U);
		}
		memset(a, 0x5a, sizeof(a));
		memset(b, 0x5a, sizeof(b));
		zdsp_pack_planes_shr6_c(&a[0][16 + off], &a[1][16 + off], &si[src], &sq[src], length_bytes);
		key = zdsp_vec_begin();
		zdsp_pack_planes_shr6(&b[0][16 + off], &b[1][16 + off], &si[src], &sq[src], length_bytes);
		zdsp_vec_end(key);
		bad += memcmp(a, b, sizeof(a)) != 0 ? 1U : 0U;
	}
	ubt_pack_vec = bad == 0U;
	if (bad != 0U) {
		LOG_ERR("ring sink's pack on the vector unit: %u of 1600 cases differ, C instead",
			bad);
	} else {
		LOG_INF("ring sink's pack on the vector unit: 1600 cases as C");
	}
	return 0;
}

SYS_INIT(pack_selftest, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
