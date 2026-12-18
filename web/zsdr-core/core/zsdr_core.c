// SPDX-License-Identifier: GPL-3.0-or-later
#include "zsdr_core.h"

#include "rt.h"
#include "spectrum.h"
#include "vrt_in.h"

#define INPUT_CAPACITY_BYTES (128u * 1024u)

double stats_values[ZSDR_STAT_COUNT] = {[ZSDR_STAT_EPOCH] = -1, [ZSDR_STAT_ITEM_BITS] = 8};
static uint8_t input_buffer[INPUT_CAPACITY_BYTES] __attribute__((aligned(16)));

/* The counters start over; what the last context said about the radio stays, the next context repeats it. */
static void reset_counters(void)
{
	for (int i = 0; i < ZSDR_STAT_COUNT; i++) {
		int is_radio_state = i == ZSDR_STAT_EPOCH || i == ZSDR_STAT_FREQ_HZ || i == ZSDR_STAT_GAIN_DB ||
				     i == ZSDR_STAT_FAILED || i == ZSDR_STAT_ITEM_BITS;

		if (!is_radio_state) {
			stats_values[i] = 0;
		}
	}
}

int32_t zsdr_configure(uint32_t fft_size, uint32_t window, uint32_t rows_per_s, double sample_rate_hz)
{
	int error = spectrum_configure(fft_size, (enum spectrum_window)window, rows_per_s, sample_rate_hz);

	if (error) {
		return error;
	}
	reset_counters();
	vrt_in_restart_stream();
	stats_values[ZSDR_STAT_RATE_HZ] = sample_rate_hz;
	return 0;
}

uint8_t *zsdr_input_buffer(void)
{
	return input_buffer;
}

uint32_t zsdr_input_capacity_bytes(void)
{
	return INPUT_CAPACITY_BYTES;
}

uint32_t zsdr_push_vrt(const uint8_t *bytes, uint32_t length_bytes)
{
	spectrum_clear_rows();
	vrt_in_process_message(bytes, length_bytes, VRT_IN_ANALYSE);
	return spectrum_count_rows();
}

uint32_t zsdr_drop_vrt(const uint8_t *bytes, uint32_t length_bytes)
{
	spectrum_clear_rows();
	vrt_in_process_message(bytes, length_bytes, VRT_IN_DROP);
	return spectrum_count_rows();
}

void zsdr_expect_epoch(uint32_t epoch)
{
	vrt_in_expect_epoch(epoch);
}

/* A new connection has seen no context yet: the context count of the old one must not pass for its own. */
void zsdr_reset_stream(void)
{
	vrt_in_reset_stream();
	stats_values[ZSDR_STAT_CONTEXTS] = 0;
}

void zsdr_set_lsb(int32_t lsb)
{
	spectrum_set_lsb(lsb);
}

float zsdr_full_scale_counts(uint32_t item_bits, int32_t lsb)
{
	return spectrum_full_scale_counts(item_bits, lsb);
}

uint32_t zsdr_frames_per_row(void)
{
	return spectrum_frames_per_row();
}

const float *zsdr_row_max_db(uint32_t index)
{
	return spectrum_row_max_db(index);
}

const float *zsdr_row_mean_db(uint32_t index)
{
	return spectrum_row_mean_db(index);
}

const double *zsdr_stats(void)
{
	return stats_values;
}

uint32_t zsdr_stat_count(void)
{
	return ZSDR_STAT_COUNT;
}
