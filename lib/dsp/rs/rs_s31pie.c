/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The public symbols of the rs kernels (rs_s31pie.S) under the CPU policy ZDSP_VEC_OFF_CORE_FALLBACK_C
 * (include/zdsp/zdsp.h): they call the kernel on CPU 1 and the C model on CPU 0. Without the fallback the
 * macros expand to nothing and the kernels have the public names.
 */

#include <zsdr/zsdr_place.h>
#include <zdsp/zdsp.h>
#include <zdsp/rs.h>

ZDSP_VEC_WRAP_VOID(zdsp_rs_vec,
		    (const int16_t *xi, const int16_t *xq, const int16_t *h, uint32_t nvec, int16_t *oi, int16_t *oq),
		    (xi, xq, h, nvec, oi, oq))
ZDSP_VEC_WRAP_VOID(zdsp_rs_run, (struct zdsp_rs_job *job), (job))
