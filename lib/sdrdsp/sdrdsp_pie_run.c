/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The vector unit of the ESP32-S3 for a run of sdrdsp kernel calls (sdrdsp_pie.S): the registers
 * are not part of the thread context, so no other thread may run on this CPU while they are live.
 */

#include <zsdr/zsdr_place.h>
#include <zephyr/kernel.h>

#include <zsdr/sdrdsp.h>
#include <zsdr/zsdr_xtensa.h>

/* Interrupts off, unit enabled. */
ZSDR_CODE(PACED_SAMPLE, sdr_pie_begin) unsigned int sdr_pie_begin(void)
{
	unsigned int key = arch_irq_lock();

	zsdr_pie_enable();
	return key;
}

ZSDR_CODE(PACED_SAMPLE, sdr_pie_end) void sdr_pie_end(unsigned int key)
{
	arch_irq_unlock(key);
}
