/*
 * Which dump engine bursts a bank lent out as a heap still allows (ZSDR_S31_BURST_KEEP).
 *
 * A host that lends TCM group 3 out (zsdr_bank2_reserve()) keeps the first keep_bytes of it for bursts. The
 * engine's aperture is then that region less the guard words, not the whole bank: a burst of a word past
 * it, and the guard words after it, would be in the host's heap. Pure functions of the sizes, so that a
 * native test can check them.
 */
#ifndef ZSDR_BURST_REGION_H
#define ZSDR_BURST_REGION_H

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

/* The aperture in words: full while the bank is the library's, else the kept region less its guard words. */
static inline uint32_t zsdr_burst_capacity(uint32_t full_words, uint32_t keep_bytes, bool lent,
					   uint32_t guard_words)
{
	uint32_t keep_words = keep_bytes / 4U;

	if (!lent) {
		return full_words;
	}
	return keep_words > guard_words ? keep_words - guard_words : 0U;
}

/*
 * Whether a burst of count words past first_word may run: -EBUSY for a lent bank with no kept region,
 * -ENOMEM where it would end past the aperture, 0 otherwise.
 */
static inline int zsdr_burst_admit(uint32_t full_words, uint32_t keep_bytes, bool lent, uint32_t guard_words,
				   uint32_t first_word, uint32_t count)
{
	if (lent && keep_bytes == 0U) {
		return -EBUSY;
	}
	if (count == 0U || first_word + count > zsdr_burst_capacity(full_words, keep_bytes, lent, guard_words)) {
		return -ENOMEM;
	}
	return 0;
}

#endif
