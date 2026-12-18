/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The two loops of the packer that run on every sample: the fused copy and sum, and the over-range scan. Their own file
 * for -O3 (CMakeLists.txt); the image is -Os.
 */
#include <stdint.h>
#include <string.h>

#include <zephyr/sys/util.h>
#include <zephyr/toolchain.h>

#include "pack.h"

/*
 * The 32 bit words summed with their carries counted: the sum of the words, whole, is `sum` + `carries` * 2^32. A 64
 * bit accumulator on this 32 bit core costs the carry in extra instructions on every word; this is one add, one compare
 * and one add.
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


/* the kernel's output (pack_pie.S): eight u32 sum lanes, then the signed byte max and min of 16 lanes each */
#define PIE_BLOCK_BYTES 16U
#define PIE_LANES       8U
#define PIE_OUT_WORDS   16U

void ws_pack_pie_fold(const uint32_t out[PIE_OUT_WORDS], uint64_t *sum, bool *clipped)
{
	const int8_t *max_bytes = (const int8_t *)&out[PIE_LANES];
	const int8_t *min_bytes = (const int8_t *)&out[PIE_LANES + 4U];
	uint64_t lanes = 0U;
	bool hit = false;

	for (unsigned int i = 0U; i < PIE_LANES; i++) {
		lanes += out[i];
	}
	/* the lanes are the sum of the 16 bit halves: as the host order words' sum, folded the same way */
	*sum = fold_host_sum((uint32_t)lanes, (uint32_t)(lanes >> 32));
	/* max and min start at 0: the max is 0x7f iff a byte was 0x7f, the min -128 iff a byte was 0x80 */
	for (unsigned int i = 0U; i < PIE_BLOCK_BYTES; i++) {
		hit |= max_bytes[i] == 0x7f || min_bytes[i] == -128;
	}
	*clipped = hit;
}

#ifdef CONFIG_ZSDR_WEB_PIE
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <riscv/rv_utils.h>

/* the lanes are u32 sums of 16 bit halves: past this many bytes they could wrap (vadd.u32 saturates) */
#define PIE_MAX_BYTES (16384U * 16U)

enum pie_state { PIE_UNTESTED, PIE_OK, PIE_BAD };
static atomic_t pie_state = ATOMIC_INIT(PIE_UNTESTED);
static uint32_t pie_packets;

void ws_pie_copy_sum(uint8_t *dst, const uint8_t *src, uint32_t blocks16, uint32_t out[PIE_OUT_WORDS]);

void ws_pack_pie_refuse(void)
{
	atomic_set(&pie_state, PIE_BAD);
}

uint32_t ws_pack_pie_packets(void)
{
	return pie_packets;
}

/*
 * The copy with its sum and over-range flag in one pass of the PIE vector unit, which only CPU 1 has (the radio thread
 * is pinned there, ws_pack_pie_start() decided that once): 128 bit loads of the radio's ring, which no cache covers,
 * instead of word loads.
 */
bool ws_pack_copy_sum_pie(uint8_t *dst, const uint8_t *src, size_t length_bytes, uint64_t *sum, bool *clipped)
{
	uint32_t out[PIE_OUT_WORDS] __aligned(16);

	if (atomic_get(&pie_state) != PIE_OK ||
	    (((uintptr_t)dst | (uintptr_t)src | length_bytes) & (PIE_BLOCK_BYTES - 1U)) != 0U || length_bytes == 0U ||
	    length_bytes > PIE_MAX_BYTES) {
		return false;
	}
	ws_pie_copy_sum(dst, src, length_bytes / PIE_BLOCK_BYTES, out);
	/* the vector stores must have reached the cache before the caller's write back of the segment reads it */
	__asm__ volatile("fence" ::: "memory");
	ws_pack_pie_fold(out, sum, clipped);
	pie_packets++;
	return true;
}

#define CHECK_MAX 96U

static bool check_one(const uint8_t *src, uint8_t *dst, size_t length_bytes)
{
	uint32_t out[PIE_OUT_WORDS] __aligned(16);
	uint64_t sum;
	bool clipped;

	memset(dst, 0x55, CHECK_MAX);
	ws_pie_copy_sum(dst, src, length_bytes / PIE_BLOCK_BYTES, out);
	ws_pack_pie_fold(out, &sum, &clipped);
	return memcmp(dst, src, length_bytes) == 0 &&
	       sum % 0xffffU == ws_pack_sum_be(src, length_bytes) % 0xffffU &&
	       clipped == ws_pack_clipped(src, length_bytes, 1U);
}

/*
 * patterns: 0xff, an LCG (clips), the LCG without 0x7f and 0x80 (never clips); then a lone 0x7f and 0x80 at every
 * position
 */
static bool self_check(void)
{
	static const size_t lens[] = {16, 32, 48, 96};
	uint8_t src[CHECK_MAX] __aligned(16);
	uint8_t dst[CHECK_MAX] __aligned(16);
	uint32_t lcg = 12345U;

	for (unsigned int pattern = 0U; pattern < 3U; pattern++) {
		for (size_t k = 0U; k < sizeof(src); k++) {
			lcg = lcg * 1664525U + 1013904223U;
			src[k] = pattern == 0U ? 0xffU : (uint8_t)(lcg >> 24);
			if (pattern == 2U && (src[k] == 0x7fU || src[k] == 0x80U)) {
				src[k] ^= 0x03U;
			}
		}
		for (unsigned int i = 0U; i < ARRAY_SIZE(lens); i++) {
			if (!check_one(src, dst, lens[i])) {
				return false;
			}
		}
	}
	for (unsigned int value = 0x7fU; value <= 0x80U; value++) {
		for (size_t position = 0U; position < CHECK_MAX; position++) {
			memset(src, 0, sizeof(src));
			src[position] = (uint8_t)value;
			if (!check_one(src, dst, CHECK_MAX)) {
				return false;
			}
		}
	}
	return true;
}

void ws_pack_pie_start(void)
{
	/* PIE is an illegal instruction on CPU 0: touch nothing there */
	if (atomic_get(&pie_state) == PIE_BAD || _current_cpu->id != 1) {
		atomic_set(&pie_state, PIE_BAD);
		return;
	}
	rv_utils_enable_pie();
	atomic_set(&pie_state, self_check() ? PIE_OK : PIE_BAD);
}

bool ws_pack_pie_active(void)
{
	return atomic_get(&pie_state) == PIE_OK;
}
#else
void ws_pack_pie_refuse(void)
{
}

void ws_pack_pie_start(void)
{
}

bool ws_pack_pie_active(void)
{
	return false;
}

uint32_t ws_pack_pie_packets(void)
{
	return 0U;
}

/* weak: the unit test of the packer stands in for the PIE unit (tests/unit/zsdr_web_pack) */
__weak bool ws_pack_copy_sum_pie(uint8_t *dst, const uint8_t *src, size_t length_bytes, uint64_t *sum, bool *clipped)
{
	ARG_UNUSED(dst);
	ARG_UNUSED(src);
	ARG_UNUSED(length_bytes);
	ARG_UNUSED(sum);
	ARG_UNUSED(clipped);
	return false;
}
#endif
