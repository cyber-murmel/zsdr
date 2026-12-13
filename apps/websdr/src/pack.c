/* SPDX-License-Identifier: GPL-3.0-or-later */

#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/toolchain.h>

#include "pack.h"

void ws_pack_init(struct ws_pack *pack, uint32_t stream_id)
{
	memset(pack, 0, sizeof(*pack));
	pack->stream_id = stream_id;
}

void ws_pack_run(struct ws_pack *pack, uint32_t rate, uint64_t index, bool continuation)
{
	pack->rate = rate;
	vrt_clock_seek(&pack->clk, rate, index);
	pack->clk_valid = true;
	if (continuation) {
		pack->loss = true;
	}
}

void ws_pack_loss(struct ws_pack *pack)
{
	pack->loss = true;
}

/* the sum of big endian 16 bit words of length_bytes (even) bytes */
static uint64_t sum_be_words(const uint8_t *data, size_t length_bytes)
{
	uint64_t sum = 0U;

	for (size_t i = 0U; i + 1U < length_bytes; i += 2U) {
		sum += ((uint32_t)data[i] << 8) | data[i + 1U];
	}
	return sum;
}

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
 * cycles a packet, on the board). -O3 for this one function: the image is -Os.
 */
__attribute__((optimize("O3"))) uint64_t ws_pack_copy_sum(uint8_t *dst, const uint8_t *src, size_t length_bytes)
{
	uint32_t sum = 0U;
	uint32_t carries = 0U;
	size_t i = 0U;

	if ((((uintptr_t)dst | (uintptr_t)src) & 3U) != 0U) {
		memcpy(dst, src, length_bytes);
		return sum_be_words(dst, length_bytes);
	}
	for (; i + 16U <= length_bytes; i += 16U) {
		const uint32_t w0 = *(const uint32_t *)(src + i);
		const uint32_t w1 = *(const uint32_t *)(src + i + 4U);
		const uint32_t w2 = *(const uint32_t *)(src + i + 8U);
		const uint32_t w3 = *(const uint32_t *)(src + i + 12U);

		*(uint32_t *)(dst + i) = w0;
		*(uint32_t *)(dst + i + 4U) = w1;
		*(uint32_t *)(dst + i + 8U) = w2;
		*(uint32_t *)(dst + i + 12U) = w3;
		add_word(&sum, &carries, w0);
		add_word(&sum, &carries, w1);
		add_word(&sum, &carries, w2);
		add_word(&sum, &carries, w3);
	}
	for (; i < length_bytes; i += 4U) {
		const uint32_t word = *(const uint32_t *)(src + i);

		*(uint32_t *)(dst + i) = word;
		add_word(&sum, &carries, word);
	}
	return fold_host_sum(sum, carries);
}

/*
 * Whether a looked at word has a byte of 0x7f or 0x80 (the 8+8 bit sample at the end of its range), as vrt_clipped()
 * answers it, without its two compares of a zero byte. The byte is 0x7f or 0x80 when bit 7 differs from bit 6 and bits
 * 6 to 0 are all alike: (w ^ w >> 1) is 0x40 in the bits 6 to 0 of that byte, so g below has a zero byte; the carry of
 * g + 0x7f7f7f7f (the bytes of g are 0x7f at most, so none crosses) sets bit 7 of every other byte.
 */
__attribute__((optimize("O3"))) bool ws_pack_clipped(const uint8_t *payload, size_t length_bytes, unsigned int stride)
{
	const uint32_t *word = (const uint32_t *)__builtin_assume_aligned(payload, 4);
	const size_t count = length_bytes / 4U;
	uint32_t all_nonzero = 0xffffffffU;

	for (size_t k = 0U; k < count; k += stride) {
		const uint32_t folded = word[k] ^ (word[k] >> 1);
		const uint32_t g = (folded & 0x7f7f7f7fU) ^ 0x40404040U;

		all_nonzero &= (g + 0x7f7f7f7fU) | g;
	}
	return (all_nonzero & 0x80808080U) != 0x80808080U;
}

