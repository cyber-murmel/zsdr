/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The vector unit's self test on the ESP32-P4 (the C model: core.c), assembled by Espressif's
 * assembler from the preprocessed file (lib/dsp/zdsp.cmake).
 *
 * void zdsp_core_smoke(int16_t *out, const int16_t *in);   a0, a1, both 16 byte aligned
 * out = in + 0 through q registers: load, add a zeroed register, store.
 */

#include <zsdr/zsdr_place.h>

#if defined(CONFIG_ZDSP_CORE_SMOKE)
	ZSDR_ASM_SECTION(PACED_SAMPLE, zdsp_core_smoke)
	.align	2
	.global	zdsp_core_smoke
	.type	zdsp_core_smoke, @function
zdsp_core_smoke:
	esp.zero.q	q1
	esp.vld.128.ip	q0, a1, 0
	esp.vadd.s16	q2, q0, q1
	esp.vst.128.ip	q2, a0, 0
	ret
	.size	zdsp_core_smoke, . - zdsp_core_smoke
#endif /* CONFIG_ZDSP_CORE_SMOKE */
