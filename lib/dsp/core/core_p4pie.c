/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The vector unit of the ESP32-P4 (PIE v2.1) for a run of kernel calls (the *_p4pie.S files). Its
 * registers and its enable are per core and Zephyr does not save them, so a run holds the interrupt lock
 * of its core from begin to end: no thread and no interrupt of this core touches the registers meanwhile
 * (include/zdsp/zdsp.h). Begin enables the unit on the core it runs on, so a thread may move between
 * runs. The channelizer (lib/zsdr/src/zsdr_pfbq.c) uses it too.
 */

#include <zephyr/kernel.h>

#include <zsdr/zsdr_place.h>
#include <zdsp/zdsp.h>

/*
 * State CSRs 0x7f2 (the unit) and 0x7f1 (its hardware loops): 1 is the initial state, Zephyr leaves
 * them off. Then bit 1 of the unit's cfg register, unaligned vector access: esp.movx.r.cfg t6,
 * ori t6, t6, 2 and esp.movx.w.cfg t6 as words (the Zephyr SDK's assembler knows no esp.*).
 */
static ALWAYS_INLINE void pie_enable(void)
{
	register uint32_t cfg __asm__("t6");

	__asm__ volatile("csrwi 0x7f2, 1\n\t"
			 "csrwi 0x7f1, 1\n\t"
			 ".word 0x80d007df\n\t"
			 "ori %0, %0, 2\n\t"
			 ".word 0x90d7805f"
			 : "=r"(cfg)
			 :
			 : "memory");
}

/* Interrupts off, unit enabled. */
ZSDR_CODE(PACED_SAMPLE, zdsp_vec_begin) unsigned int zdsp_vec_begin(void)
{
	unsigned int key = arch_irq_lock();

	pie_enable();
	return key;
}

ZSDR_CODE(PACED_SAMPLE, zdsp_vec_end) void zdsp_vec_end(unsigned int key)
{
	arch_irq_unlock(key);
}
