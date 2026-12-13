/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The convolutional code of the SX1280's FLRC coding rates 1/2 and 3/4 (measured on air, see
 * doc/apps/flrc-internals.md): constraint length 7, g1 = 133 and g2 = 171 octal, six zero tail
 * bits, no scrambling and no interleaver. Everything behind the sync word (header, payload, CRC)
 * goes through it. 3/4 keeps the mother code's bits 1 1 1 0 0 1 of every three inputs (g1 g2 g1 g2
 * g1 g2).
 *
 * Bits are one per byte (0 or 1), as the framers of flrc_phy.h keep them.
 */
#ifndef ZSDR_FLRC_FEC_H_
#define ZSDR_FLRC_FEC_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum flrc_fec_rate {
	FLRC_FEC_1_2 = 0,
	FLRC_FEC_3_4 = 1,
};

/** Zero bits that flush the encoder after the data. */
#define FLRC_FEC_TAIL      6U
/** Most data bits of a frame: a 16 bit header, 127 payload bytes and a 32 bit CRC. */
#define FLRC_FEC_MAX_INFO  (16U + 8U * 127U + 32U)
/** Most coded bits of a frame (rate 1/2). */
#define FLRC_FEC_MAX_CODED (2U * (FLRC_FEC_MAX_INFO + FLRC_FEC_TAIL))
/** A received bit that was not sent (punctured) or is unknown: counts for nothing. */
#define FLRC_FEC_ERASED    0xFFU

/**
 * Coded position of mother code bit @p mother_idx (2 t is g1 and 2 t + 1 is g2 of input t), -1
 * when punctured.
 */
long flrc_fec_pos(size_t mother_idx, enum flrc_fec_rate rate);

/** The coded bits of @p n_info data bits plus the tail. */
size_t flrc_fec_coded_bits(size_t n_info, enum flrc_fec_rate rate);

/**
 * Encode in place: bits[0 .. n_info) are the data, bits[0 .. result) the coded bits after the call.
 * Returns the number of coded bits, or 0 when cap is smaller than that.
 */
size_t flrc_fec_encode(uint8_t *bits, size_t n_info, size_t cap, enum flrc_fec_rate rate);

/** The Viterbi survivor words one frame needs: one 64 bit word a step of the trellis. */
#define FLRC_FEC_SCRATCH_WORDS (FLRC_FEC_MAX_INFO + FLRC_FEC_TAIL)

/**
 * Hard decision Viterbi decoder for flrc_fec_encode(): @p coded holds n_coded bits (0, 1 or
 * FLRC_FEC_ERASED; the ones beyond the end are erased), the data bits go to info[0 .. n_info).
 * @p scratch has n_info + FLRC_FEC_TAIL words. Returns the number of coded bits that differ from
 * the re-encoded result (the path metric), at least 0.
 */
unsigned int flrc_fec_decode(const uint8_t *coded, size_t n_coded, size_t n_info,
			     enum flrc_fec_rate rate, uint64_t *scratch, uint8_t *info);

/**
 * Decode the start of a frame whose end has not come in: @p steps inputs (coded holds their bits),
 * the path ends in the best state, info[0 .. n_info) gets the first @p n_info data bits (the last
 * few of the steps are the least certain: let steps exceed n_info by 12 or more). @p scratch has @p
 * steps words. Returns the path metric, or UINT_MAX (nothing decoded) when @p steps is more than the
 * 16 bit metrics hold (8191).
 */
unsigned int flrc_fec_decode_open(const uint8_t *coded, size_t n_coded, size_t steps, size_t n_info,
				  enum flrc_fec_rate rate, uint64_t *scratch, uint8_t *info);

/**
 * On the S3 (CONFIG_ZSDR_FLRC_PIE): runs the vector trellis kernel and its C twin on @p trials
 * random pieces of trellis and returns the number of trials in which the metrics or survivor bits
 * differ (0: bit for bit the same).
 */
unsigned int flrc_fec_pie_selftest(unsigned int trials);

/**
 * flrc_fec_pie_selftest() on a few trials; on a mismatch the decoder falls back to the C twin for
 * good. Returns the mismatches (0: the vector kernel is in use).
 */
unsigned int flrc_fec_pie_check(void);

/** Whether the decoder runs on the vector kernel (false: C twin, or after a failed check). */
bool flrc_fec_pie_active(void);

#ifdef __cplusplus
}
#endif

#endif /* ZSDR_FLRC_FEC_H_ */
