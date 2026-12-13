/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Sync word correlator, see gfsk_sync.h.
 */

#include <zsdr/gfsk_sync.h>

#include <errno.h>
#include <string.h>

/* The framers' search runs from IRAM, not through the flash cache (GFSK_D2_IRAM, set by lib/flrc). */
#ifdef GFSK_D2_IRAM
#include <zsdr/zsdr_place.h>
#define SYNC_HOT(fn) ZSDR_CODE(NOCACHE, fn)
#else
#define SYNC_HOT(fn)
#endif

/* Byte popcounts: the target (Xtensa LX7) has no popcount instruction, a table lookup is 2 cycles. */
#define POP2(n) (n), (n) + 1, (n) + 1, (n) + 2
#define POP4(n) POP2(n), POP2((n) + 1), POP2((n) + 1), POP2((n) + 2)
#define POP6(n) POP4(n), POP4((n) + 1), POP4((n) + 1), POP4((n) + 2)
static const uint8_t pop8[256] = {POP6(0), POP6(1), POP6(1), POP6(2)};

void gfsk_sync_reset(struct gfsk_sync *sync)
{
	sync->reg = 0;
	sync->count = 0;
	sync->head = 0;
	sync->nready = 0;
	sync->rd = 0;
	sync->dropped = 0;
	for (unsigned int j = 0; j < GFSK_SYNC_SLOTS; j++) {
		sync->slot[j].pending = 0;
		sync->slot[j].run = 0;
		sync->slot[j].skip = 0;
	}
	memset(sync->soft, 0, sizeof(sync->soft));
	memset(sync->tt, 0, sizeof(sync->tt));
}

void gfsk_sync_init(struct gfsk_sync *sync)
{
	memset(sync->slot, 0, sizeof(sync->slot));
	gfsk_sync_reset(sync);
}

int gfsk_sync_set(struct gfsk_sync *sync, unsigned int index, uint64_t pattern, unsigned int len,
		  unsigned int max_err)
{
	if (index >= GFSK_SYNC_SLOTS || len < GFSK_SYNC_BITS_MIN || len > GFSK_SYNC_BITS_MAX ||
	    max_err > len / 2U) {
		return -EINVAL;
	}
	sync->slot[index].pattern = len == 64U ? pattern : pattern & ((1ULL << len) - 1U);
	sync->slot[index].aligned = sync->slot[index].pattern << (GFSK_SYNC_BITS_MAX - len);
	sync->slot[index].mask = ~0ULL << (GFSK_SYNC_BITS_MAX - len);
	sync->slot[index].len = (uint8_t)len;
	sync->slot[index].max_err = (uint8_t)max_err;
	sync->slot[index].used = 1;
	sync->slot[index].pending = 0;
	sync->slot[index].run = 0;
	sync->slot[index].skip = 0;
	return 0;
}

void gfsk_sync_clear(struct gfsk_sync *sync, unsigned int index)
{
	if (index < GFSK_SYNC_SLOTS) {
		sync->slot[index].used = 0;
		sync->slot[index].pending = 0;
	}
}

uint64_t gfsk_sync_pattern_msb(const uint8_t *bytes, unsigned int nbytes)
{
	uint64_t pattern = 0;
	unsigned int sent = 0;

	for (unsigned int byte = 0; byte < nbytes && byte < 8U; byte++) {
		for (int k = 7; k >= 0; k--) {
			pattern |= (uint64_t)((bytes[byte] >> k) & 1U) << sent++;
		}
	}
	return pattern;
}

/*
 * Soft correlation of the last @p len symbols with @p pattern: sum(s p) / sum|s| in Q14, p = +-1
 * (the newest symbol is the pattern's last bit): 1 for symbols that all agree, less by the weight
 * of the ones that do not.
 */
SYNC_HOT(soft_score) static int32_t soft_score(const struct gfsk_sync *sync, const struct gfsk_sync_slot *slot)
{
	int64_t cross = 0, total = 0;
	unsigned int first = (unsigned int)(sync->head + GFSK_SYNC_BITS_MAX - slot->len) %
			     GFSK_SYNC_BITS_MAX;

	for (unsigned int i = 0; i < slot->len; i++) {
		int32_t value = sync->soft[(first + i) % GFSK_SYNC_BITS_MAX];

		cross += ((slot->pattern >> i) & 1U) != 0U ? value : -value;
		total += value < 0 ? -value : value;
	}
	return total == 0 ? 0 : (int32_t)(cross * GFSK_SYNC_SCORE_ONE / total);
}

