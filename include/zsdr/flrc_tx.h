/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Transmitter of the SX1280's FLRC (coding rate 1) and GFSK packet modes: a frame to complex
 * baseband. The bits on air come from the framers of flrc_phy.h (flrc_phy_air_bits(): AGC
 * preamble, sync word, header, payload, CRC, whitening, the MSK precoding of FLRC), the samples
 * from the generalised modulator of gfsk_modx.h (any bit rate and sample rate, any h, Gaussian BT
 * off or 0.5 and more). A frame is one carrier symbol of lead, the bits and one of tail (more
 * with a ramp), see gfsk_modx.h.
 *
 * The functions have the signatures of the sample source of the shared S3 transmit engine
 * (struct app_s3tx_source of app_s3tx.h): flrc_tx_source_init() with cfg a struct flrc_tx_cfg, and
 * flrc_tx_source_render(). flrc_tx_init() encodes the frame into the state (about 3.8 kB: the
 * modulator's phase table and one byte a bit of buffer, packed in place) and uses little stack
 * (a few hundred bytes plus the libm calls of the modulator's table); the payload is copied, so
 * it may go away after. A failed init leaves the state rendering 0 samples. Rendering in chunks of any size gives the same samples. The output is Q15 int16 IQ.
 */
#ifndef ZSDR_FLRC_TX_H_
#define ZSDR_FLRC_TX_H_

#include <stddef.h>
#include <stdint.h>
#include <zsdr/flrc_phy.h>
#include <zsdr/gfsk_modx.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Most bits of a frame: FLRC at coding rate 1/2, 32 AGC bits, 21 preamble, 32 sync, then 2 (16 header,
 * 127 payload bytes, 4 CRC bytes, 6 tail) bits (the GFSK frame of 255 bytes has 2144). */
#define FLRC_TX_MAX_BITS 2240U

/** Transmit BT in Q8 (the modulator's Gaussian filter, not the receiver's bt_q8). */
#define FLRC_TX_BT_OFF 0U
#define FLRC_TX_BT_0_5 128U
#define FLRC_TX_BT_1_0 256U

struct flrc_tx_cfg {
	/**
	 * The frame: mode, cr (FLRC: only coding rate 1), rate_hz (bit rate), h_q12 (GFSK; 0: 0.5,
	 * FLRC is always 0.5), sync[0] (len 0 in FLRC: the 21 bit preamble alone), header, length
	 * (without a header the payload length), crc, whiten (GFSK), pre_bits (0: 16). fs_hz and
	 * the receive-only fields (if_hz, cfo_prior_hz, bt_q8, trig_db, dc_shift, in_shift, invert,
	 * sync_tol, ring_samples) are ignored, so an app can reuse its receive configuration.
	 */
	struct flrc_phy_cfg phy;
	/** Output sample rate in Hz, at least twice the bit rate. */
	uint32_t out_hz;
	/** Transmit BT in Q8: FLRC_TX_BT_OFF, FLRC_TX_BT_0_5, FLRC_TX_BT_1_0 or any value from 128. */
	uint16_t bt_q8;
	/** Added to the carrier (IF plus offset), Hz. */
	int32_t if_hz;
	/** Peak of each component (0: 16000, 2.5 times the LoRa transmitter's default: set it). */
	int16_t amp;
	/** Raised cosine ramp at each end, in samples (0: none), see gfsk_modx.h. Apps should use at
	 * least one symbol (out_hz / rate_hz) to keep the spectrum of the burst edges down. */
	uint16_t ramp_samples;
};

/** The frame's state. */
struct flrc_tx {
	struct gfsk_modx mod;
	/** The bits on air, MSB first (the buffer is one byte a bit while encoding), and their number; 0: invalid. */
	uint8_t packed[FLRC_TX_MAX_BITS];
	uint32_t nbits;
};

/**
 * Encode a frame and plan its samples.
 * @return the number of samples of the frame, or a negative errno (-EINVAL for a configuration
 *         or payload length the framers or the modulator refuse, -E2BIG)
 */
int flrc_tx_init(struct flrc_tx *tx, const struct flrc_tx_cfg *cfg, const uint8_t *payload, size_t len);

/** Share of the output rate (percent) the signal's spectrum edge may reach: the rest is the DAC's image filter. */
#define FLRC_TX_EDGE_PERCENT 45U

/** Half the occupied bandwidth by Carson's rule, bit rate times (h + 1) / 2 in Hz (FLRC h is 0.5; BT only narrows it). */
uint32_t flrc_tx_half_bw_hz(const struct flrc_tx_cfg *cfg);

/**
 * Whether a frame can be sent as planned: the spectrum edge |if_hz| + half bandwidth inside
 * FLRC_TX_EDGE_PERCENT of out_hz, and the frame no longer than max_samples (a buffer rendered
 * before the radio is on). Encodes the frame into @p tx on the way, so a pass leaves it ready to render.
 * @return the number of samples of the frame, -ERANGE for a signal too wide for the output rate or
 *         at too high an IF, -ENOSPC for a frame longer than max_samples, else as flrc_tx_init()
 */
int flrc_tx_check(struct flrc_tx *tx, const struct flrc_tx_cfg *cfg, const uint8_t *payload, size_t len,
		  size_t max_samples);

/** Up to n samples of the frame into out, fewer at its end, then 0. */
size_t flrc_tx_render(struct flrc_tx *tx, struct zsdr_iq16 *out, size_t n);

/** The same with the engine's types (state a struct flrc_tx, cfg a struct flrc_tx_cfg). */
int flrc_tx_source_init(void *state, const void *cfg, const uint8_t *payload, size_t len);
size_t flrc_tx_source_render(void *state, struct zsdr_iq16 *out, size_t n);

#ifdef __cplusplus
}
#endif

#endif /* ZSDR_FLRC_TX_H_ */
