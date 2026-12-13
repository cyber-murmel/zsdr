/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The block rotation of fs4_s3pie.S in C, bit for bit, and the masks the kernel multiplies by.
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/__assert.h>

#include <zsdr/zsdr_place.h>

#include <zdsp/fs4.h>

#if !defined(ZDSP_FS4_BACKEND_C)
/*
 * The kernel's three lane masks of 8 int16, 16 byte aligned: m1 (1, 0, -1, 0 twice) keeps the
 * sample, m2 (0, -1, 0, 1 twice) takes Q for I and m3 (0, 1, 0, -1 twice) takes I for Q:
 * I' = I m1 + Q m2, Q' = Q m1 + I m3.
 */
const int16_t zdsp_fs4_masks[24] __aligned(16) ZSDR_DATA(TABLE, zdsp_fs4_masks) = {
	1, 0, -1, 0, 1, 0, -1, 0, 0, -1, 0, 1, 0, -1, 0, 1, 0, 1, 0, -1, 0, 1, 0, -1,
};
#endif

/* In IRAM like the kernel: it is the caller's fallback on the paced sample path (interrupts masked). */
ZSDR_CODE(PACED_SAMPLE, zdsp_fs4_rotate_planes_c)
void zdsp_fs4_rotate_planes_c(int16_t *plane_i, int16_t *plane_q, unsigned int groups8)
{
	__ASSERT_NO_MSG((((uintptr_t)plane_i | (uintptr_t)plane_q) & 15U) == 0U);
	for (uint32_t k = 0; k < 8U * groups8; k++) {
		zdsp_fs4_rotate(&plane_i[k], &plane_q[k], k);
	}
}

#if defined(ZDSP_FS4_BACKEND_C)
void zdsp_fs4_rotate_planes(int16_t *plane_i, int16_t *plane_q, unsigned int groups8)
	ZDSP_ALIAS_OF(zdsp_fs4_rotate_planes_c);
#endif
