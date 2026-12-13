/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The vector unit's self test on the ESP32-S31 (the C model: core.c), assembled by Espressif's
 * assembler from the preprocessed file (lib/dsp/zdsp.cmake). Its public symbol is the CPU policy's
 * wrapper in core_s31pie.c, which calls this kernel on CPU 1 (zdsp_asm.h).
 *
 * void zdsp_core_smoke(int16_t *out, const int16_t *in);   a0, a1, both 16 byte aligned
 * out = in + 0 through q registers: load, add a zeroed register, store.
 */

#include <zdsp/zdsp_asm.h>
#include <zsdr/zsdr_place.h>

#if defined(CONFIG_ZDSP_CORE_SMOKE)
	ZSDR_ASM_SECTION(PACED_SAMPLE, zdsp_core_smoke)
	.align	2
	.global	ZDSP_KERN(zdsp_core_smoke)
	.type	ZDSP_KERN(zdsp_core_smoke), @function
ZDSP_KERN(zdsp_core_smoke):
	esp.zero.q	q1
	esp.vld.128.ip	q0, a1, 0
	esp.vadd.s16	q2, q0, q1
	esp.vst.128.ip	q2, a0, 0
	ret
	.size	ZDSP_KERN(zdsp_core_smoke), . - ZDSP_KERN(zdsp_core_smoke)
#endif /* CONFIG_ZDSP_CORE_SMOKE */
