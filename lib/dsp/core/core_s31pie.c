/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The vector unit of the ESP32-S31 (PIE v2.2) for a run of kernel calls (the *_s31pie.S files). It is
 * CPU 1's only (CPU 0: the state CSR reads 0 and a vector instruction is illegal), and its registers
 * are not saved by Zephyr, so a run holds the interrupt lock of its core from begin to end
 * (include/zdsp/zdsp.h). The CPU policy is chosen in Kconfig (ZDSP_VEC_OFF_CORE). In both, begin on CPU 0
 * only takes the lock and enables nothing (the first kernel would fault, not begin):
 *  - ZDSP_VEC_OFF_CORE_ASSERT: the caller's thread is pinned to CPU 1, begin asserts it;
 *  - ZDSP_VEC_OFF_CORE_FALLBACK_C: the kernels' wrappers (ZDSP_VEC_WRAP) call their C model on CPU 0.
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/__assert.h>

#include <zsdr/zsdr_place.h>
#include <zdsp/zdsp.h>

/*
 * State CSRs 0x7f2 (the unit) and 0x7f1 (hardware loops): 1 is the initial state. Then bit 1 of the
 * unit's cfg register, unaligned vector access: esp.movx.r.cfg t6, ori t6, t6, 2 and esp.movx.w.cfg
 * t6 as words (the Zephyr SDK's assembler knows no esp.*; the encodings are v2.2's).
 */
static ALWAYS_INLINE void pie_enable(void)
{
	register uint32_t cfg __asm__("t6");

	__asm__ volatile("csrwi 0x7f2, 1\n\t"
			 "csrwi 0x7f1, 1\n\t"
			 ".word 0x8080279b\n\t"
			 "ori %0, %0, 2\n\t"
			 ".word 0x9087a01b"
			 : "=r"(cfg)
			 :
			 : "memory");
}

/* Interrupts off; the unit enabled where this CPU has it, never a vector instruction elsewhere. */
ZSDR_CODE(PACED_SAMPLE, zdsp_vec_begin) unsigned int zdsp_vec_begin(void)
{
	unsigned int key = arch_irq_lock();
	bool on_unit_core = arch_curr_cpu()->id == CONFIG_ZDSP_CAP_VEC_CORE;

#if !defined(CONFIG_ZDSP_VEC_OFF_CORE_FALLBACK_C)
	__ASSERT(on_unit_core, "the vector unit is another core's: pin the thread to it");
#endif
	if (on_unit_core) {
		pie_enable();
	}
	return key;
}

ZSDR_CODE(PACED_SAMPLE, zdsp_vec_end) void zdsp_vec_end(unsigned int key)
{
	arch_irq_unlock(key);
}

#if defined(CONFIG_ZDSP_CORE_SMOKE)
/* The self test's kernel (core_s31pie.S) behind the CPU policy's wrapper. */
ZDSP_VEC_WRAP_VOID(zdsp_core_smoke, (int16_t *out, const int16_t *input), (out, input))
#endif
