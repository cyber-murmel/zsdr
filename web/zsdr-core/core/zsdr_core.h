/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The exported API of the zsdr-web core (wasm or native shared library). The caller copies each WebSocket
 * message into zsdr_input_buffer(), then calls zsdr_push_vrt() or zsdr_drop_vrt(), then reads the finished
 * rows. Row pointers stay valid until the next push, drop or configure call.
 *
 * Analysis never skips samples: every sample goes into exactly one FFT frame, and a frame the caller chose
 * not to run is counted (zsdr_drop_vrt), never lost silently. */
#ifndef ZSDR_CORE_H
#define ZSDR_CORE_H

#include <stdint.h>

#include "stats.h"

#define ZSDR_API __attribute__((visibility("default")))

/* fft_size: 256 .. 8192, power of two. window: 0 rectangular, 1 Hann, 2 Hamming, 3 Blackman-Harris.
 * Rows come every rows_per_s at the sample rate (the rate of a context packet replaces it).
 * Returns 0, or a negative error. Resets the counters, not the radio state of the last context. */
ZSDR_API int32_t zsdr_configure(uint32_t fft_size, uint32_t window, uint32_t rows_per_s, double sample_rate_hz);

ZSDR_API uint8_t *zsdr_input_buffer(void);
ZSDR_API uint32_t zsdr_input_capacity_bytes(void);

/* Analyse one message (bytes inside the input buffer). Returns the number of rows ready. */
ZSDR_API uint32_t zsdr_push_vrt(const uint8_t *bytes, uint32_t length_bytes);

/* Parse one message but run no FFT: its frames count as dropped. Returns the number of rows ready. */
ZSDR_API uint32_t zsdr_drop_vrt(const uint8_t *bytes, uint32_t length_bytes);

/* After an op was acknowledged with this epoch: discard samples until its context packet arrives. */
ZSDR_API void zsdr_expect_epoch(uint32_t epoch);

/* A new WebSocket connection. */
ZSDR_API void zsdr_reset_stream(void);

/* The window of the 4+4 items (bits [lsb+3:lsb] of the receiver's 10, 2 to 6) from the ack of a start; with it the
 * levels of 4+4 data are on the scale of 8+8 data. 0 or another value: not told (dB of the 4 bit full scale). */
ZSDR_API void zsdr_set_lsb(int32_t lsb);

/* Counts of one item that read 0 dB (see spectrum_full_scale_counts). */
ZSDR_API float zsdr_full_scale_counts(uint32_t item_bits, int32_t lsb);

ZSDR_API uint32_t zsdr_frames_per_row(void);

/* A row as fft_size dB values, bin 0 at -rate/2, relative to a full scale complex tone. NULL past the end. */
ZSDR_API const float *zsdr_row_max_db(uint32_t index);
ZSDR_API const float *zsdr_row_mean_db(uint32_t index);

/* ZSDR_STAT_COUNT doubles, indexed by enum zsdr_stat. */
ZSDR_API const double *zsdr_stats(void);
ZSDR_API uint32_t zsdr_stat_count(void);

#endif
