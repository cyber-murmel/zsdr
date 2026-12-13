/* SPDX-License-Identifier: GPL-3.0-or-later */

#include <errno.h>
#include <string.h>

#include "pack.h"

void ws_pack_init(struct ws_pack *p, uint32_t stream_id)
{
	memset(p, 0, sizeof(*p));
	p->stream_id = stream_id;
}

void ws_pack_run(struct ws_pack *p, uint32_t rate, uint64_t index, bool continuation)
{
	p->rate = rate;
	vrt_clock_seek(&p->clk, rate, index);
	p->clk_valid = true;
	if (continuation) {
		p->loss = true;
	}
}

void ws_pack_loss(struct ws_pack *p)
{
	p->loss = true;
}

int ws_pack_add(struct ws_pack *p, uint8_t *msg, size_t *len, const uint8_t *payload, size_t bytes,
		uint64_t index)
{
	const unsigned int bps = vrt_bytes_per_sample(p->rate);
	uint8_t *pkt = msg + *len;

	if (bytes == 0U || bytes % 4U != 0U || bytes > WS_PKT_PAYLOAD || p->rate == 0U) {
		return -EINVAL;
	}
	if (*len + VRT_DATA_HDR_BYTES + bytes + VRT_TRAILER_BYTES > WS_MSG_BYTES) {
		return -ENOSPC;
	}

	if (!p->clk_valid || p->clk.index != index) {
		/* a gap (or the first packet): the time is the sample index's, and samples are missing */
		if (p->clk_valid) {
			p->loss = true;
		}
		vrt_clock_seek(&p->clk, p->rate, index);
		p->clk_valid = true;
	}

	memcpy(pkt + VRT_DATA_HDR_BYTES, payload, bytes);
	vrt_put_trailer(pkt + VRT_DATA_HDR_BYTES + bytes,
			vrt_trailer_word(false, vrt_over_range(payload, bytes, WS_CLIP_STRIDE, p->rate), p->loss));
	vrt_data_header(pkt, p->stream_id, p->count & 0xfU, vrt_packet_words(bytes), p->clk.sec,
			vrt_clock_ps(&p->clk));
	vrt_clock_advance(&p->clk, (uint32_t)(bytes / bps));
	p->count = (p->count + 1U) & 0xfU;
	p->loss = false;
	*len += VRT_DATA_HDR_BYTES + bytes + VRT_TRAILER_BYTES;

	return 0;
}

void ws_pack_mark_loss(uint8_t *msg)
{
	uint8_t *tr = msg + VRT_DATA_HDR_BYTES + WS_PKT_PAYLOAD;
	const uint32_t cur = ((uint32_t)tr[0] << 24) | ((uint32_t)tr[1] << 16) | ((uint32_t)tr[2] << 8) | tr[3];

	vrt_put_trailer(tr, cur | vrt_trailer_word(false, false, true));
}
