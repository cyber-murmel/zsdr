/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The block pack of pack_s3pie.S in C, bit for bit.
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/__assert.h>

#include <zsdr/zsdr_place.h>

#include <zdsp/pack.h>

/* In IRAM like the kernel: it is the caller's fallback on the paced sample path (interrupts masked). */
ZSDR_CODE(PACED_SAMPLE, zdsp_pack_planes_shr6_c)
void zdsp_pack_planes_shr6_c(int8_t *dst_i, int8_t *dst_q, const int16_t *i, const int16_t *q, size_t count)
{
	__ASSERT_NO_MSG((((uintptr_t)dst_i ^ (uintptr_t)dst_q) & 15U) == 0U);
	for (size_t k = 0; k < count; k++) {
		int32_t value_i = i[k] >> ZDSP_PACK_SHIFT, value_q = q[k] >> ZDSP_PACK_SHIFT;

		dst_i[k] = (int8_t)(value_i < 127 ? value_i : 127);
		dst_q[k] = (int8_t)(value_q < 127 ? value_q : 127);
	}
}

#if defined(ZDSP_PACK_BACKEND_C)
void zdsp_pack_planes_shr6(int8_t *dst_i, int8_t *dst_q, const int16_t *i, const int16_t *q, size_t count)
	ZDSP_ALIAS_OF(zdsp_pack_planes_shr6_c);
#endif
