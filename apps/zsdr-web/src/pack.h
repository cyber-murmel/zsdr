/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The binary side of the WebSocket: whole VRT 49.2 data packets back to back in one message
 * (apps/vrt_49_2's packet layout, vrt_pkt.c). The packer, the copy and sum and the clip check have no state of the
 * kernel's (tested in tests/unit/zsdr_web_pack); the PIE path (CONFIG_ZSDR_WEB_PIE) is the one part that needs the
 * target: ws_pack_pie_start() and the kernel in pack_pie.S, the rest of it is pure (ws_pack_pie_fold()).
 */
#ifndef ZSDR_WEB_PACK_H_
#define ZSDR_WEB_PACK_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "vrt_pkt.h"

/* One ring node of 8+8 bit items per packet, WS_MSG_PKTS packets per message (4: 16 KB). */
#define WS_PKT_PAYLOAD 4080U
#define WS_PKT_BYTES   (VRT_DATA_HDR_BYTES + WS_PKT_PAYLOAD + VRT_TRAILER_BYTES)
#define WS_MSG_PKTS    4U
#define WS_MSG_BYTES   (WS_MSG_PKTS * WS_PKT_BYTES)

/* every this many words of a payload are looked at for the over-range flag */
#define WS_CLIP_STRIDE 4U

struct ws_pack {
	uint32_t stream_id;
	uint32_t rate;
	struct vrt_clock clk;
	bool clk_valid;
	/** the loss bit of the next packet's trailer */
	bool loss;
	/** the 4 bit packet count of the data stream */
	uint8_t count;
};

/**
 * Copy `length_bytes` (any length) from `src` to `dst` (no overlap) and return the sum of the copy as cs_sum() does:
 * big endian 16 bit words, an odd last byte as the high half of a word, not complemented. The sum of the whole words is
 * folded to 16 bits, so the result is equal to cs_sum() after cs_fold() only. A source or destination that is not word
 * aligned takes memcpy() and a second pass.
 */
uint64_t ws_pack_copy_sum(uint8_t *dst, const uint8_t *src, size_t length_bytes);

#define WS_PIE_OUT_WORDS 16U

/**
 * The result of the PIE kernel (8 u32 sum lanes, then the signed byte max and min of 16 lanes each) as the sum
 * ws_pack_copy_sum() returns and the over-range flag. Pure.
 */
void ws_pack_pie_fold(const uint32_t out[WS_PIE_OUT_WORDS], uint64_t *sum, bool *clipped);

/**
 * Run on the thread that will call ws_pack_copy_sum_pie() (CPU 1, the only core with PIE): enable PIE and compare the
 * kernel with the C functions on test patterns once. Until it has passed, ws_pack_copy_sum_pie() does nothing.
 */
void ws_pack_pie_start(void);

/** The radio thread could not be pinned to CPU 1: PIE stays off. */
void ws_pack_pie_refuse(void);

/** True once the self-check has passed (and not refused). */
bool ws_pack_pie_active(void);

/** Packets copied by the PIE path since boot. */
uint32_t ws_pack_pie_packets(void);

/**
 * ws_pack_copy_sum() and the over-range flag (meaningful for 8+8 bit items only; the caller ignores it for 4+4) in one pass of the PIE vector unit (16 byte aligned
 * buffers and a length up to 256 KB): false, and nothing done, where that does not apply or PIE is not active. The
 * flag covers every byte of the payload, where ws_pack_clipped() on the C path looks at every WS_CLIP_STRIDE-th word.
 */
bool ws_pack_copy_sum_pie(uint8_t *dst, const uint8_t *src, size_t length_bytes, uint64_t *sum, bool *clipped);

/**
 * vrt_clipped() of `payload` (word aligned, a multiple of 4 bytes): every `stride`th word (0 is 1) is looked at, and
 * true when one has a byte of 0x7f or 0x80.
 */
bool ws_pack_clipped(const uint8_t *payload, size_t length_bytes, unsigned int stride);

/** The sum of `data` as cs_sum() makes it: big endian 16 bit words, an odd last byte as the high half of a word. */
uint64_t ws_pack_sum_be(const uint8_t *data, size_t length_bytes);

void ws_pack_init(struct ws_pack *pack, uint32_t stream_id);

/**
 * A run of the ring starts at the sample index `index` at `rate`. The next packet carries the
 * loss bit when `continuation` (samples went missing before it), and the clock is set afresh.
 */
void ws_pack_run(struct ws_pack *pack, uint32_t rate, uint64_t index, bool continuation);

/** Samples were dropped: the loss bit of the next packet. */
void ws_pack_loss(struct ws_pack *pack);

/**
 * Append the packet of `payload` (`payload_bytes`, 8+8 bit items, the first being the sample `index`) to
 * the message `msg` of `*msg_bytes` bytes so far. A gap of the index since the last packet sets the loss bit
 * and the clock again. Returns 0, -ENOSPC when the message is full (nothing written) or -EINVAL.
 */
int ws_pack_add(struct ws_pack *pack, uint8_t *msg, size_t *msg_bytes, const uint8_t *payload,
		size_t payload_bytes, uint64_t index);

/**
 * ws_pack_add() that also returns, in `*sum`, the sum of the packet's big endian 16 bit words (the payload's part
 * folded to 16 bits, the header and trailer words added whole; not complemented) computed while the samples are copied
 * (the TCP checksum of the ring sender uses it). `sum` NULL: ws_pack_add().
 */
int ws_pack_add_sum(struct ws_pack *pack, uint8_t *msg, size_t *msg_bytes, const uint8_t *payload,
		    size_t payload_bytes, uint64_t index, uint64_t *sum);

/**
 * Messages before `msg` were dropped: set the sample loss bit in the trailer of its first packet (a packet of
 * WS_PKT_PAYLOAD bytes), keeping the other indicators. The packet count and the time stamp show the gap too.
 */
void ws_pack_mark_loss(uint8_t *msg);

#endif
