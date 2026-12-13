/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The public symbols of the fs4 kernels (fs4_s31pie.S) under the CPU policy ZDSP_VEC_OFF_CORE_FALLBACK_C
 * (include/zdsp/zdsp.h): they call the kernel on CPU 1 and the C model on CPU 0. Without the fallback the
 * macros expand to nothing and the kernels have the public names.
 */

#include <zsdr/zsdr_place.h>
#include <zdsp/zdsp.h>
#include <zdsp/fs4.h>

ZDSP_VEC_WRAP_VOID(zdsp_fs4_rotate_planes, (int16_t *plane_i, int16_t *plane_q, unsigned int groups8),
		    (plane_i, plane_q, groups8))
