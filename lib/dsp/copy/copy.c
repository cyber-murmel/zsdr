/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The plane copy of copy_s3pie.S in C, bit for bit (see rs.c).
 */

#include <zdsp/copy.h>
#include <zsdr/zsdr_place.h>
#include <zdsp/rs.h>

ZSDR_CODE(PACED_SAMPLE, zdsp_copy_mirror_c)
void zdsp_copy_mirror_c(const int16_t *src_i, const int16_t *src_q, int16_t *dst_i, int16_t *dst_q, uint32_t block_count)
{
	for (uint32_t k = 0; k < 8U * block_count; k++) {
		dst_i[k] = dst_i[k + ZDSP_RS_HBUF] = src_i[k];
		dst_q[k] = dst_q[k + ZDSP_RS_HBUF] = src_q[k];
	}
}

#if defined(ZDSP_COPY_BACKEND_C)
void zdsp_copy_mirror(const int16_t *si, const int16_t *sq, int16_t *di, int16_t *dq, uint32_t n)
	ZDSP_ALIAS_OF(zdsp_copy_mirror_c);
#endif
