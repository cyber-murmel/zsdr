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

uint64_t ws_pack_sum_be(const uint8_t *data, size_t length_bytes)
{
	uint64_t sum = 0U;
	size_t i = 0U;

	for (; i + 1U < length_bytes; i += 2U) {
		sum += ((uint32_t)data[i] << 8) | data[i + 1U];
	}
	if (i < length_bytes) {
		/* an odd last byte is the high half of a word that is zero in its low half */
		sum += (uint32_t)data[i] << 8;
	}
	return sum;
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

	bool over = false;

	if (sum == NULL || !ws_pack_copy_sum_pie(pkt + VRT_DATA_HDR_BYTES, payload, payload_bytes, sum, &over)) {
		if (sum != NULL) {
			*sum = ws_pack_copy_sum(pkt + VRT_DATA_HDR_BYTES, payload, payload_bytes);
		} else {
			memcpy(pkt + VRT_DATA_HDR_BYTES, payload, payload_bytes);
		}
		over = over_range(pack->rate, pkt + VRT_DATA_HDR_BYTES, payload, payload_bytes);
	}
	/* the PIE pass flags a 0x7f or 0x80 byte of any payload: in 4+4 bit items a byte is two samples, no clip */
	over = over && bytes_per_sample == 2U;
	vrt_put_trailer(pkt + VRT_DATA_HDR_BYTES + payload_bytes, vrt_trailer_word(false, over, pack->loss));
	vrt_data_header(pkt, pack->stream_id, pack->count & 0xfU, vrt_packet_words(payload_bytes), pack->clk.sec,
			vrt_clock_ps(&pack->clk));
	if (sum != NULL) {
		*sum += ws_pack_sum_be(pkt, VRT_DATA_HDR_BYTES) +
			ws_pack_sum_be(pkt + VRT_DATA_HDR_BYTES + payload_bytes, VRT_TRAILER_BYTES);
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
