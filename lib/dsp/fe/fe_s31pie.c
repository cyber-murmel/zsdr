/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The public symbols of the fe kernels (fe_s31pie.S) under the CPU policy ZDSP_VEC_OFF_CORE_FALLBACK_C
 * (include/zdsp/zdsp.h): they call the kernel on CPU 1 and the C model on CPU 0. Without the fallback the
 * macros expand to nothing and the kernels have the public names.
 */

#include <zsdr/zsdr_place.h>
#include <zdsp/zdsp.h>
#include <zdsp/fe.h>

ZDSP_VEC_WRAP_VOID(zdsp_fe_run, (const struct zdsp_fe_job *job), (job))
ZDSP_VEC_WRAP_VOID(zdsp_fe_hb, (const struct zdsp_fe_hb_job *job), (job))
