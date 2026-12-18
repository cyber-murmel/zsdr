// SPDX-License-Identifier: GPL-3.0-or-later
#include "vrt_in.h"

#include <stddef.h>

#include "rt.h"
#include "spectrum.h"
#include "stats.h"
#include "vrt/vrt_error_code.h"
#include "vrt/vrt_init.h"
#include "vrt/vrt_read.h"
#include "vrt/vrt_types.h"
#include "vrt/vrt_util.h"
#include "vrt/vrt_words.h"

/* Header, stream id, class id, two timestamps: the words in front of the payload of any data packet. */
#define PREFIX_WORDS 8
/* Context packets of the board are about 17 words. */
#define CONTEXT_WORDS_MAX 64
#define NO_EPOCH (-1)
#define COUNTER_MASK 15
/* The payload format word's item size field is the bits of an item less one. */
#define ITEM_SIZE_8BIT 7
#define ITEM_SIZE_4BIT 3
#define ITEM_BITS_DEFAULT 8
#define ITEM_BITS_UNSUPPORTED 0
#define BITS_PER_BYTE 8
#define ITEMS_PER_SAMPLE 2
#define PS_PER_S 1e12

struct stream_state {
	int last_count;       /* data packet counter, -1 before the first packet */
	int expected_epoch;   /* NO_EPOCH when not waiting */
	int current_epoch;
	/* The first data packet after a change of settings follows the board's dropping of old buffers, which it
	 * flags as loss and as a counter jump. That is not loss of the new stream. */
	int resync_pending;
	double sample_rate_hz;
	/* Bits of an I or Q item from the last context's payload format: 8, 4, or ITEM_BITS_UNSUPPORTED. 8 before any
	 * context: the board's format at every rate but 80 MS/s. */
	uint32_t item_bits;
};

static struct stream_state stream = {.last_count = -1, .expected_epoch = NO_EPOCH, .current_epoch = NO_EPOCH,
				     .item_bits = ITEM_BITS_DEFAULT};

static uint32_t read_big_endian_word(const uint8_t *bytes)
{
	return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) | ((uint32_t)bytes[2] << 8) | bytes[3];
}

/* libvrt reads host order words; the payload must stay bytes, so only the words it reads are copied. */
static void copy_words_to_host_order(const uint8_t *bytes, uint32_t words, uint32_t *out)
{
	for (uint32_t i = 0; i < words; i++) {
		out[i] = read_big_endian_word(bytes + 4 * i);
	}
}

static void count_packet_gap(unsigned int count)
{
	if (stream.last_count >= 0) {
		stats_add(ZSDR_STAT_GAPS, (count - (unsigned int)stream.last_count - 1) & COUNTER_MASK);
	}
	stream.last_count = (int)count;
}

static double read_stream_time_s(const struct vrt_fields *fields)
{
	return (double)fields->integer_seconds_timestamp + (double)fields->fractional_seconds_timestamp / PS_PER_S;
}

static int read_trailer_loss(const uint8_t *packet, uint32_t packet_words)
{
	uint32_t word;
	struct vrt_trailer trailer;

	copy_words_to_host_order(packet + 4 * (packet_words - 1), 1, &word);
	if (vrt_read_trailer(&word, 1, &trailer) < 0) {
		return 0;
	}
	return trailer.has.sample_loss && trailer.sample_loss;
}

static uint32_t bytes_per_sample(void)
{
	return stream.item_bits * ITEMS_PER_SAMPLE / BITS_PER_BYTE;
}

static void route_samples(const uint8_t *payload, uint32_t sample_count, enum vrt_in_mode mode)
{
	if (stream.expected_epoch != NO_EPOCH) {
		stats_add(ZSDR_STAT_SAMPLES_GATED, sample_count);
		return;
	}
	if (!spectrum_is_configured()) {
		return;
	}
	stats_add(ZSDR_STAT_SAMPLES, sample_count);
	if (mode == VRT_IN_DROP) {
		spectrum_drop_samples(sample_count);
		return;
	}
	spectrum_analyse_samples((const int8_t *)payload, sample_count);
}

