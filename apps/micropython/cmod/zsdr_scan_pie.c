/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The Scan app's FFT and the frame passes before it on the ESP32-S3's vector unit (zsdr_scan.h):
 * the 16-bit FFT of lib/dsp/fft16 and zsdr_scan_vec.S, which the
 * app's build assembles beside MicroPython.
 */

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/arch/cpu.h>

#include <zdsp/fft16.h>
#include <zdsp/zdsp.h>
#include <zsdr/zsdr_xtensa.h>

#include "zsdr_scan.h"

/* zsdr_scan_vec.S */
void zsdr_scan_minmax_pie(const int16_t *x, int16_t *mm);
void zsdr_scan_window_pie(const int16_t *x, int16_t *d, const int16_t *w2, const uint32_t *c,
			  uint32_t sar);

/*
 * The vector registers are not part of a thread's context: no other thread may run on this CPU
 * while they are live, so interrupts stay masked here for the kernel's 15 to 20 us (3500 to 4900
 * cycles on the XIAO; a scheduler lock would take an SMP kernel's global lock).
 */
void zsdr_scan_fft16(int16_t *data, const int16_t *twiddles)
{
	unsigned int key = zdsp_vec_begin();

	zdsp_fft16_run(data, ZSDR_SCAN_N, twiddles);
	zdsp_vec_end(key);
}

static bool aligned16(const void *address)
{
	return ((uintptr_t)address & 15U) == 0U;
}

/* A frame from a buffer the caller passed: in C where it is not 16-byte aligned. */
void zsdr_scan_minmax(const int16_t *frame, int16_t *minmax_out)
{
	unsigned int key;

	if (!aligned16(frame) || !aligned16(minmax_out)) {
		zsdr_scan_minmax_c(frame, minmax_out);
		return;
	}
	key = arch_irq_lock();
	zsdr_pie_enable();
	zsdr_scan_minmax_pie(frame, minmax_out);
	arch_irq_unlock(key);
}

void zsdr_scan_window(const int16_t *frame, int16_t *dst, const int16_t *window_pairs,
		      uint32_t centre, uint32_t sar)
{
	unsigned int key;

	if (!aligned16(frame) || !aligned16(dst) || !aligned16(window_pairs)) {
		zsdr_scan_window_c(frame, dst, window_pairs, centre, sar);
		return;
	}
	key = arch_irq_lock();
	zsdr_pie_enable();
	zsdr_scan_window_pie(frame, dst, window_pairs, &centre, sar);
	arch_irq_unlock(key);
}
