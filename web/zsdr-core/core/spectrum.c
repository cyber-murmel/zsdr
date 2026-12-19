// SPDX-License-Identifier: GPL-3.0-or-later
#include "spectrum.h"

#include <stddef.h>

#include "fft.h"
#include "rt.h"
#include "stats.h"

#define ROW_POOL_BYTES (1u * 1024u * 1024u)
/* 10 * log10(2): dB of one log2 step of power. */
#define DB_PER_OCTAVE 3.0102999566398120f
/* Power floor, -120 dB below full scale: keeps log2 finite on an exactly silent bin. */
#define POWER_FLOOR 1e-12f
#define FULL_SCALE_8BIT 128.0f
#define FULL_SCALE_4BIT_NO_LSB 8.0f
#define NIBBLE_SHIFT 4
/* The 8+8 data are bits [9:2] of the receiver's 10 bit values, the 4+4 data bits [lsb+3:lsb]. */
#define ITEM_BITS_8 8u
#define ITEM_BITS_4 4u
#define LSB_8BIT_WINDOW 2
#define LSB_MIN 2
#define LSB_MAX 6

struct spectrum {
	struct fft_plan plan;
	uint32_t fft_size;
	uint32_t rows_per_s;
	uint32_t frames_per_row;
	double sample_rate_hz;
	float *window;
	float scale_power;           /* 1 / ((sum of window) * full scale)^2, so a full scale tone reads 0 dB */
	double window_sum;
	uint32_t item_bits;          /* 8: int8 I,Q pairs; 4: one byte of two signed nibbles, I high */
	int lsb;                     /* 0: not told */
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

static struct spectrum state;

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

float spectrum_full_scale_counts(uint32_t item_bits, int lsb)
{
	if (item_bits == ITEM_BITS_8) {
		return FULL_SCALE_8BIT;
	}
	if (lsb < LSB_MIN || lsb > LSB_MAX) {
		return FULL_SCALE_4BIT_NO_LSB;
	}
	/* A 4 bit count at lsb is 2^(lsb - 2) counts of the 8+8 data, whose full scale is 128. */
	return FULL_SCALE_8BIT / (float)(1 << (lsb - LSB_8BIT_WINDOW));
}

static void update_scale(void)
{
	float full_scale = spectrum_full_scale_counts(state.item_bits, state.lsb);
	double amplitude = state.window_sum * (double)full_scale;

	state.scale_power = (float)(1.0 / (amplitude * amplitude));
}

static void fill_window(enum spectrum_window kind)
{
	double sum = 0;

	for (uint32_t i = 0; i < state.fft_size; i++) {
		double value = window_value(kind, i, state.fft_size);

		sum += value;
		state.window[i] = (float)value;
	}
	state.window_sum = sum;
	update_scale();
}

static int allocate_buffers(void)
{
	uint32_t fft_size = state.fft_size;

	state.window = rt_alloc_bytes(fft_size * sizeof(float));
	state.re = rt_alloc_bytes(fft_size * sizeof(float));
	state.im = rt_alloc_bytes(fft_size * sizeof(float));
	state.max_power = rt_alloc_bytes(fft_size * sizeof(float));
	state.sum_power = rt_alloc_bytes(fft_size * sizeof(float));
	state.position_of_shifted = rt_alloc_bytes(fft_size * sizeof(uint16_t));
	state.row_pool = rt_alloc_bytes(ROW_POOL_BYTES);
	if (!state.window || !state.re || !state.im || !state.max_power || !state.sum_power || !state.position_of_shifted ||
	    !state.row_pool) {
		return RT_ERR_NO_MEMORY;
	}
	state.row_capacity = ROW_POOL_BYTES / (2 * fft_size * sizeof(float));
	return 0;
}

/* Display bin s shows frequency (s - n/2) * rate / n, which is FFT bin (s + n/2) mod n. */
static void fill_shift_table(void)
{
	uint32_t fft_size = state.fft_size;

	for (uint32_t position = 0; position < fft_size; position++) {
		uint32_t shifted = (state.plan.bin_of_position[position] + fft_size / 2) & (fft_size - 1);

		state.position_of_shifted[shifted] = (uint16_t)position;
	}
}

static void restart_row(void)
{
	state.frames_seen_in_row = 0;
	state.frames_analysed_in_row = 0;
}

static void update_frames_per_row(void)
{
	double frames = state.sample_rate_hz / (double)state.rows_per_s / (double)state.fft_size;

	state.frames_per_row = frames < 1.0 ? 1u : (uint32_t)(frames + 0.5);
}

/* The sample format outlives a reconfiguration: the board's stream goes on in it. */
static int build_state(uint32_t fft_size, enum spectrum_window window, uint32_t rows_per_s, double sample_rate_hz)
{
	uint32_t item_bits = state.item_bits ? state.item_bits : ITEM_BITS_8;
	int lsb = state.lsb;

	int error;

	rt_reset_arena();
	state = (struct spectrum){0};
	error = fft_init_plan(&state.plan, fft_size);
	if (error) {
		return error;
	}
	state.fft_size = fft_size;
	state.rows_per_s = rows_per_s;
	state.sample_rate_hz = sample_rate_hz;
	state.item_bits = item_bits;
	state.lsb = lsb;
	error = allocate_buffers();
	if (error) {
		return error;
	}
	fill_window(window);
	fill_shift_table();
	update_frames_per_row();
	return 0;
}

/* A refused request leaves the running configuration alone. Only an allocation failure, which the checked
 * sizes cannot cause, leaves the analyser unconfigured, and then every call below does nothing. */
int spectrum_configure(uint32_t fft_size, enum spectrum_window window, uint32_t rows_per_s, double sample_rate_hz)
{
	int error = fft_check_size(fft_size);

	if (error) {
		return error;
	}
	if (rows_per_s == 0 || sample_rate_hz <= 0 || window >= WINDOW_COUNT) {
		return RT_ERR_INVALID;
	}
	error = build_state(fft_size, window, rows_per_s, sample_rate_hz);
	if (error) {
		state = (struct spectrum){0};
	}
	return error;
}

int spectrum_is_configured(void)
{
	return state.fft_size != 0;
}

uint32_t spectrum_frames_per_row(void)
{
	return state.frames_per_row;
}

static inline f32x4 max_f32x4(f32x4 a, f32x4 b)
{
	i32x4 a_larger = (i32x4)(a > b);

	return (f32x4)((a_larger & (i32x4)a) | (~a_larger & (i32x4)b));
}

static void accumulate_frame_power(void)
{
	int first_frame = state.frames_analysed_in_row == 0;

	for (uint32_t i = 0; i < state.fft_size; i += SIMD_LANES) {
		f32x4 re = *(f32x4 *)&state.re[i];
		f32x4 im = *(f32x4 *)&state.im[i];
		f32x4 power = re * re + im * im;

		if (first_frame) {
			*(f32x4 *)&state.max_power[i] = power;
			*(f32x4 *)&state.sum_power[i] = power;
			continue;
		}
		*(f32x4 *)&state.max_power[i] = max_f32x4(*(f32x4 *)&state.max_power[i], power);
		*(f32x4 *)&state.sum_power[i] += power;
	}
}

/* dB of the power of four display bins, gathered from the FFT output order. */
static f32x4 convert_bins_to_db(const float *power, uint32_t first_bin, float divisor)
{
	f32x4 gathered = {power[state.position_of_shifted[first_bin]], power[state.position_of_shifted[first_bin + 1]],
			  power[state.position_of_shifted[first_bin + 2]], power[state.position_of_shifted[first_bin + 3]]};
	f32x4 scale = {state.scale_power / divisor, state.scale_power / divisor, state.scale_power / divisor,
		       state.scale_power / divisor};
	f32x4 floor = {POWER_FLOOR, POWER_FLOOR, POWER_FLOOR, POWER_FLOOR};
	f32x4 db_per_octave = {DB_PER_OCTAVE, DB_PER_OCTAVE, DB_PER_OCTAVE, DB_PER_OCTAVE};

	return db_per_octave * rt_log2_f32x4(gathered * scale + floor);
}

static void write_row_trace(const float *power, float divisor, float *trace_db)
{
	for (uint32_t bin = 0; bin < state.fft_size; bin += SIMD_LANES) {
		*(f32x4 *)&trace_db[bin] = convert_bins_to_db(power, bin, divisor);
	}
}

static void publish_row(void)
{
	if (state.row_count >= state.row_capacity) {
		stats_add(ZSDR_STAT_ROWS_LOST, 1);
		return;
	}
	float *max_db = &state.row_pool[(size_t)state.row_count * 2 * state.fft_size];
	float *mean_db = max_db + state.fft_size;

	write_row_trace(state.max_power, 1.0f, max_db);
	write_row_trace(state.sum_power, (float)state.frames_analysed_in_row, mean_db);
	state.row_count++;
	stats_add(ZSDR_STAT_ROWS, 1);
}

/* A row ends after frames_per_row frames, analysed or dropped, so its length in time stays fixed. */
static void finish_rows_when_full(void)
{
	while (state.frames_seen_in_row >= state.frames_per_row) {
		if (state.frames_analysed_in_row > 0) {
			publish_row();
		}
		state.frames_seen_in_row -= state.frames_per_row;
		state.frames_analysed_in_row = 0;
	}
}

/* A row ends because the settings changed: show what it has instead of losing it. */
static void publish_partial_row(void)
{
	if (state.frames_analysed_in_row > 0) {
		publish_row();
	}
	restart_row();
}

void spectrum_set_sample_rate(double sample_rate_hz)
{
	if (sample_rate_hz <= 0 || state.fft_size == 0) {
		return;
	}
	publish_partial_row();
	state.sample_rate_hz = sample_rate_hz;
	update_frames_per_row();
}

void spectrum_discard_partial(void)
{
	if (state.fft_size == 0) {
		return;
	}
	publish_partial_row();
	stats_add(ZSDR_STAT_SAMPLES_DISCARDED, state.fill_samples + state.dropped_remainder_samples);
	state.fill_samples = 0;
	state.dropped_remainder_samples = 0;
}

/* Unlike spectrum_discard_partial this keeps the row going: a gap is not a change of settings. The dropped remainder
 * goes too, it is the same open frame seen by the drop mode (spectrum_drop_samples). */
void spectrum_break_frame(void)
{
	uint32_t open_samples = state.fill_samples + state.dropped_remainder_samples;

	if (state.fft_size == 0 || open_samples == 0) {
		return;
	}
	stats_add(ZSDR_STAT_SAMPLES_DISCARDED, open_samples);
	stats_add(ZSDR_STAT_FRAME_BREAKS, 1);
	state.fill_samples = 0;
	state.dropped_remainder_samples = 0;
}

static void run_frame(void)
{
	fft_run_plan(&state.plan, state.re, state.im);
	accumulate_frame_power();
	state.frames_analysed_in_row++;
	state.frames_seen_in_row++;
	state.fill_samples = 0;
	stats_add(ZSDR_STAT_FRAMES_ANALYSED, 1);
	finish_rows_when_full();
}

static void load_samples_8bit(const int8_t *iq, uint32_t sample_count)
{
	float *re = &state.re[state.fill_samples];
	float *im = &state.im[state.fill_samples];
	const float *window = &state.window[state.fill_samples];

	for (uint32_t i = 0; i < sample_count; i++) {
		re[i] = (float)iq[2 * i] * window[i];
		im[i] = (float)iq[2 * i + 1] * window[i];
	}
}

/* One byte a sample: I in the high nibble, Q in the low one, two's complement. The arithmetic shifts sign extend. */
static void load_samples_4bit(const int8_t *bytes, uint32_t sample_count)
{
	float *re = &state.re[state.fill_samples];
	float *im = &state.im[state.fill_samples];
	const float *window = &state.window[state.fill_samples];

	for (uint32_t i = 0; i < sample_count; i++) {
		int8_t byte = bytes[i];

		re[i] = (float)(byte >> NIBBLE_SHIFT) * window[i];
		im[i] = (float)((int8_t)(byte << NIBBLE_SHIFT) >> NIBBLE_SHIFT) * window[i];
	}
}

static void load_samples(const int8_t *iq, uint32_t sample_count)
{
	if (state.item_bits == ITEM_BITS_4) {
		load_samples_4bit(iq, sample_count);
	} else {
		load_samples_8bit(iq, sample_count);
	}
	state.fill_samples += sample_count;
}

static uint32_t bytes_per_sample(void)
{
	return state.item_bits == ITEM_BITS_4 ? 1u : 2u;
}

/* A new format or window changes the scale of every power already in the row: the row in progress ends first. */
static void change_scale(uint32_t item_bits, int lsb)
{
	if (state.fft_size == 0 || (item_bits == state.item_bits && lsb == state.lsb)) {
		return;
	}
	spectrum_discard_partial();
	state.item_bits = item_bits;
	state.lsb = lsb;
	update_scale();
}

void spectrum_set_item_bits(uint32_t item_bits)
{
	if (item_bits == ITEM_BITS_8 || item_bits == ITEM_BITS_4) {
		change_scale(item_bits, state.lsb);
	}
}

void spectrum_set_lsb(int lsb)
{
	change_scale(state.item_bits, lsb);
}

/* A drop that ended inside a frame: the next samples complete that frame as dropped, so the frame grid
 * stays aligned with the stream. */
static uint32_t finish_dropped_frame(uint32_t sample_count)
{
	uint32_t missing_samples = state.fft_size - state.dropped_remainder_samples;
	uint32_t skipped_samples = sample_count < missing_samples ? sample_count : missing_samples;

	spectrum_drop_samples(skipped_samples);
	return skipped_samples;
}

void spectrum_analyse_samples(const int8_t *iq, uint32_t sample_count)
{
	if (state.fft_size == 0) {
		return;
	}
	if (state.dropped_remainder_samples > 0) {
		uint32_t skipped_samples = finish_dropped_frame(sample_count);

		iq += bytes_per_sample() * skipped_samples;
		sample_count -= skipped_samples;
	}
	while (sample_count > 0) {
		uint32_t room_samples = state.fft_size - state.fill_samples;
		uint32_t take_samples = sample_count < room_samples ? sample_count : room_samples;

		load_samples(iq, take_samples);
		iq += bytes_per_sample() * take_samples;
		sample_count -= take_samples;
		if (state.fill_samples == state.fft_size) {
			run_frame();
		}
	}
}

void spectrum_drop_samples(uint32_t sample_count)
{
	if (state.fft_size == 0) {
		return;
	}
	uint32_t pending_samples = state.dropped_remainder_samples + state.fill_samples + sample_count;
	uint32_t frames = pending_samples / state.fft_size;

	state.fill_samples = 0;
	state.dropped_remainder_samples = pending_samples % state.fft_size;
	state.frames_seen_in_row += frames;
	stats_add(ZSDR_STAT_FRAMES_DROPPED, frames);
	finish_rows_when_full();
}

void spectrum_clear_rows(void)
{
	state.row_count = 0;
}

uint32_t spectrum_count_rows(void)
{
	return state.row_count;
}

const float *spectrum_row_max_db(uint32_t index)
{
	return index < state.row_count ? &state.row_pool[(size_t)index * 2 * state.fft_size] : NULL;
}

const float *spectrum_row_mean_db(uint32_t index)
{
	return index < state.row_count ? &state.row_pool[((size_t)index * 2 + 1) * state.fft_size] : NULL;
}