/*
 * vrt_over_range() of the payload, looked at in its copy when that is word aligned: the copy is in the data cache
 * (the source reads at the bus's pace), and it is the same bytes. Only 8+8 bit items (2 bytes a sample) are checked.
 */
static bool over_range(uint32_t rate, const uint8_t *copy, const uint8_t *payload, size_t payload_bytes)
{
	if (vrt_bytes_per_sample(rate) != 2U) {
		return false;
	}
	if ((((uintptr_t)copy) & 3U) != 0U) {
		return vrt_over_range(payload, payload_bytes, WS_CLIP_STRIDE, rate);
	}
	return ws_pack_clipped(copy, payload_bytes, WS_CLIP_STRIDE);
}

int ws_pack_add_sum(struct ws_pack *pack, uint8_t *msg, size_t *msg_bytes, const uint8_t *payload, size_t payload_bytes,
		    uint64_t index, uint64_t *sum)
{
	const unsigned int bytes_per_sample = vrt_bytes_per_sample(pack->rate);
	uint8_t *pkt = msg + *msg_bytes;

	if (payload_bytes == 0U || payload_bytes % 4U != 0U || payload_bytes > WS_PKT_PAYLOAD || pack->rate == 0U) {
		return -EINVAL;
	}
	if (*msg_bytes + VRT_DATA_HDR_BYTES + payload_bytes + VRT_TRAILER_BYTES > WS_MSG_BYTES) {
		return -ENOSPC;
	}

	if (!pack->clk_valid || pack->clk.index != index) {
		/* a gap (or the first packet): the time is the sample index's, and samples are missing */
		if (pack->clk_valid) {
			pack->loss = true;
		}
		vrt_clock_seek(&pack->clk, pack->rate, index);
		pack->clk_valid = true;
	}

	if (sum != NULL) {
		*sum = ws_pack_copy_sum(pkt + VRT_DATA_HDR_BYTES, payload, payload_bytes);
	} else {
		memcpy(pkt + VRT_DATA_HDR_BYTES, payload, payload_bytes);
	}
	vrt_put_trailer(pkt + VRT_DATA_HDR_BYTES + payload_bytes,
			vrt_trailer_word(false, over_range(pack->rate, pkt + VRT_DATA_HDR_BYTES, payload, payload_bytes),
					 pack->loss));
	vrt_data_header(pkt, pack->stream_id, pack->count & 0xfU, vrt_packet_words(payload_bytes), pack->clk.sec,
			vrt_clock_ps(&pack->clk));
	if (sum != NULL) {
		*sum += sum_be_words(pkt, VRT_DATA_HDR_BYTES) +
			sum_be_words(pkt + VRT_DATA_HDR_BYTES + payload_bytes, VRT_TRAILER_BYTES);
	}
	vrt_clock_advance(&pack->clk, (uint32_t)(payload_bytes / bytes_per_sample));
	pack->count = (pack->count + 1U) & 0xfU;
	pack->loss = false;
	*msg_bytes += VRT_DATA_HDR_BYTES + payload_bytes + VRT_TRAILER_BYTES;

	return 0;
}

int ws_pack_add(struct ws_pack *pack, uint8_t *msg, size_t *msg_bytes, const uint8_t *payload, size_t payload_bytes,
		uint64_t index)
{
	return ws_pack_add_sum(pack, msg, msg_bytes, payload, payload_bytes, index, NULL);
}

void ws_pack_mark_loss(uint8_t *msg)
{
	uint8_t *trailer = msg + VRT_DATA_HDR_BYTES + WS_PKT_PAYLOAD;
	const uint32_t cur = ((uint32_t)trailer[0] << 24) | ((uint32_t)trailer[1] << 16) | ((uint32_t)trailer[2] << 8) |
			     trailer[3];

	vrt_put_trailer(trailer, cur | vrt_trailer_word(false, false, true));
}
