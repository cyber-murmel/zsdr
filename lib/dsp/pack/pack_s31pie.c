/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The public symbols of the pack kernels (pack_s31pie.S) under the CPU policy ZDSP_VEC_OFF_CORE_FALLBACK_C
 * (include/zdsp/zdsp.h): they call the kernel on CPU 1 and the C model on CPU 0. Without the fallback the
 * macros expand to nothing and the kernels have the public names.
 */

#include <zsdr/zsdr_place.h>
#include <zdsp/zdsp.h>
#include <zdsp/pack.h>

ZDSP_VEC_WRAP_VOID(zdsp_pack_planes_shr6,
		    (int8_t *dst_i, int8_t *dst_q, const int16_t *i, const int16_t *q, size_t count),
		    (dst_i, dst_q, i, q, count))
