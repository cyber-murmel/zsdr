/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The vector unit of the ESP32-S3 for a run of kernel calls (the *_s3pie.S files): the registers are
 * not part of the thread context, so no other thread may run on this CPU while they are live.
 */

#include <zsdr/zsdr_place.h>
#include <zephyr/kernel.h>

#include <zdsp/zdsp.h>
#include <zsdr/zsdr_xtensa.h>

/* Interrupts off, unit enabled. */
ZSDR_CODE(PACED_SAMPLE, zdsp_vec_begin) unsigned int zdsp_vec_begin(void)
{
	unsigned int key = arch_irq_lock();

	zsdr_pie_enable();
	return key;
}

ZSDR_CODE(PACED_SAMPLE, zdsp_vec_end) void zdsp_vec_end(unsigned int key)
{
	arch_irq_unlock(key);
}
