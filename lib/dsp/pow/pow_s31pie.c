/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The public symbols of the pow kernels (pow_s31pie.S) under the CPU policy ZDSP_VEC_OFF_CORE_FALLBACK_C
 * (include/zdsp/zdsp.h): they call the kernel on CPU 1 and the C model on CPU 0. Without the fallback the
 * macros expand to nothing and the kernels have the public names.
 */

#include <zsdr/zsdr_place.h>
#include <zdsp/zdsp.h>
#include <zdsp/pow.h>

ZDSP_VEC_WRAP(uint32_t, zdsp_pow_sum, (const int16_t *x, uint32_t n), (x, n))