/* Counts the packet, judges its counter and loss bit, and takes its time stamp for the stream clock. */
static void account_packet(const struct vrt_header *header, const struct vrt_fields *fields, const uint8_t *packet,
			   uint32_t packet_words)
{
	stats_add(ZSDR_STAT_PACKETS, 1);
	/* Old epoch data (gated) and the first packet of a new epoch say nothing about the new stream's health. */
	int is_judged = stream.expected_epoch == NO_EPOCH && !stream.resync_pending;

	if (is_judged) {
		count_packet_gap(header->packet_count);
	} else {
		stream.last_count = (int)header->packet_count;
	}
	if (is_judged && header->has.trailer && read_trailer_loss(packet, packet_words)) {
		stats_add(ZSDR_STAT_LOSS, 1);
	}
	if (stream.expected_epoch == NO_EPOCH) {
		stream.resync_pending = 0;
		stats_set(ZSDR_STAT_STREAM_TIME_S, read_stream_time_s(fields));
	}
}

/* Returns 0, or a negative libvrt error when the packet does not parse. */
static int handle_data_packet(const uint8_t *packet, uint32_t packet_words, enum vrt_in_mode mode)
{
	uint32_t prefix[PREFIX_WORDS];
	uint32_t prefix_words = packet_words < PREFIX_WORDS ? packet_words : PREFIX_WORDS;
	struct vrt_header header;
	struct vrt_fields fields;

	copy_words_to_host_order(packet, prefix_words, prefix);
	int32_t header_words = vrt_read_header(prefix, (int32_t)prefix_words, &header, true);

	if (header_words < 0) {
		return header_words;
	}
	int32_t field_words = vrt_read_fields(&header, prefix + header_words, (int32_t)prefix_words - header_words,
					      &fields, true);
	if (field_words < 0) {
		return field_words;
	}
	int32_t trailer_words = header.has.trailer ? 1 : 0;
	int32_t body_words = (int32_t)packet_words - header_words - field_words - trailer_words;

	if (body_words < 0) {
		return VRT_ERR_MISMATCH_PACKET_SIZE;
	}
	account_packet(&header, &fields, packet, packet_words);
	if (stream.item_bits == ITEM_BITS_UNSUPPORTED) {
		stats_add(ZSDR_STAT_FORMAT_ERRORS, 1);
		return 0;
	}
	route_samples(packet + 4 * (header_words + field_words), (uint32_t)body_words * 4 / bytes_per_sample(), mode);
	return 0;
}

static void apply_epoch(const struct vrt_if_context *context)
{
	int epoch = context->state_and_event_indicators.user_defined;
	int failed = context->has.state_and_event_indicators &&
		     context->state_and_event_indicators.has.valid_data &&
		     !context->state_and_event_indicators.valid_data;

	stats_set(ZSDR_STAT_FAILED, failed);
	if (epoch != stream.current_epoch) {
		/* Samples before and after a change of the settings do not belong in one frame or row. */
		spectrum_discard_partial();
		stream.resync_pending = 1;
	}
	stream.current_epoch = epoch;
	stats_set(ZSDR_STAT_EPOCH, epoch);
	if (failed || epoch == stream.expected_epoch) {
		stream.expected_epoch = NO_EPOCH;
	}
}

static uint32_t read_item_bits(const struct vrt_data_packet_payload_format *format)
{
	int is_readable = format->real_or_complex == VRT_ROC_COMPLEX_CARTESIAN &&
			  format->data_item_format == VRT_DIF_SIGNED_FIXED_POINT &&
			  format->item_packing_field_size == format->data_item_size;

	if (is_readable && format->data_item_size == ITEM_SIZE_8BIT) {
		return 8;
	}
	if (is_readable && format->data_item_size == ITEM_SIZE_4BIT) {
		return 4;
	}
	return ITEM_BITS_UNSUPPORTED;
}

/* A change of format ends the row in progress inside the spectrum (its levels change scale). */
static void set_item_bits(uint32_t item_bits)
{
	if (item_bits == ITEM_BITS_UNSUPPORTED) {
		stats_add(ZSDR_STAT_FORMAT_ERRORS, 1);
	} else {
		spectrum_set_item_bits(item_bits);
	}
	stream.item_bits = item_bits;
	stats_set(ZSDR_STAT_ITEM_BITS, item_bits);
}

