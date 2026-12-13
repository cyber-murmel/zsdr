/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The 16 bit FFT on the ESP32-S3 vector unit: esp-dsp's dsps_fft2r_sc16_aes3_ (fft16_s3pie.S includes the
 * kernel from the west project esp-dsp, its IDF scaffolding stays out), with what it expects of its
 * surroundings. The callers have the unit enabled and interrupts off (zdsp_vec_begin()); fft16.c has the
 * model.
 */

#include <zsdr/zsdr_place.h>

#include <zdsp/fft16.h>

extern int dsps_fft2r_sc16_aes3_(int16_t *data, int n, int16_t *w);

/* The kernel checks that its table (ours, passed in) was initialised. */
uint8_t dsps_fft2r_sc16_initialized = 1;

/* The kernel checks that n is a power of two. Hidden: its call8 cannot take a dynamic symbol (a multiapp
 * extension's). */
__attribute__((visibility("hidden"))) int dsp_is_power_of_two(int value)
{
	return value > 0 && (value & (value - 1)) == 0;
}

/* In IRAM like the vector unit's begin and end (core_s3pie.c), where a stall loses samples. Not in an
 * extension of apps/multiapp: the literal of the call into the kernel cannot reach back across the
 * script of its internal-code section there (module_fast.ld), and the shim then runs from flash. */
#if defined(CONFIG_ZSDR_AS_EXTENSION)
#define FFT16_RUN_PLACE
#else
#define FFT16_RUN_PLACE ZSDR_CODE(PACED_SAMPLE, zdsp_fft16_run)
#endif

FFT16_RUN_PLACE void zdsp_fft16_run(int16_t *data, uint32_t points, const int16_t *table)
{
	(void)dsps_fft2r_sc16_aes3_(data, (int)points, (int16_t *)table);
}
