/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Gapless spectrum analysis: every sample goes into exactly one non-overlapping FFT frame. The frames of
 * one display row are reduced to a max and a mean trace, so a burst of one frame still lights its row. */
#ifndef ZSDR_SPECTRUM_H
#define ZSDR_SPECTRUM_H

#include <stdint.h>

enum spectrum_window { WINDOW_RECTANGULAR, WINDOW_HANN, WINDOW_HAMMING, WINDOW_BLACKMAN_HARRIS, WINDOW_COUNT };

/* Resets the arena and all state. Returns 0 or an rt_error. */
int spectrum_configure(uint32_t fft_size, enum spectrum_window window, uint32_t rows_per_s, double sample_rate_hz);

/* New sample rate (from a context): changes the frames per row and discards the row in progress. */
void spectrum_set_sample_rate(double sample_rate_hz);

/* Drop the partial frame and row, for a change of the settings or a reconnect. */
void spectrum_discard_partial(void);

/* Interleaved int8 I,Q. Runs a frame every fft_size samples; finished rows go to the row queue. */
void spectrum_analyse_samples(const int8_t *iq, uint32_t sample_count);

/* The same samples, not analysed: counts the frames that did not run. */
void spectrum_drop_samples(uint32_t sample_count);

uint32_t spectrum_frames_per_row(void);

/* Row queue: filled by the calls above, emptied by spectrum_clear_rows. Valid until then. */
void spectrum_clear_rows(void);
uint32_t spectrum_count_rows(void);
const float *spectrum_row_max_db(uint32_t index);
const float *spectrum_row_mean_db(uint32_t index);

#endif
