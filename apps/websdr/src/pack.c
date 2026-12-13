/* SPDX-License-Identifier: GPL-3.0-or-later */

#include <errno.h>
#include <stdint.h>
#include <string.h>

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

/* copy length_bytes (a multiple of 4) bytes and return their sum as big endian 16 bit words, in one pass */
static uint64_t copy_and_sum(uint8_t *dst, const uint8_t *src, size_t length_bytes)
{
	uint64_t acc = 0U;
	uint16_t folded;

	if ((((uintptr_t)dst | (uintptr_t)src) & 3U) != 0U) {
		memcpy(dst, src, length_bytes);
		return sum_be_words(dst, length_bytes);
	}
	for (size_t i = 0U; i < length_bytes; i += 4U) {
		const uint32_t word_pair = *(const uint32_t *)(src + i);

		*(uint32_t *)(dst + i) = word_pair;
		acc += word_pair;
	}
	/* the words summed in host order; the end around carry makes the byte order of the result the only difference */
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
		*sum = copy_and_sum(pkt + VRT_DATA_HDR_BYTES, payload, payload_bytes);
	} else {
		memcpy(pkt + VRT_DATA_HDR_BYTES, payload, payload_bytes);
	}
	vrt_put_trailer(pkt + VRT_DATA_HDR_BYTES + payload_bytes,
			vrt_trailer_word(false, vrt_over_range(payload, payload_bytes, WS_CLIP_STRIDE, pack->rate),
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
