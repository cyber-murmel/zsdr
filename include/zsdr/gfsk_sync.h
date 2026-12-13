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
 * Hits at adjacent positions of one slot form that slot's run (a pattern that matches shifted by a bit
 * within its tolerance, or the same sync word seen with one more error each way); runs are kept per
 * slot, so a hit of another slot neither ends nor extends it. The best of a run is reported at the
 * first position after it that is no hit, or when it reaches GFSK_SYNC_RUN positions (then the rest of
 * that run is ignored, so nothing is reported twice), or by gfsk_sync_flush() at the end of a stream.
 * Several matches of one stream (a repeating pattern) come as several reports. The score is Q14,
 * sum(s p) / sum|s|: 1 when every symbol agrees, less by the weight of those that do not. Allocation
 * free: the state is the caller's struct.
 *
 * Cost per symbol and used slot on the ESP32-S3 (Xtensa LX7, no popcount instruction, 32 bit
 * registers), estimated: shift and xor of the 64 bit window 6 cycles, the gate on the low 16 bits by
 * two byte table lookups 6 cycles (90 percent of random positions stop here for a tolerance of 5),
 * the other 48 bits by six lookups about 16 cycles more; a candidate runs the soft correlation (about
 * 6 cycles a bit). A random stream with 3 slots costs about 50 cycles a symbol: 54 percent of a 240
 * MHz core at 2.6 Mb/s (130 Mcycles/s of 240).
 */

#ifndef GFSK_SYNC_H_
#define GFSK_SYNC_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zsdr/gfsk_sym.h>

#define GFSK_SYNC_SLOTS  3U
/* Matches kept until the caller takes them. */
#define GFSK_SYNC_QUEUE  8U
#define GFSK_SYNC_BITS_MIN 8U
#define GFSK_SYNC_BITS_MAX 64U
/* Longest run of adjacent hits compared with each other before the best is reported. */
#define GFSK_SYNC_RUN    64U
/* Soft value of a hard decision. */
#define GFSK_SYNC_HARD   127
/* Score of a perfect correlation (Q14). */
#define GFSK_SYNC_SCORE_ONE 16384

struct gfsk_sync_match {
	uint8_t slot;       /* the slot that matched */
	uint8_t errors;     /* hard decision errors against its pattern */
	int32_t score;      /* soft correlation, Q14: sum(s_i p_i) / sum|s_i|, p = +-1 */
	uint64_t bit_pos;   /* stream index of the pattern's first bit (symbols pushed before it) */
	uint32_t t_end;     /* the stamp passed with its last bit (gfsk_sym.t for push) */
};

struct gfsk_sync_slot {
	uint64_t pattern; /* bit i is the i-th bit sent (bit 0 first) */
	uint64_t aligned; /* pattern at the window's place in the register (bits 64 - len and up) */
	uint64_t mask;    /* the window's bits in the register */
	uint8_t len;      /* bits, 8 to 64 */
	uint8_t max_err;  /* tolerated bit errors */
	uint8_t used;
	uint8_t pending; /* a run of hits is open, best is its best so far */
	uint8_t run;     /* positions in the run */
	uint8_t skip;    /* the run was reported at its cap: ignore the rest of it */
	struct gfsk_sync_match best;
};

struct gfsk_sync {
	struct gfsk_sync_slot slot[GFSK_SYNC_SLOTS];
	uint64_t reg;     /* decisions, the newest in bit 63 */
	uint64_t count;   /* symbols pushed */
	int16_t soft[GFSK_SYNC_BITS_MAX]; /* ring of the last 64 soft values */
	uint32_t tt[GFSK_SYNC_BITS_MAX]; /* ring of their sample indices */
	uint8_t head;     /* ring index of the next */
	uint8_t nready, rd; /* queued matches, and the index of the oldest */
	uint32_t dropped;   /* matches lost because the queue was full */
	struct gfsk_sync_match ready[GFSK_SYNC_QUEUE];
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

/**
 * One symbol with a soft value (sign: decision). Returns the number of matches waiting in the queue
 * (finished by this or an earlier push or flush and not taken yet); read them with
 * `while (gfsk_sync_take(sync, &match))`. The queue holds GFSK_SYNC_QUEUE matches across pushes; one
 * finished while it is full is counted in sync->dropped and lost. @p t is stored as the match's t_end.
 */
unsigned int gfsk_sync_push_soft(struct gfsk_sync *sync, uint8_t bit, int16_t soft, uint32_t t);

/** One demodulator symbol (hard: soft value +-GFSK_SYNC_HARD, t_end = sym->t). Returns as above. */
unsigned int gfsk_sync_push(struct gfsk_sync *sync, const struct gfsk_sym *sym);

/** The oldest queued match, or false when there is none. */
bool gfsk_sync_take(struct gfsk_sync *sync, struct gfsk_sync_match *match);

/** Finish the open runs at the end of a stream; returns the number of matches queued (take them). */
unsigned int gfsk_sync_flush(struct gfsk_sync *sync);

#endif /* GFSK_SYNC_H_ */
