/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Generalised binary CPFSK / GFSK / GMSK modulator (lib/gfsk/gfsk_modx.c) for the FLRC, SX1280
 * GFSK and BLE framers: any bit rate and any output sample rate (fractional samples per symbol),
 * any modulation index h up to 4, Gaussian BT off (rectangular frequency pulse), 0.5 or more. The
 * Ubertooth modulator (gfsk_mod.h) stays the fixed 1 Msym/s at 40 MS/s one.
 *
 * Model: bit b_j = +-1 (bit 1 is the higher frequency, 0 outside the frame) over symbol j, the
 * frequency pulse g (the rectangle of one symbol convolved with a Gaussian of the given BT,
 * truncated to three symbols centred on its own symbol and scaled to area 1) integrates to q, and
 *   phase(t) = pi h sum_j b_j q(t - j)      (t in symbols, so the deviation is +-h Rb / 2).
 * The sample at symbol s and fraction f therefore needs only q at f + 1, f and f - 1 for the
 * bits s - 1, s and s + 1, plus the settled phase of all older bits: three interpolated lookups
 * in a table of h pi q on a 1/128 symbol grid, and an add. A frame is a lead of carrier, the
 * bits and a tail (each at least one symbol, for the pulse, and long enough for the ramp:
 * pad = max(1, ceil(ramp Rb / Fs))), ceil((nbits + 2 pad) Fs / Rb) samples; the symbol
 * clock is an exact rational counter, so the frame length and the bit positions do not drift.
 *
 * Output is Q15 I/Q (cos and sin of the phase, scaled by amp), the sample source of the S3
 * transmit engine (app_s3tx.h): gfsk_modx_source_init() and gfsk_modx_source_render() have the
 * signatures of its struct app_s3tx_source. The bits of the payload are read in place, so it must
 * stay valid until the frame is rendered. Rendering in chunks of any size gives the same samples.
 */

#ifndef ZSDR_GFSK_MODX_H_
#define ZSDR_GFSK_MODX_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zsdr/sdrdsp.h>
#include <zsdr/zsdr.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Grid steps per symbol of the phase pulse table, which spans three symbols (x = -1 to 2). */
#define GFSK_MODX_GRID 128U
#define GFSK_MODX_TABLE_N (3U * GFSK_MODX_GRID + 1U)
/* Largest modulation index. */
#define GFSK_MODX_H_MAX 4.0f

/* One frame's settings. */
struct gfsk_modx_cfg {
	/* Bit rate in Hz (0.125 to 2.6 Mb/s) and output sample rate in Hz, at least twice the bit rate. */
	uint32_t bit_rate_hz;
	uint32_t sample_rate_hz;
	/* Modulation index, greater than 0 and at most GFSK_MODX_H_MAX. */
	float h;
	/* Gaussian bandwidth-time product: 0 (rectangular frequency pulse, CPFSK) or 0.5 and above. */
	float bt;
	/* Added to the carrier: IF plus carrier frequency offset in Hz, negative allowed. */
	int32_t if_hz;
	/* Peak of each component, 1 to 32767. */
	int16_t amp;
	/* Raised cosine ramp in samples at each end of the frame (0: none); the frame's carrier lead
	 * and tail grow to hold it, so no payload bit is ramped.
	 */
	uint16_t ramp_samples;
	/* Bit order within a payload byte. */
	bool lsb_first;
	/* Bits to send; 0 means all 8 * len bits of the payload. */
	uint32_t nbits;
};

struct gfsk_modx {
	/* Turns (Q32, wrapping) of h pi q(x)/2pi at x = -1 + i / GFSK_MODX_GRID. */
	uint32_t pulse[GFSK_MODX_TABLE_N];
	const uint8_t *payload;
	uint64_t total;
	uint64_t done;
	/* Symbol clock: r / Fs of a symbol past symbol sym; fq its fraction (Q32) between the
	 * resynchronisations at the symbol boundaries.
	 */
	uint64_t fq;
	uint64_t fq_step;
	uint32_t r;
	uint32_t rate;
	uint32_t fs;
	int32_t sym;
	uint32_t nbits;
	uint32_t past;
	uint32_t if_acc;
	uint32_t if_step;
	int32_t b_prev;
	int32_t b_cur;
	int32_t b_next;
	uint32_t ramp;
	int16_t amp;
	bool lsb_first;
};

/* Plan the frame: its number of samples, -EINVAL for settings out of range, -E2BIG for a frame
 * of more than INT32_MAX samples.
 */
int gfsk_modx_init(struct gfsk_modx *m, const struct gfsk_modx_cfg *cfg, const uint8_t *payload,
		   size_t len);

/* Up to n samples into out; fewer at the end of the frame, then 0. */
size_t gfsk_modx_render(struct gfsk_modx *m, struct zsdr_iq16 *out, size_t n);

/* The same with the engine's types (cfg is a struct gfsk_modx_cfg). */
int gfsk_modx_source_init(void *state, const void *cfg, const uint8_t *payload, size_t len);
size_t gfsk_modx_source_render(void *state, struct zsdr_iq16 *out, size_t n);

#ifdef __cplusplus
}
#endif

#endif /* ZSDR_GFSK_MODX_H_ */
