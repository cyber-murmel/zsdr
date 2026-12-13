/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Small helpers the decoders share (decode.h): binary angles as frequencies, dB scales. Plain
 * C, header only. The angle itself is include/zdsp/atan2.h's.
 */

#ifndef DEC_UTIL_H_
#define DEC_UTIL_H_

#include <math.h>
#include <stdint.h>

/* A full-scale carrier (512 raw units) in the channelizer's output: cfg.gain 32 times. */
#define DEC_FULL_SCALE 16384.0f

/* A binary angle a sample (or a symbol) as a frequency, Hz, at @p rate samples (symbols) a second. */
static inline float dec_angle_hz(float angle, float rate)
{
	return angle * rate / 65536.0f;
}

/* dB relative to the receiver's full scale, times 10, of a power in output units squared. */
static inline int16_t dec_dbfs_x10(float power)
{
	float level_db;

	if (power <= 0.0f) {
		return -32768;
	}
	level_db = 100.0f * log10f(power / (DEC_FULL_SCALE * DEC_FULL_SCALE));
	if (level_db < -32767.0f) {
		return -32767;
	}
	if (level_db > 32767.0f) {
		return 32767;
	}
	return (int16_t)lrintf(level_db);
}

#endif /* DEC_UTIL_H_ */
