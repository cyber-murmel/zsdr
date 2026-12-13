/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The vector unit's self test on the ESP32-S3 (the C model: core.c).
 *
 * void zdsp_core_smoke(int16_t *out, const int16_t *in);   a2, a3, both 16 byte aligned
 * out = in + 0 through q registers: load, add a zeroed register, store.
 */

#include <zsdr/zsdr_place.h>

#if defined(CONFIG_ZDSP_CORE_SMOKE)
	ZSDR_ASM_SECTION(PACED_SAMPLE, zdsp_core_smoke)
	.align	4
	.global	zdsp_core_smoke
	.type	zdsp_core_smoke, @function
zdsp_core_smoke:
	entry	a1, 16
	ee.zero.q	q1
	ee.vld.128.ip	q0, a3, 0
	ee.vadds.s16	q2, q0, q1
	ee.vst.128.ip	q2, a2, 0
	retw.n
	.size	zdsp_core_smoke, . - zdsp_core_smoke
#endif /* CONFIG_ZDSP_CORE_SMOKE */
