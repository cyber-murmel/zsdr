/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The two loops of the packer that run on every sample: the fused copy and sum, and the over-range scan. Their own file
 * for -O3 (CMakeLists.txt); the image is -Os.
 */
#include <stdint.h>
#include <string.h>

#include <zephyr/toolchain.h>

#include "pack.h"

/*
 * The 32 bit words summed with their carries counted: the sum of the words, whole, is `sum` + `carries` * 2^32. A 64 bit
 * accumulator on this 32 bit core costs the carry in extra instructions on every word; this is one add, one compare and
 * one add.
 */
static ALWAYS_INLINE void add_word(uint32_t *sum, uint32_t *carries, uint32_t word)
{
	*sum += word;
	*carries += *sum < word ? 1U : 0U;
}

/* the sum of the words in host order, folded to 16 bits, as the sum of big endian 16 bit words */
static ALWAYS_INLINE uint64_t fold_host_sum(uint32_t sum, uint32_t carries)
{
	uint64_t acc = (uint64_t)sum + carries;
	uint16_t folded;

	/* the end around carry makes the byte order of the result the only difference to the big endian sum */
	acc = (acc & 0xffffffffU) + (acc >> 32);
	acc = (acc & 0xffffU) + (acc >> 16);
	acc = (acc & 0xffffU) + (acc >> 16);
	acc = (acc & 0xffffU) + (acc >> 16);
	folded = (uint16_t)acc;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	folded = (uint16_t)((folded >> 8) | (folded << 8));
#endif
	return folded;
}

/*
 * The source is the radio's ring in internal RAM that no cache covers: every load of it waits for the bus, so four are
 * issued before their stores and adds (the 64 bit accumulator and the one word loop took 12.8 cycles a word, 4.3 k
 * cycles a packet, on the board).
 */
uint64_t ws_pack_copy_sum(uint8_t *dst, const uint8_t *src, size_t length_bytes)
{
	uint32_t sum = 0U;
	uint32_t carries = 0U;
	size_t i = 0U;

	if ((((uintptr_t)dst | (uintptr_t)src) & 3U) != 0U) {
		memcpy(dst, src, length_bytes);
		return ws_pack_sum_be(dst, length_bytes);
	}
	for (; i + 16U <= length_bytes; i += 16U) {
		const uint32_t word0 = *(const uint32_t *)(src + i);
		const uint32_t word1 = *(const uint32_t *)(src + i + 4U);
		const uint32_t word2 = *(const uint32_t *)(src + i + 8U);
		const uint32_t word3 = *(const uint32_t *)(src + i + 12U);

		*(uint32_t *)(dst + i) = word0;
		*(uint32_t *)(dst + i + 4U) = word1;
		*(uint32_t *)(dst + i + 8U) = word2;
		*(uint32_t *)(dst + i + 12U) = word3;
		add_word(&sum, &carries, word0);
		add_word(&sum, &carries, word1);
		add_word(&sum, &carries, word2);
		add_word(&sum, &carries, word3);
	}
	for (; i + 4U <= length_bytes; i += 4U) {
		const uint32_t word = *(const uint32_t *)(src + i);

		*(uint32_t *)(dst + i) = word;
		add_word(&sum, &carries, word);
	}
	/* 1 to 3 bytes left: copied, and summed as cs_sum() does (an odd last byte is a high half) */
	memcpy(dst + i, src + i, length_bytes - i);
	return fold_host_sum(sum, carries) + ws_pack_sum_be(dst + i, length_bytes - i);
}

/*
 * Whether a looked at word has a byte of 0x7f or 0x80 (the 8+8 bit sample at the end of its range), as vrt_clipped()
 * answers it, without its two compares of a zero byte. The byte is 0x7f or 0x80 when bit 7 differs from bit 6 and bits
 * 6 to 0 are all alike: (w ^ w >> 1) is 0x40 in the bits 6 to 0 of that byte, so `marked` has a zero byte there. The
 * bytes of `marked` are 0x7f at most, so adding 0x7f7f7f7f carries into no neighbour and sets bit 7 of exactly the
 * bytes that are not zero.
 */
bool ws_pack_clipped(const uint8_t *payload, size_t length_bytes, unsigned int stride)
{
	const uint32_t *word = (const uint32_t *)__builtin_assume_aligned(payload, 4);
	const size_t count = length_bytes / 4U;
	uint32_t all_nonzero = 0xffffffffU;

	if (stride == 0U) {
		stride = 1U;
	}
	for (size_t k = 0U; k < count; k += stride) {
		const uint32_t folded = word[k] ^ (word[k] >> 1);
		const uint32_t marked = (folded & 0x7f7f7f7fU) ^ 0x40404040U;

		all_nonzero &= marked + 0x7f7f7f7fU;
	}
	return (all_nonzero & 0x80808080U) != 0x80808080U;
}

