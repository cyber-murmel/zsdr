/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Sync word correlator, see gfsk_sync.h.
 */

#include <zsdr/gfsk_sync.h>

#include <errno.h>
#include <string.h>

static inline unsigned int popcount64(uint64_t value)
{
	return (unsigned int)__builtin_popcount((uint32_t)value) +
	       (unsigned int)__builtin_popcount((uint32_t)(value >> 32));
}

void gfsk_sync_reset(struct gfsk_sync *sync)
{
	sync->reg = 0;
	sync->count = 0;
	sync->head = 0;
	sync->pending = 0;
	sync->run = 0;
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
	sync->slot[index].len = (uint8_t)len;
	sync->slot[index].max_err = (uint8_t)max_err;
	sync->slot[index].used = 1;
	return 0;
}

void gfsk_sync_clear(struct gfsk_sync *sync, unsigned int index)
{
	if (index < GFSK_SYNC_SLOTS) {
		sync->slot[index].used = 0;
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
 * Soft correlation of the last @p len symbols with @p pattern: sum(s p) / (len max|s|) in Q14, p = +-1
 * (the newest symbol is the pattern's last bit).
 */
static int32_t soft_score(const struct gfsk_sync *sync, const struct gfsk_sync_slot *slot)
{
	int64_t cross = 0;
	int32_t peak = 0;
	unsigned int first = (unsigned int)(sync->head + GFSK_SYNC_BITS_MAX - slot->len) %
			     GFSK_SYNC_BITS_MAX;

	for (unsigned int i = 0; i < slot->len; i++) {
		int32_t value = sync->soft[(first + i) % GFSK_SYNC_BITS_MAX];

		cross += ((slot->pattern >> i) & 1U) != 0U ? value : -value;
		peak = (value < 0 ? -value : value) > peak ? (value < 0 ? -value : value) : peak;
	}
	return peak == 0 ? 0 : (int32_t)(cross * GFSK_SYNC_SCORE_ONE / ((int64_t)peak * slot->len));
}

/* True when @p cand is better than @p cur: fewer errors, then a higher score. */
static inline bool better(const struct gfsk_sync_match *cand, const struct gfsk_sync_match *cur)
{
	return cand->errors < cur->errors ||
	       (cand->errors == cur->errors && cand->score > cur->score);
}

bool gfsk_sync_push_soft(struct gfsk_sync *sync, uint8_t bit, int16_t soft, uint32_t stamp,
			 struct gfsk_sync_match *match)
{
	bool hit = false;

	sync->reg = (sync->reg >> 1) | ((uint64_t)(bit & 1U) << 63);
	sync->soft[sync->head] = soft;
	sync->tt[sync->head] = stamp;
	sync->head = (uint8_t)((sync->head + 1U) % GFSK_SYNC_BITS_MAX);
	sync->count++;

	for (unsigned int j = 0; j < GFSK_SYNC_SLOTS; j++) {
		const struct gfsk_sync_slot *slot = &sync->slot[j];
		unsigned int errs;
		struct gfsk_sync_match cand;

		if (!slot->used || sync->count < slot->len) {
			continue;
		}
		/* The window's oldest bit is at bit 64 - len. */
		errs = popcount64((sync->reg >> (GFSK_SYNC_BITS_MAX - slot->len)) ^ slot->pattern);
		if (errs > slot->max_err) {
			continue;
		}
		cand.slot = (uint8_t)j;
		cand.errors = (uint8_t)errs;
		cand.score = soft_score(sync, slot);
		cand.bit_pos = sync->count - slot->len;
		cand.t_end = stamp;
		if (!sync->pending || better(&cand, &sync->best)) {
			sync->best = cand;
		}
		hit = true;
	}
	/* A run of adjacent hits ends at the first position without one (or after GFSK_SYNC_RUN). */
	if (hit) {
		sync->pending = 1;
		sync->run++;
	}
	if (sync->pending != 0U && (!hit || sync->run >= GFSK_SYNC_RUN)) {
		*match = sync->best;
		sync->pending = 0;
		sync->run = 0;
		return true;
	}
	return false;
}

bool gfsk_sync_push(struct gfsk_sync *sync, const struct gfsk_sym *sym, struct gfsk_sync_match *match)
{
	return gfsk_sync_push_soft(sync, sym->bit, sym->bit != 0U ? GFSK_SYNC_HARD : -GFSK_SYNC_HARD,
				   sym->t, match);
}

bool gfsk_sync_flush(struct gfsk_sync *sync, struct gfsk_sync_match *match)
{
	if (sync->pending == 0U) {
		return false;
	}
	*match = sync->best;
	sync->pending = 0;
	sync->run = 0;
	return true;
}
