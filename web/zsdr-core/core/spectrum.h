/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Gapless spectrum analysis: every sample goes into exactly one non-overlapping FFT frame. The frames of
 * one display row are reduced to a max and a mean trace, so a burst of one frame still lights its row. */
#ifndef ZSDR_SPECTRUM_H
#define ZSDR_SPECTRUM_H

#include <stdint.h>

enum spectrum_window { WINDOW_RECTANGULAR, WINDOW_HANN, WINDOW_HAMMING, WINDOW_BLACKMAN_HARRIS, WINDOW_COUNT };

/* Resets the arena and all state. Returns 0 or an rt_error; a refused request changes nothing. Without a
 * good configuration every call below does nothing. */
int spectrum_configure(uint32_t fft_size, enum spectrum_window window, uint32_t rows_per_s, double sample_rate_hz);

int spectrum_is_configured(void);

/* New sample rate (from a context): changes the frames per row; the row in progress is published as it is. */
void spectrum_set_sample_rate(double sample_rate_hz);

/* A change of the settings or a reconnect: publish the row in progress, and count the samples of the
 * partial frame as discarded. */
void spectrum_discard_partial(void);
/* Drops the frame being filled (and the drop mode's remainder) without ending the row: a gap in the stream. */
void spectrum_break_frame(void);

/* The format of the samples that follow: 8 (int8 I,Q pairs, the default) or 4 (one byte a sample, signed nibbles, I
 * high). The row in progress ends first, as the scale of the levels changes. Other values are ignored. */
void spectrum_set_item_bits(uint32_t item_bits);

/* Bits [lsb+3:lsb] of the receiver's 10 bit values are the 4 bit items (2 to 6; 0 or another value: not told).
 * With it the levels of 4 bit data are on the scale of the 8 bit data, without it dB of the 4 bit full scale. */
void spectrum_set_lsb(int lsb);

/* Counts that read 0 dB: 128 for 8 bit items; for 4 bit 8 / 2^(lsb - 6), or 8 when lsb is not told. */
float spectrum_full_scale_counts(uint32_t item_bits, int lsb);

/* The samples in the current format (bytes_per_sample of them each). Runs a frame every fft_size samples; finished
 * rows go to the row queue. */
void spectrum_analyse_samples(const int8_t *iq, uint32_t sample_count);

/* The same samples, not analysed: counts the frames that did not run. A partial frame at the end is kept and
 * completed (as dropped) by the next samples, analysed or not. */
void spectrum_drop_samples(uint32_t sample_count);

uint32_t spectrum_frames_per_row(void);

/* Row queue: filled by the calls above, emptied by spectrum_clear_rows. Valid until then. */
void spectrum_clear_rows(void);
uint32_t spectrum_count_rows(void);
const float *spectrum_row_max_db(uint32_t index);
const float *spectrum_row_mean_db(uint32_t index);

#endif
