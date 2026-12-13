/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * int16 samples to int8 and back (module pack): the block pack of the ring sink with its vector kernels
 * (lib/dsp/pack/pack_s3pie.S and pack_p4pie.S, C model pack.c), the widening of int8 samples and the per sample saturation.
 * The saturations and the widening are inline: a loop calling them has them in its body, and no
 * kernel would do better than the instruction they are. Every variant keeps the bits of the caller it
 * came from; none is another's with a parameter changed.
 */

#ifndef ZDSP_PACK_H_
#define ZDSP_PACK_H_

#include <zephyr/toolchain.h>

#include <zdsp/zdsp.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The shift of zdsp_pack_planes_shr6, the ring sink's: the int8 step is 64 int16 steps. */
#define ZDSP_PACK_SHIFT 6

/* @p value to -128 .. 127 (the saturation of the 4 samples per symbol receiver and of the RSSI). */
static ALWAYS_INLINE int8_t zdsp_sat8(int32_t value)
{
	return (int8_t)(value > 127 ? 127 : (value < -128 ? -128 : value));
}

/*
 * @p value to -127 .. 127 (the paced receive's, which keeps -128 free): one compare in the common case,
 * the clamp only when out of range.
 */
static ALWAYS_INLINE int8_t zdsp_sat8_sym(int32_t value)
{
	if (__builtin_expect((uint32_t)value + 127U > 254U, 0)) {
		value = value < 0 ? -127 : 127;
	}
	return (int8_t)value;
}

/*
 * Two planes of int16 to int8 on the top only: dst_i[k] = MIN(i[k] >> 6, 127), dst_q[k] likewise, for k < count
 * (the arithmetic shift floors; the -fs/4 mix can make +8192, one past int8 after the shift, and the stream
 * has no value below -8192, so there is no lower clamp). Any count and any source alignment (i and q
 * need not share theirs). Precondition: dst_q has the same alignment modulo 16 as dst_i (the ring's two
 * planes): the kernel takes its head count from dst_i and its vector stores drop the low address bits;
 * the C model asserts it under CONFIG_ASSERT. The callers have the vector unit enabled (zdsp_vec_begin()).
 */
void zdsp_pack_planes_shr6(int8_t *dst_i, int8_t *dst_q, const int16_t *i, const int16_t *q, size_t count);

/* The C model, bit for bit the kernel (and the public name when the build has no kernel). */
void zdsp_pack_planes_shr6_c(int8_t *dst_i, int8_t *dst_q, const int16_t *i, const int16_t *q, size_t count);

/*
 * Two planes of int8 to int16 at the middle of the step: i[k] = src_i[k] * 2^shift + bias (the ring sink's
 * reader: shift 6 and bias 32, so that a pack followed by this one has no bias at DC).
 */
static ALWAYS_INLINE void zdsp_pack_widen_planes(int16_t *i, int16_t *q, const int8_t *src_i, const int8_t *src_q,
					  size_t count, unsigned int shift, int16_t bias)
{
	for (size_t k = 0; k < count; k++) {
		i[k] = (int16_t)(src_i[k] * (1 << shift) + bias);
		q[k] = (int16_t)(src_q[k] * (1 << shift) + bias);
	}
}

/* @p pairs interleaved (I, Q) int8 pairs to int16 as they are. */
static ALWAYS_INLINE void zdsp_pack_widen_iq(int16_t *dst, const int8_t *src, size_t pairs)
{
	for (size_t k = 0; k < 2U * pairs; k++) {
		dst[k] = src[k];
	}
}

#ifdef __cplusplus
}
#endif

#endif /* ZDSP_PACK_H_ */
