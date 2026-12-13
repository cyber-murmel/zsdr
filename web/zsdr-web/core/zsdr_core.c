// SPDX-License-Identifier: GPL-3.0-or-later
#include "zsdr_core.h"

#include "rt.h"
#include "spectrum.h"
#include "vrt_in.h"

#define INPUT_CAPACITY_BYTES (128u * 1024u)

double stats_values[ZSDR_STAT_COUNT];
static uint8_t input_buffer[INPUT_CAPACITY_BYTES] __attribute__((aligned(16)));

static void reset_stats(void)
{
	for (int i = 0; i < ZSDR_STAT_COUNT; i++) {
		stats_values[i] = 0;
	}
	stats_values[ZSDR_STAT_EPOCH] = -1;
}

int32_t zsdr_configure(uint32_t fft_size, uint32_t window, uint32_t rows_per_s, double sample_rate_hz)
{
	reset_stats();
	vrt_in_reset_stream();
	stats_values[ZSDR_STAT_RATE_HZ] = sample_rate_hz;
	return spectrum_configure(fft_size, (enum spectrum_window)window, rows_per_s, sample_rate_hz);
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

void zsdr_reset_stream(void)
{
	vrt_in_reset_stream();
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
