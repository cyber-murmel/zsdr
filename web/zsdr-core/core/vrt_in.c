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
	/* Time stamp the next data packet must carry when no sample was lost: the last one plus its samples. */
	int has_expected_time;
	int64_t expected_seconds;
	int64_t expected_ps;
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

/* Returns the packets missing in front of this one. */
static uint32_t count_packet_gap(unsigned int count)
{
	uint32_t gap_packets = 0;

	if (stream.last_count >= 0) {
		gap_packets = (count - (unsigned int)stream.last_count - 1) & COUNTER_MASK;
		stats_add(ZSDR_STAT_GAPS, gap_packets);
	}
	stream.last_count = (int)count;
	return gap_packets;
}

static void forget_expected_time(void)
{
	stream.has_expected_time = 0;
}

/* The 4-bit packet counter misses a gap of 16 packets, and the rx worker discards whole messages, so the time stamp
 * is the second witness. */
static int is_time_jump(const struct vrt_fields *fields)
{
	int64_t seconds_delta = (int64_t)fields->integer_seconds_timestamp - stream.expected_seconds;

	if (!stream.has_expected_time || stream.sample_rate_hz <= 0) {
		return 0;
	}
	if (seconds_delta > 1 || seconds_delta < -1) {
		return 1;
	}
	/* Whole seconds and picoseconds apart, so that hours of stream time cost no precision. */
	int64_t delta_ps = seconds_delta * (int64_t)PS_PER_S + (int64_t)fields->fractional_seconds_timestamp -
			   stream.expected_ps;
	double half_sample_ps = 0.5 * PS_PER_S / stream.sample_rate_hz;

	return (double)delta_ps > half_sample_ps || (double)delta_ps < -half_sample_ps;
}

static void expect_time_after(const struct vrt_fields *fields, uint32_t sample_count)
{
	int64_t ps = (int64_t)fields->fractional_seconds_timestamp;

	if (stream.sample_rate_hz <= 0) {
		forget_expected_time();
		return;
	}
	ps += (int64_t)((double)sample_count * PS_PER_S / stream.sample_rate_hz + 0.5);
	stream.expected_seconds = (int64_t)fields->integer_seconds_timestamp + ps / (int64_t)PS_PER_S;
	stream.expected_ps = ps % (int64_t)PS_PER_S;
	stream.has_expected_time = 1;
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

/* Counts the packet, judges its counter, loss bit and time stamp, and takes its time stamp for the stream clock.
 * Returns whether samples are missing in front of this packet. */
static int account_packet(const struct vrt_header *header, const struct vrt_fields *fields, const uint8_t *packet,
			  uint32_t packet_words, uint32_t sample_count)
{
	int is_discontinuous = 0;

	stats_add(ZSDR_STAT_PACKETS, 1);
	/* Old epoch data (gated) and the first packet of a new epoch say nothing about the new stream's health. */
	int is_judged = stream.expected_epoch == NO_EPOCH && !stream.resync_pending;

	if (is_judged) {
		uint32_t gap_packets = count_packet_gap(header->packet_count);

		is_discontinuous = gap_packets > 0 || is_time_jump(fields);
	} else {
		stream.last_count = (int)header->packet_count;
	}
	if (is_judged && header->has.trailer && read_trailer_loss(packet, packet_words)) {
		stats_add(ZSDR_STAT_LOSS, 1);
		is_discontinuous = 1;
	}
	if (stream.expected_epoch == NO_EPOCH) {
		stream.resync_pending = 0;
		stats_set(ZSDR_STAT_STREAM_TIME_S, read_stream_time_s(fields));
		/* No samples: an unreadable format, where the packet's length says nothing about the time it spans. */
		if (sample_count > 0) {
			expect_time_after(fields, sample_count);
		} else {
			forget_expected_time();
		}
	} else {
		forget_expected_time();
	}
	return is_discontinuous;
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
	int is_readable = stream.item_bits != ITEM_BITS_UNSUPPORTED;
	uint32_t sample_count = is_readable ? (uint32_t)body_words * 4 / bytes_per_sample() : 0;

	if (account_packet(&header, &fields, packet, packet_words, sample_count)) {
		/* A frame over a gap would put samples of two moments into one FFT: a broadband line in the row. */
		spectrum_break_frame();
	}
	if (!is_readable) {
		stats_add(ZSDR_STAT_FORMAT_ERRORS, 1);
		return 0;
	}
	route_samples(packet + 4 * (header_words + field_words), sample_count, mode);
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
		forget_expected_time();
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
		forget_expected_time();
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
	forget_expected_time();
	spectrum_discard_partial();
}

void vrt_in_reset_stream(void)
{
	vrt_in_restart_stream();
	set_item_bits(ITEM_BITS_DEFAULT);
	stream.expected_epoch = NO_EPOCH;
}
