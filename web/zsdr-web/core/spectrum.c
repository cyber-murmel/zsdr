// SPDX-License-Identifier: GPL-3.0-or-later
#include "spectrum.h"

#include <stddef.h>

#include "fft.h"
#include "rt.h"
#include "stats.h"

#define PI_RAD 3.14159265358979323846
#define SIMD_LANES 4u
#define ROW_POOL_BYTES (1u * 1024u * 1024u)
/* 10 * log10(2): dB of one log2 step of power. */
#define DB_PER_OCTAVE 3.0102999566398120f
/* Power floor, -120 dB below full scale: keeps log2 finite on an exactly silent bin. */
#define POWER_FLOOR 1e-12f
#define INT8_FULL_SCALE 128.0f

struct spectrum {
	struct fft_plan plan;
	uint32_t fft_size;
	uint32_t rows_per_s;
	uint32_t frames_per_row;
	double sample_rate_hz;
	float *window;               /* includes the 1/128 of the int8 full scale */
	float scale_power;           /* 1 / (sum of window)^2, so a full scale tone reads 0 dB */
	float *re;
	float *im;
	float *max_power;            /* in FFT output order, over the frames of the row */
	float *sum_power;
	uint16_t *position_of_shifted; /* FFT output position of each fftshifted display bin */
	uint32_t fill_samples;
	uint32_t frames_seen_in_row; /* analysed and dropped */
	uint32_t frames_analysed_in_row;
	uint32_t dropped_remainder_samples;
	float *row_pool;
	uint32_t row_capacity;
	uint32_t row_count;
};

static struct spectrum sp;

static double window_value(enum spectrum_window kind, uint32_t index, uint32_t size)
{
	double phase_rad = 2 * PI_RAD * (double)index / (double)size;

	switch (kind) {
	case WINDOW_HANN:
		return 0.5 - 0.5 * rt_cos_rad(phase_rad);
	case WINDOW_HAMMING:
		return 0.54 - 0.46 * rt_cos_rad(phase_rad);
	case WINDOW_BLACKMAN_HARRIS:
		return 0.35875 - 0.48829 * rt_cos_rad(phase_rad) + 0.14128 * rt_cos_rad(2 * phase_rad) -
		       0.01168 * rt_cos_rad(3 * phase_rad);
	default:
		return 1.0;
	}
}

static void fill_window(enum spectrum_window kind)
{
	double sum = 0;

	for (uint32_t i = 0; i < sp.fft_size; i++) {
		double value = window_value(kind, i, sp.fft_size);

		sum += value;
		sp.window[i] = (float)(value / INT8_FULL_SCALE);
	}
	sp.scale_power = (float)(1.0 / (sum * sum));
}

static int allocate_buffers(void)
{
	uint32_t n = sp.fft_size;

	sp.window = rt_alloc_bytes(n * sizeof(float));
	sp.re = rt_alloc_bytes(n * sizeof(float));
	sp.im = rt_alloc_bytes(n * sizeof(float));
	sp.max_power = rt_alloc_bytes(n * sizeof(float));
	sp.sum_power = rt_alloc_bytes(n * sizeof(float));
	sp.position_of_shifted = rt_alloc_bytes(n * sizeof(uint16_t));
	sp.row_pool = rt_alloc_bytes(ROW_POOL_BYTES);
	if (!sp.window || !sp.re || !sp.im || !sp.max_power || !sp.sum_power || !sp.position_of_shifted ||
	    !sp.row_pool) {
		return RT_ERR_NO_MEMORY;
	}
	sp.row_capacity = ROW_POOL_BYTES / (2 * n * sizeof(float));
	return 0;
}

/* Display bin s shows frequency (s - n/2) * rate / n, which is FFT bin (s + n/2) mod n. */
static void fill_shift_table(void)
{
	uint32_t n = sp.fft_size;

	for (uint32_t position = 0; position < n; position++) {
		uint32_t shifted = (sp.plan.bin_of_position[position] + n / 2) & (n - 1);

		sp.position_of_shifted[shifted] = (uint16_t)position;
	}
}

static void restart_row(void)
{
	sp.frames_seen_in_row = 0;
	sp.frames_analysed_in_row = 0;
}

static void update_frames_per_row(void)
{
	double frames = sp.sample_rate_hz / (double)sp.rows_per_s / (double)sp.fft_size;

	sp.frames_per_row = frames < 1.0 ? 1u : (uint32_t)(frames + 0.5);
}

int spectrum_configure(uint32_t fft_size, enum spectrum_window window, uint32_t rows_per_s, double sample_rate_hz)
{
	int error;

	if (rows_per_s == 0 || sample_rate_hz <= 0 || window >= WINDOW_COUNT) {
		return RT_ERR_INVALID;
	}
	rt_reset_arena();
	sp = (struct spectrum){0};
	error = fft_init_plan(&sp.plan, fft_size);
	if (error) {
		return error;
	}
	sp.fft_size = fft_size;
	sp.rows_per_s = rows_per_s;
	sp.sample_rate_hz = sample_rate_hz;
	error = allocate_buffers();
	if (error) {
		return error;
	}
	fill_window(window);
	fill_shift_table();
	update_frames_per_row();
	return 0;
}

void spectrum_set_sample_rate(double sample_rate_hz)
{
	if (sample_rate_hz <= 0 || sp.fft_size == 0) {
		return;
	}
	sp.sample_rate_hz = sample_rate_hz;
	update_frames_per_row();
	restart_row();
}

void spectrum_discard_partial(void)
{
	sp.fill_samples = 0;
	sp.dropped_remainder_samples = 0;
	restart_row();
}

