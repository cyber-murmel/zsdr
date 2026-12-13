/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The one name a vector backend's assembly needs from the library's CPU policy (lib/dsp/Kconfig,
 * ZDSP_VEC_OFF_CORE), so that the .S files, which are preprocessed (lib/dsp/zdsp.cmake), and the C
 * wrappers of include/zdsp/zdsp.h agree. Nothing else here: the file is read by the assembler too.
 *
 * ZDSP_KERN(fn) is the symbol of the kernel whose public name is fn. Without the fallback it is fn
 * itself. With ZDSP_VEC_OFF_CORE_FALLBACK_C the public fn is a C wrapper (ZDSP_VEC_WRAP) that calls the
 * kernel on a CPU that has the vector unit and fn_c on the others, so the kernel is fn_kern:
 *
 *	.global	ZDSP_KERN(zdsp_x_run)
 *	ZDSP_KERN(zdsp_x_run):
 */

#ifndef ZDSP_ASM_H_
#define ZDSP_ASM_H_

#if defined(CONFIG_ZDSP_VEC_OFF_CORE_FALLBACK_C)
#define ZDSP_KERN(fn) fn##_kern
#else
#define ZDSP_KERN(fn) fn
#endif

#endif /* ZDSP_ASM_H_ */