static void apply_context(const struct vrt_if_context *context)
{
	stats_add(ZSDR_STAT_CONTEXTS, 1);
	if (context->has.sample_rate && context->sample_rate != stream.sample_rate_hz) {
		stream.sample_rate_hz = context->sample_rate;
		stats_set(ZSDR_STAT_RATE_HZ, context->sample_rate);
		spectrum_set_sample_rate(context->sample_rate);
	}
	if (context->has.rf_reference_frequency) {
		stats_set(ZSDR_STAT_FREQ_HZ, context->rf_reference_frequency);
	}
	if (context->has.gain) {
		stats_set(ZSDR_STAT_GAIN_DB, context->gain.stage1);
	}
	if (context->has.data_packet_payload_format) {
		set_item_bits(read_item_bits(&context->data_packet_payload_format));
	}
	if (context->has.state_and_event_indicators) {
		apply_epoch(context);
	}
}

static int handle_context_packet(const uint8_t *packet, uint32_t packet_words)
{
	uint32_t words[CONTEXT_WORDS_MAX];
	struct vrt_header header;
	struct vrt_fields fields;
	struct vrt_if_context context;

	if (packet_words > CONTEXT_WORDS_MAX) {
		return VRT_ERR_BUFFER_SIZE;
	}
	copy_words_to_host_order(packet, packet_words, words);
	int32_t offset = vrt_read_header(words, (int32_t)packet_words, &header, true);

	if (offset < 0) {
		return offset;
	}
	int32_t field_words = vrt_read_fields(&header, words + offset, (int32_t)packet_words - offset, &fields, true);

	if (field_words < 0) {
		return field_words;
	}
	offset += field_words;
	vrt_init_if_context(&context);
	int32_t context_words = vrt_read_if_context(words + offset, (int32_t)packet_words - offset, &context, true);

	if (context_words < 0) {
		return context_words;
	}
	apply_context(&context);
	return 0;
}

static int handle_packet(const uint8_t *packet, uint32_t packet_words, enum vrt_in_mode mode)
{
	unsigned int type = packet[0] >> 4;

	if (type == VRT_PT_IF_DATA_WITH_STREAM_ID || type == VRT_PT_IF_DATA_WITHOUT_STREAM_ID) {
		return handle_data_packet(packet, packet_words, mode);
	}
	if (type == VRT_PT_IF_CONTEXT) {
		return handle_context_packet(packet, packet_words);
	}
	return 0;
}

void vrt_in_process_message(const uint8_t *bytes, uint32_t length_bytes, enum vrt_in_mode mode)
{
	uint32_t position_bytes = 0;

	stats_add(ZSDR_STAT_BYTES, length_bytes);
	while (position_bytes + 4 <= length_bytes) {
		uint32_t packet_words = read_big_endian_word(bytes + position_bytes) & 0xffffu;
		uint32_t packet_bytes = 4 * packet_words;

		if (packet_words < 1 || position_bytes + packet_bytes > length_bytes ||
		    handle_packet(bytes + position_bytes, packet_words, mode) < 0) {
			stats_add(ZSDR_STAT_PARSE_ERRORS, 1);
			return;
		}
		position_bytes += packet_bytes;
	}
	if (position_bytes < length_bytes) {
		stats_add(ZSDR_STAT_PARSE_ERRORS, 1);
	}
}

void vrt_in_expect_epoch(uint32_t epoch)
{
	stream.expected_epoch = (int)epoch;
}

void vrt_in_restart_stream(void)
{
	stream.last_count = -1;
	stream.current_epoch = NO_EPOCH;
	stream.resync_pending = 0;
	stream.sample_rate_hz = 0;
	spectrum_discard_partial();
}

void vrt_in_reset_stream(void)
{
	vrt_in_restart_stream();
	set_item_bits(ITEM_BITS_DEFAULT);
	stream.expected_epoch = NO_EPOCH;
}