uint32_t spectrum_frames_per_row(void)
{
	return sp.frames_per_row;
}

static inline f32x4 max_f32x4(f32x4 a, f32x4 b)
{
	i32x4 a_larger = (i32x4)(a > b);

	return (f32x4)((a_larger & (i32x4)a) | (~a_larger & (i32x4)b));
}

static void accumulate_frame_power(void)
{
	int first_frame = sp.frames_analysed_in_row == 0;

	for (uint32_t i = 0; i < sp.fft_size; i += SIMD_LANES) {
		f32x4 re = *(f32x4 *)&sp.re[i];
		f32x4 im = *(f32x4 *)&sp.im[i];
		f32x4 power = re * re + im * im;

		if (first_frame) {
			*(f32x4 *)&sp.max_power[i] = power;
			*(f32x4 *)&sp.sum_power[i] = power;
			continue;
		}
		*(f32x4 *)&sp.max_power[i] = max_f32x4(*(f32x4 *)&sp.max_power[i], power);
		*(f32x4 *)&sp.sum_power[i] += power;
	}
}

/* dB of the power of four display bins, gathered from the FFT output order. */
static f32x4 convert_bins_to_db(const float *power, uint32_t first_bin, float divisor)
{
	f32x4 gathered = {power[sp.position_of_shifted[first_bin]], power[sp.position_of_shifted[first_bin + 1]],
			  power[sp.position_of_shifted[first_bin + 2]], power[sp.position_of_shifted[first_bin + 3]]};
	f32x4 scale = {sp.scale_power / divisor, sp.scale_power / divisor, sp.scale_power / divisor,
		       sp.scale_power / divisor};
	f32x4 floor = {POWER_FLOOR, POWER_FLOOR, POWER_FLOOR, POWER_FLOOR};
	f32x4 db_per_octave = {DB_PER_OCTAVE, DB_PER_OCTAVE, DB_PER_OCTAVE, DB_PER_OCTAVE};

	return db_per_octave * rt_log2_f32x4(gathered * scale + floor);
}

static void write_row_trace(const float *power, float divisor, float *trace_db)
{
	for (uint32_t bin = 0; bin < sp.fft_size; bin += SIMD_LANES) {
		*(f32x4 *)&trace_db[bin] = convert_bins_to_db(power, bin, divisor);
	}
}

static void publish_row(void)
{
	if (sp.row_count >= sp.row_capacity) {
		stats_add(ZSDR_STAT_ROWS_LOST, 1);
		return;
	}
	float *max_db = &sp.row_pool[(size_t)sp.row_count * 2 * sp.fft_size];
	float *mean_db = max_db + sp.fft_size;

	write_row_trace(sp.max_power, 1.0f, max_db);
	write_row_trace(sp.sum_power, (float)sp.frames_analysed_in_row, mean_db);
	sp.row_count++;
	stats_add(ZSDR_STAT_ROWS, 1);
}

/* A row ends after frames_per_row frames, analysed or dropped, so its length in time stays fixed. */
static void finish_rows_when_full(void)
{
	while (sp.frames_seen_in_row >= sp.frames_per_row) {
		if (sp.frames_analysed_in_row > 0) {
			publish_row();
		}
		sp.frames_seen_in_row -= sp.frames_per_row;
		sp.frames_analysed_in_row = 0;
	}
}

static void run_frame(void)
{
	fft_run_plan(&sp.plan, sp.re, sp.im);
	accumulate_frame_power();
	sp.frames_analysed_in_row++;
	sp.frames_seen_in_row++;
	sp.fill_samples = 0;
	stats_add(ZSDR_STAT_FRAMES_ANALYSED, 1);
	finish_rows_when_full();
}

static void load_samples(const int8_t *iq, uint32_t sample_count)
{
	float *re = &sp.re[sp.fill_samples];
	float *im = &sp.im[sp.fill_samples];
	const float *window = &sp.window[sp.fill_samples];

	for (uint32_t i = 0; i < sample_count; i++) {
		re[i] = (float)iq[2 * i] * window[i];
		im[i] = (float)iq[2 * i + 1] * window[i];
	}
	sp.fill_samples += sample_count;
}

void spectrum_analyse_samples(const int8_t *iq, uint32_t sample_count)
{
	while (sample_count > 0) {
		uint32_t room_samples = sp.fft_size - sp.fill_samples;
		uint32_t take_samples = sample_count < room_samples ? sample_count : room_samples;

		load_samples(iq, take_samples);
		iq += 2 * take_samples;
		sample_count -= take_samples;
		if (sp.fill_samples == sp.fft_size) {
			run_frame();
		}
	}
}

void spectrum_drop_samples(uint32_t sample_count)
{
	uint32_t pending_samples = sp.dropped_remainder_samples + sp.fill_samples + sample_count;
	uint32_t frames = pending_samples / sp.fft_size;

	sp.fill_samples = 0;
	sp.dropped_remainder_samples = pending_samples % sp.fft_size;
	sp.frames_seen_in_row += frames;
	stats_add(ZSDR_STAT_FRAMES_DROPPED, frames);
	finish_rows_when_full();
}

void spectrum_clear_rows(void)
{
	sp.row_count = 0;
}

uint32_t spectrum_count_rows(void)
{
	return sp.row_count;
}

const float *spectrum_row_max_db(uint32_t index)
{
	return index < sp.row_count ? &sp.row_pool[(size_t)index * 2 * sp.fft_size] : NULL;
}

const float *spectrum_row_mean_db(uint32_t index)
{
	return index < sp.row_count ? &sp.row_pool[((size_t)index * 2 + 1) * sp.fft_size] : NULL;
}
