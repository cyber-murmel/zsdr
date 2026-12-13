/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Sync word correlator for the symbols of the GFSK demodulator (gfsk_demod.h, gfsk_rate.h): one
 * generic search for up to GFSK_SYNC_SLOTS patterns of 8 to 64 bits (FLRC: 21 bit preamble and
 * 32 bit sync word, 53 bits; SX1280 GFSK: 1 to 5 bytes; BLE: preamble and access address), each
 * with its own tolerated number of bit errors. Modelled on apps/pcap/src/dec_ble.c: a popcount
 * gate on the hard decisions in a 64 bit shift register finds the candidate positions (cheap,
 * every symbol), and the soft correlation of the symbols against the pattern ranks adjacent
 * candidates, so that of two near hits the better one is reported (fewer errors, then higher
 * score).
 *
 * The soft value of a symbol is a signed int16 whose sign is the decision (positive: a 1). The
 * demodulator's struct gfsk_sym carries the decision and the power only, so gfsk_sync_push()
 * takes it with a soft value of +-GFSK_SYNC_HARD (all symbols equally sure) and callers that have
 * the window sums use gfsk_sync_push_soft().
 *
 * Hits at adjacent positions form a run (a pattern that matches shifted by a bit within
 * its tolerance, or the same sync word seen with one more error each way); the best of the run is
 * reported at the first position after it that is no hit, by the return value of the push, or by
 * gfsk_sync_flush() at the end of a stream. Several matches of one stream (a repeating pattern)
 * come as several reports. Allocation free: the state is the caller's struct.
 */

#ifndef GFSK_SYNC_H_
#define GFSK_SYNC_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zsdr/gfsk_sym.h>

#define GFSK_SYNC_SLOTS  3U
#define GFSK_SYNC_BITS_MIN 8U
#define GFSK_SYNC_BITS_MAX 64U
/* Longest run of adjacent hits compared with each other before the best is reported. */
#define GFSK_SYNC_RUN    64U
/* Soft value of a hard decision. */
#define GFSK_SYNC_HARD   127
/* Score of a perfect correlation (Q14). */
#define GFSK_SYNC_SCORE_ONE 16384

struct gfsk_sync_slot {
	uint64_t pattern; /* bit i is the i-th bit sent (bit 0 first) */
	uint8_t len;      /* bits, 8 to 64 */
	uint8_t max_err;  /* tolerated bit errors */
	uint8_t used;
};

struct gfsk_sync_match {
	uint8_t slot;       /* the slot that matched */
	uint8_t errors;     /* hard decision errors against its pattern */
	int32_t score;      /* soft correlation, Q14: sum(s_i p_i) / (len max|s_i|), p = +-1 */
	uint64_t bit_pos;   /* stream index of the pattern's first bit (symbols pushed before it) */
	uint32_t t_end;     /* gfsk_sym.t of its last bit (0 for push_soft) */
};

struct gfsk_sync {
	struct gfsk_sync_slot slot[GFSK_SYNC_SLOTS];
	uint64_t reg;     /* decisions, the newest in bit 63 */
	uint64_t count;   /* symbols pushed */
	int16_t soft[GFSK_SYNC_BITS_MAX]; /* ring of the last 64 soft values */
	uint32_t tt[GFSK_SYNC_BITS_MAX]; /* ring of their sample indices */
	uint8_t head;     /* ring index of the next */
	uint8_t pending;  /* a run of hits is open, best is its best so far */
	uint8_t run;      /* positions in the run */
	struct gfsk_sync_match best;
};

/** Clear the slots and the stream. */
void gfsk_sync_init(struct gfsk_sync *sync);

/** Forget the stream (a new burst), keep the slots. */
void gfsk_sync_reset(struct gfsk_sync *sync);

/**
 * Set slot @p n (0 to 2) to @p pattern of @p len bits (8 to 64, bit 0 sent first), tolerating
 * @p max_err bit errors. 0, or -EINVAL for a bad slot or length or max_err above len / 2.
 */
int gfsk_sync_set(struct gfsk_sync *sync, unsigned int n, uint64_t pattern, unsigned int len,
		  unsigned int max_err);

/** The pattern of @p nbytes bytes sent most significant bit first (the SX1280's order), 1 to 8. */
uint64_t gfsk_sync_pattern_msb(const uint8_t *bytes, unsigned int nbytes);

/** Remove slot @p n. */
void gfsk_sync_clear(struct gfsk_sync *sync, unsigned int n);

/** One symbol with a soft value (sign: decision). True with @p match set when a match is final. */
bool gfsk_sync_push_soft(struct gfsk_sync *sync, uint8_t bit, int16_t soft, uint32_t t,
			 struct gfsk_sync_match *match);

/** One demodulator symbol (hard: soft value +-GFSK_SYNC_HARD). */
bool gfsk_sync_push(struct gfsk_sync *sync, const struct gfsk_sym *sym, struct gfsk_sync_match *match);

/** The pending match at the end of a stream, if any. */
bool gfsk_sync_flush(struct gfsk_sync *sync, struct gfsk_sync_match *match);

#endif /* GFSK_SYNC_H_ */