/* True when @p cand is better than @p cur: fewer errors, then a higher score. */
static inline bool better(const struct gfsk_sync_match *cand, const struct gfsk_sync_match *cur)
{
	return cand->errors < cur->errors ||
	       (cand->errors == cur->errors && cand->score > cur->score);
}

/* The match at the end of a slot's run goes to the queue the caller drains. */
SYNC_HOT(finish_run) static void finish_run(struct gfsk_sync *sync, struct gfsk_sync_slot *slot)
{
	if (sync->nready >= GFSK_SYNC_QUEUE) {
		sync->dropped++;
	} else {
		sync->ready[(sync->rd + sync->nready) % GFSK_SYNC_QUEUE] = slot->best;
		sync->nready++;
	}
	slot->pending = 0;
	slot->run = 0;
}

/*
 * The slot's candidate at this symbol, or false: the gate. The slot's pattern and mask sit at the
 * window's place in the register, so there is no variable 64 bit shift. The newest 16 bits (in every
 * window) are counted first, the rest only when those are within the tolerance.
 */
SYNC_HOT(slot_gate) static bool slot_gate(const struct gfsk_sync *sync, const struct gfsk_sync_slot *slot,
		      unsigned int *errs)
{
	uint64_t diff;
	uint32_t high, low;
	unsigned int count;

	if (!slot->used || sync->count < slot->len) {
		return false;
	}
	diff = (sync->reg ^ slot->aligned) & slot->mask;
	high = (uint32_t)(diff >> 32);
	low = (uint32_t)diff;
	count = (unsigned int)pop8[high >> 24] + pop8[(high >> 16) & 0xFFU];
	if (count > slot->max_err) {
		return false;
	}
	count += (unsigned int)pop8[(high >> 8) & 0xFFU] + pop8[high & 0xFFU] + pop8[low >> 24] +
	     pop8[(low >> 16) & 0xFFU] + pop8[(low >> 8) & 0xFFU] + pop8[low & 0xFFU];
	*errs = count;
	return count <= slot->max_err;
}

SYNC_HOT(gfsk_sync_push_soft) unsigned int gfsk_sync_push_soft(struct gfsk_sync *sync, uint8_t bit, int16_t soft, uint32_t stamp)
{
	sync->reg = (sync->reg >> 1) | ((uint64_t)(bit & 1U) << 63);
	sync->soft[sync->head] = soft;
	sync->tt[sync->head] = stamp;
	sync->head = (uint8_t)((sync->head + 1U) % GFSK_SYNC_BITS_MAX);
	sync->count++;

	for (unsigned int j = 0; j < GFSK_SYNC_SLOTS; j++) {
		struct gfsk_sync_slot *slot = &sync->slot[j];
		unsigned int errs = 0;

		if (slot_gate(sync, slot, &errs)) {
			struct gfsk_sync_match cand = {
				.slot = (uint8_t)j, .errors = (uint8_t)errs,
				.score = soft_score(sync, slot), .bit_pos = sync->count - slot->len,
				.t_end = stamp,
			};

			if (slot->skip) {
				continue; /* the rest of a run already reported at its cap */
			}
			if (!slot->pending || better(&cand, &slot->best)) {
				slot->best = cand;
			}
			slot->pending = 1;
			if (++slot->run >= GFSK_SYNC_RUN) {
				finish_run(sync, slot);
				slot->skip = 1;
			}
		} else {
			slot->skip = 0;
			if (slot->pending != 0U) {
				finish_run(sync, slot);
			}
		}
	}
	return sync->nready;
}

SYNC_HOT(gfsk_sync_take) bool gfsk_sync_take(struct gfsk_sync *sync, struct gfsk_sync_match *match)
{
	if (sync->nready == 0U) {
		return false;
	}
	*match = sync->ready[sync->rd];
	sync->rd = (uint8_t)((sync->rd + 1U) % GFSK_SYNC_QUEUE);
	sync->nready--;
	return true;
}

unsigned int gfsk_sync_push(struct gfsk_sync *sync, const struct gfsk_sym *sym)
{
	return gfsk_sync_push_soft(sync, sym->bit, sym->bit != 0U ? GFSK_SYNC_HARD : -GFSK_SYNC_HARD,
				   sym->t);
}

unsigned int gfsk_sync_flush(struct gfsk_sync *sync)
{	for (unsigned int j = 0; j < GFSK_SYNC_SLOTS; j++) {
		if (sync->slot[j].pending != 0U) {
			finish_run(sync, &sync->slot[j]);
		}
		sync->slot[j].skip = 0;
	}
	return sync->nready;
}
