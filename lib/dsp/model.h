/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Helpers of the C models (bit exact twins of the vector kernels), private to lib/dsp.
 */

#ifndef ZDSP_MODEL_H_
#define ZDSP_MODEL_H_

#include <stdint.h>

static ALWAYS_INLINE int32_t s16(int64_t value)
{
	return value > 32767 ? 32767 : (value < -32768 ? -32768 : (int32_t)value);
}

/* The vector unit's 16 bit multiply with SAR = sh: the product shifted down (floor), kept in 16 bits. */
static ALWAYS_INLINE int32_t vmul(int32_t lhs, int32_t rhs, unsigned sh)
{
	return (int16_t)((lhs * rhs) >> sh);
}

#endif /* ZDSP_MODEL_H_ */
