/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Freestanding runtime of the core: a static arena, sin and cos for the tables, a 4 lane log2.
 * The wasm build has no libc, so everything the core needs from one lives here. */
#ifndef ZSDR_RT_H
#define ZSDR_RT_H

#include <stdint.h>

#define PI_RAD 3.14159265358979323846
/* Floats per vector register: the FFT and the row conversion work four bins at a time. */
#define SIMD_LANES 4u

enum rt_error { RT_ERR_NO_MEMORY = -12, RT_ERR_INVALID = -22 };

/* GCC and clang vector extensions: wasm SIMD128 on wasm, SSE or NEON natively, from one source. */
typedef float f32x4 __attribute__((vector_size(16), aligned(16)));
typedef int32_t i32x4 __attribute__((vector_size(16), aligned(16)));

/* Buffers are sized once per FFT size: configure resets the arena and allocates again. */
void rt_reset_arena(void);

/* Zeroed, 16 byte aligned; NULL when the arena is exhausted. */
void *rt_alloc_bytes(uint32_t length_bytes);

/* Accurate to double rounding for |angle| up to a few thousand radians. */
double rt_sin_rad(double angle_rad);
double rt_cos_rad(double angle_rad);

/* log2 of positive normal floats, absolute error below 2e-5 (0.0001 dB). */
f32x4 rt_log2_f32x4(f32x4 value);

#endif
