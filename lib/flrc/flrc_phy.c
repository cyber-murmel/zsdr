/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Soft FLRC and SX1280 GFSK framers, see include/zsdr/flrc_phy.h. The modem is lib/gfsk's 2 samples
 * per symbol receiver and sync word search; this file is the sync patterns, the framing state
 * machine (header, payload, CRC, whitening, MSK precoding) and the per frame report.
 */

#include <zsdr/flrc_fec.h>
#include <zsdr/flrc_phy.h>
#include <zsdr/flrc_prof.h>

#include <errno.h>
#include <string.h>
#include <zephyr/sys/util.h>

/* The per sample code runs from IRAM, not through the flash cache (CONFIG_ZSDR_FLRC_IRAM, S3). */
#ifdef FLRC_PHY_IRAM
#include <zsdr/zsdr_place.h>
#define FLRC_HOT(fn) ZSDR_HOT_WITH(NOCACHE, fn, noinline)
#define FLRC_PLACE(fn) ZSDR_CODE(NOCACHE, fn)
#else
#define FLRC_HOT(fn)
#define FLRC_PLACE(fn)
#endif

#define FLRC_PRE      0x1E4D25UL /* the fixed 21 bit preamble, MSB first */
#define FLRC_PRE_BITS 21U
#define FLRC_ALT      1U         /* the measured alternation phase of the MSK precoding */
#define FLRC_MAX_LEN  127U
#define GFSK_PRE_TAIL 4U         /* preamble bits (0101) a short GFSK sync pattern starts with */
#define GFSK_LONG_SYNC 3U        /* sync bytes from which the pattern is the sync word alone */
#define DEFAULT_TRIG_DB 5U
#define DEFAULT_DC_SHIFT 14U
#define TAIL_SYMS     24U        /* silence flrc_phy_flush() pushes through */
#define FLRC_RING_MAX (1UL << 28) /* samples of the ring at most: 4 bytes a sample stay below 2^30 */
#define AMBIG_WAIT    3U         /* bits behind the newest candidate before they are judged, without a header */
#define CAND_WAIT_MAX 58U        /* ... at most: the bits come from the 64 bit history, which the earliest also needs */

static inline void cand_clear(struct flrc_phy *rx)
{
	rx->ncand = 0;
	rx->rec = false;
	rx->rec_lost = false;
}

/* ------------------------------------------------------------------ framing primitives */

unsigned int flrc_phy_crc_width(enum flrc_phy_mode mode, uint8_t code)
{
	if (mode == FLRC_PHY_MODE_FLRC) {
		return code >= 1U && code <= 3U ? 8U * (code + 1U) : 0U;
	}
	return code == 1U ? 8U : (code == 2U ? 16U : 0U);
}

uint32_t flrc_phy_crc_poly(enum flrc_phy_mode mode, uint8_t code)
{
	static const uint32_t flrc[] = {0, 0x755BU, 0x5D6DCBU, 0xF4ACFB13U};
	static const uint32_t gfsk[] = {0, 0x07U, 0x1021U};

	if (flrc_phy_crc_width(mode, code) == 0U) {
		return 0;
	}
	return mode == FLRC_PHY_MODE_FLRC ? flrc[code] : gfsk[code];
}

uint32_t flrc_phy_crc_step(uint32_t reg, unsigned int bit, unsigned int width, uint32_t poly)
{
	if (width == 0U) {
		return 0; /* no CRC: the mask of a zero width register clears every step */
	}

	uint32_t mask = width >= 32U ? 0xFFFFFFFFU : (1UL << width) - 1U;
	uint32_t top = 1UL << (width - 1U);

	if (((reg & top) != 0U) != ((bit & 1U) != 0U)) {
		return ((reg << 1) ^ poly) & mask;
	}
	return (reg << 1) & mask;
}

static uint32_t crc_init(unsigned int width)
{
	return width >= 32U ? 0xFFFFFFFFU : (1UL << width) - 1U;
}

uint32_t flrc_phy_crc_bytes(enum flrc_phy_mode mode, uint8_t code, const uint8_t *data, size_t len)
{
	unsigned int width = flrc_phy_crc_width(mode, code);
	uint32_t poly = flrc_phy_crc_poly(mode, code), reg;

	if (width == 0U) {
		return 0;
	}
	reg = crc_init(width);
	for (size_t i = 0; i < len; i++) {
		for (int k = 7; k >= 0; k--) {
			reg = flrc_phy_crc_step(reg, (data[i] >> k) & 1U, width, poly);
		}
	}
	return reg;
}

/* The state holds the next 7 stream bits, the oldest (the one to send) in bit 6: s[n] = s[n-3] ^ s[n-7]. */
unsigned int flrc_phy_whiten_next(uint8_t *state)
{
	uint8_t w = *state & 0x7FU;
	unsigned int out = (w >> 6) & 1U;
	unsigned int in = ((w >> 2) ^ (w >> 6)) & 1U;

	*state = (uint8_t)(((w << 1) | in) & 0x7FU);
	return out;
}

void flrc_phy_msk_precode(const uint8_t *d, size_t n, uint8_t *f, unsigned int alt, unsigned int inv)
{
	unsigned int prev = 0;

	for (size_t k = 0; k < n; k++) {
		unsigned int x = (d[k] & 1U) ^ (inv & 1U);

		f[k] = (uint8_t)(x ^ prev ^ ((k + alt) & 1U));
		prev = x;
	}
}

/* ------------------------------------------------------------------ configuration */

static bool is_flrc(const struct flrc_phy_cfg *cfg)
{
	return cfg->mode == FLRC_PHY_MODE_FLRC;
}

/* Bits of the pattern the sync search looks for with @p len sync bytes (see build_pattern()). */
static unsigned int pattern_len(const struct flrc_phy_cfg *cfg, unsigned int len)
{
	if (is_flrc(cfg)) {
		return FLRC_PRE_BITS + 8U * len - 1U;
	}
	return 8U * len + (len >= GFSK_LONG_SYNC ? 0U : GFSK_PRE_TAIL);
}

int flrc_phy_cfg_check(const struct flrc_phy_cfg *cfg)
{
	unsigned int used = 0;

	if (cfg->mode > FLRC_PHY_MODE_GFSK) {
		return -EINVAL;
	}
	if (is_flrc(cfg) && cfg->cr > FLRC_PHY_CR_1_2) {
		return -EINVAL;
	}
	if (cfg->rate_hz < GFSK_D2_RATE_MIN || cfg->rate_hz > GFSK_D2_RATE_MAX || cfg->fs_hz < 2U * cfg->rate_hz ||
	    cfg->fs_hz > 21U * cfg->rate_hz) {
		return -EINVAL;
	}
	if (is_flrc(cfg) ? (cfg->h_q12 != 0U && cfg->h_q12 != 2048U) : cfg->h_q12 >= 8192U) {
		return -EINVAL;
	}
	for (unsigned int s = 0; s < FLRC_PHY_SYNC_SLOTS; s++) {
		uint8_t len = cfg->sync[s].len;

		if (len != 0U) {
			used++;
		}
		if (is_flrc(cfg) ? (len != 0U && len != 4U) : len > 5U) {
			return -EINVAL;
		}
		/* what gfsk_sync_set() takes: 8 to 64 bits, a tolerance of at most half of them */
		if ((len != 0U || (is_flrc(cfg) && s == 0U)) &&
		    (pattern_len(cfg, len) < GFSK_SYNC_BITS_MIN || pattern_len(cfg, len) > GFSK_SYNC_BITS_MAX ||
		     cfg->sync_tol > pattern_len(cfg, len) / 2U)) {
			return -EINVAL;
		}
	}
	if (!is_flrc(cfg) && used == 0U) {
		return -EINVAL;
	}
	if (cfg->in_shift > 4U) {
		return -EINVAL;
	}
	if (cfg->sync_tol > 8U) {
		return -EINVAL;
	}
	if (cfg->ring_samples > FLRC_RING_MAX) {
		return -EINVAL;
	}
	if (flrc_phy_crc_width(cfg->mode, cfg->crc) == 0U && cfg->crc != 0U) {
		return -EINVAL;
	}
	if (is_flrc(cfg) && cfg->whiten) {
		return -EINVAL;
	}
	if (!cfg->header && (cfg->length == 0U || (is_flrc(cfg) && cfg->length > FLRC_MAX_LEN))) {
		return -EINVAL;
	}
	return 0;
}

void flrc_phy_cfg_default(struct flrc_phy_cfg *cfg, enum flrc_phy_mode mode, uint32_t rate_hz)
{
	static const uint8_t flrc_sync[4] = {0x8C, 0x43, 0x2E, 0x8C};
	static const uint8_t gfsk_sync[4] = {0x2D, 0xD4, 0x2D, 0xD4};

	memset(cfg, 0, sizeof(*cfg));
	cfg->mode = (uint8_t)mode;
	cfg->fs_hz = 4000000U;
	cfg->rate_hz = rate_hz;
	cfg->sync[0].len = 4;
	memcpy(cfg->sync[0].word, mode == FLRC_PHY_MODE_FLRC ? flrc_sync : gfsk_sync, 4);
	cfg->sync_tol = 3;
	cfg->length = 6;
	cfg->pre_bits = 16;
}

/* ------------------------------------------------------------------ transmit side bit builders */

struct bitbuf {
	uint8_t *bits;
	size_t cap, n;
	bool full;
};

static void put(struct bitbuf *b, unsigned int bit)
{
	if (b->n >= b->cap) {
		b->full = true;
		return;
	}
	b->bits[b->n++] = (uint8_t)(bit & 1U);
}

static void put_bits(struct bitbuf *b, uint32_t value, unsigned int count)
{
	for (unsigned int k = count; k > 0U; k--) {
		put(b, (value >> (k - 1U)) & 1U);
	}
}

/*
 * Code the frame body bits[start .. end) (header, payload, CRC) in place, as the SX1280 does.
 * Measured: when the CRC is on and its first bit is 1, the first coded bit (g1) of that input is
 * inverted, as if the newest input did not reach g1 (the radio sends it cleanly, see
 * doc/apps/flrc-internals.md). Seen with the CRC 16, never checked for the longer CRCs.
 */
static int code_body(const struct flrc_phy_cfg *cfg, uint8_t *bits, size_t cap, size_t start,
		     size_t end, unsigned int crc_width)
{
	enum flrc_fec_rate rate = cfg->cr == FLRC_PHY_CR_3_4 ? FLRC_FEC_3_4 : FLRC_FEC_1_2;
	size_t n_info = end - start;
	size_t crc_at = n_info - crc_width;
	uint8_t crc_msb = crc_width != 0U ? bits[start + crc_at] : 0U;
	size_t n = flrc_fec_encode(bits + start, n_info, cap - start, rate);

	if (n == 0U) {
		return -E2BIG;
	}
	if (crc_msb != 0U) {
		long pos = flrc_fec_pos(2U * crc_at, rate);

		if (pos >= 0) {
			bits[start + (size_t)pos] ^= 1U;
		}
	}
	return (int)(start + n);
}

int flrc_phy_data_bits(const struct flrc_phy_cfg *cfg, const uint8_t *payload, size_t len,
		       uint8_t *bits, size_t cap)
{
	struct bitbuf out = {.bits = bits, .cap = cap};
	unsigned int pre = cfg->pre_bits != 0U ? cfg->pre_bits : 16U;
	unsigned int width = flrc_phy_crc_width(cfg->mode, cfg->crc);
	uint32_t poly = flrc_phy_crc_poly(cfg->mode, cfg->crc);
	uint32_t reg = width != 0U ? crc_init(width) : 0U;
	uint8_t wh = FLRC_PHY_WHITEN_SEED;
	size_t body_start;
	int ret = flrc_phy_cfg_check(cfg);

	if (ret != 0) {
		return ret;
	}
	if (len > (is_flrc(cfg) ? FLRC_MAX_LEN : FLRC_PHY_MAX_PAYLOAD) || len == 0U ||
	    (!cfg->header && len != cfg->length)) {
		return -EINVAL;
	}
	if (is_flrc(cfg)) {
		const struct flrc_phy_sync *sy = &cfg->sync[0];

		if (pre < 8U || pre > 32U || pre % 4U != 0U) {
			return -EINVAL;
		}
		for (unsigned int k = 0; k < pre; k++) {
			put(&out, (k & 1U) ^ 1U);
		}
		put_bits(&out, FLRC_PRE, FLRC_PRE_BITS);
		if (sy->len == 4U) {
			for (unsigned int i = 0; i < 4U; i++) {
				put_bits(&out, sy->word[i], 8);
				for (int k = 7; k >= 0; k--) {
					reg = flrc_phy_crc_step(reg, (sy->word[i] >> k) & 1U, width, poly);
				}
			}
		}
		body_start = out.n;
		if (cfg->header) {
			put_bits(&out, (uint32_t)len, 16);
			for (int k = 15; k >= 0; k--) {
				reg = flrc_phy_crc_step(reg, ((unsigned int)len >> k) & 1U, width, poly);
			}
		}
	} else {
		const struct flrc_phy_sync *sy = &cfg->sync[0];

		if (pre < 4U || pre > 32U || pre % 2U != 0U || sy->len == 0U) {
			return -EINVAL;
		}
		for (unsigned int k = 0; k < pre; k++) {
			put(&out, k & 1U);
		}
		for (unsigned int i = 0; i < sy->len; i++) {
			put_bits(&out, sy->word[i], 8);
		}
		body_start = out.n;
		if (cfg->header) {
			put_bits(&out, (uint32_t)len << 1, 9);
			for (int k = 8; k >= 0; k--) {
				reg = flrc_phy_crc_step(reg, (((unsigned int)len << 1) >> k) & 1U, width, poly);
			}
		}
	}
	for (size_t i = 0; i < len; i++) {
		put_bits(&out, payload[i], 8);
		for (int k = 7; k >= 0; k--) {
			reg = flrc_phy_crc_step(reg, (payload[i] >> k) & 1U, width, poly);
		}
	}
	if (width != 0U) {
		put_bits(&out, reg, width);
	}
	if (out.full) {
		return -E2BIG;
	}
	if (is_flrc(cfg) && cfg->cr != FLRC_PHY_CR_1) {
		return code_body(cfg, bits, cap, body_start, out.n, width);
	}
	if (cfg->whiten && !is_flrc(cfg)) {
		for (size_t k = body_start; k < out.n; k++) {
			bits[k] ^= (uint8_t)flrc_phy_whiten_next(&wh);
		}
	}
	return (int)out.n;
}

int flrc_phy_air_bits(const struct flrc_phy_cfg *cfg, const uint8_t *payload, size_t len,
		      uint8_t *bits, size_t cap)
{
	int n = flrc_phy_data_bits(cfg, payload, len, bits, cap);

	if (n > 0 && is_flrc(cfg)) {
		flrc_phy_msk_precode(bits, (size_t)n, bits, FLRC_ALT, 0);
	}
	return n;
}

/* ------------------------------------------------------------------ receiver */

/*
 * The sync patterns. GFSK: the sync bytes as sent (bit 0 first), with the last 4 preamble bits 0101 in front of a short word.
 * FLRC: the marker is the 21 bit preamble and the sync word in the data domain; what the receiver
 * sees is the precoded stream f_j = d_j ^ d_(j-1) ^ ((j + 1) & 1), of which the marker has
 * L - 1 bits that do not depend on the bit before it: pattern bit i is f_(i+1).
 */
static void build_pattern(struct flrc_phy *rx, unsigned int slot, const struct flrc_phy_sync *sy)
{
	uint8_t d[FLRC_PRE_BITS + 32U];
	unsigned int n = 0;
	uint64_t pat = 0;

	if (!is_flrc(&rx->cfg)) {
		unsigned int len = 0;

		/* The receiver settles on the preamble: of a long word the first bits may be missed. */
		unsigned int tail = sy->len >= GFSK_LONG_SYNC ? 0U : GFSK_PRE_TAIL;

		for (unsigned int k = 0; k < tail; k++) {
			pat |= (uint64_t)(k & 1U) << len++;
		}
		for (unsigned int i = 0; i < sy->len; i++) {
			for (int k = 7; k >= 0; k--) {
				pat |= (uint64_t)((sy->word[i] >> k) & 1U) << len++;
			}
		}
		rx->pat[slot] = pat;
		rx->pat_len[slot] = (uint8_t)len;
		rx->marker_len[slot] = (uint8_t)len;
		return;
	}
	for (int k = (int)FLRC_PRE_BITS - 1; k >= 0; k--) {
		d[n++] = (uint8_t)((FLRC_PRE >> k) & 1U);
	}
	for (unsigned int i = 0; i < sy->len; i++) {
		for (int k = 7; k >= 0; k--) {
			d[n++] = (sy->word[i] >> k) & 1U;
		}
	}
	for (unsigned int i = 0; i + 1U < n; i++) {
		pat |= (uint64_t)(d[i + 1U] ^ d[i] ^ (i & 1U)) << i;
	}
	rx->pat[slot] = pat;
	rx->pat_len[slot] = (uint8_t)(n - 1U);
	rx->marker_len[slot] = (uint8_t)n;
	rx->marker_last[slot] = d[n - 1U];
}

/*
 * What the search must not take for the sync word: the windows of the stream in front of it. The AGC
 * preamble alternates, so a pattern within a few bits of an alternation (a sync word like 0x55 or 0xD3
 * behind the 0101 tail, or a short one) matches inside the preamble at a tolerance the pattern itself
 * would allow, and the framer would take garbage for the frame while the true word goes by. This is the
 * smallest Hamming distance between the slot's pattern and every window of the preamble followed by the
 * sync word that ends before the true one (so also the windows that hold the end of the preamble and the
 * start of the word). The effective tolerance is at most (distance - 1) / 2 (see flrc_phy_sync_tol());
 * a word within cfg.sync_tol of it is near: its matches are candidates (see judge_cands()), not frames.
 */
static unsigned int false_distance(const struct flrc_phy *rx, unsigned int slot, unsigned int stream)
{
	const struct flrc_phy_sync *sy = &rx->cfg.sync[stream];
	uint8_t d[128], f[128];
	unsigned int pre = is_flrc(&rx->cfg) ? 32U : 64U, n = 0, first, len = rx->pat_len[slot], best = 255U;
	unsigned int last;

	for (unsigned int k = 0; k < pre; k++) {
		d[n++] = (uint8_t)(is_flrc(&rx->cfg) ? (k & 1U) ^ 1U : k & 1U); /* as flrc_phy_data_bits() */
	}
	if (is_flrc(&rx->cfg)) {
		for (int k = (int)FLRC_PRE_BITS - 1; k >= 0; k--) {
			d[n++] = (uint8_t)((FLRC_PRE >> k) & 1U);
		}
	}
	for (unsigned int i = 0; i < sy->len; i++) {
		for (int k = 7; k >= 0; k--) {
			d[n++] = (sy->word[i] >> k) & 1U;
		}
	}
	if (is_flrc(&rx->cfg)) {
		flrc_phy_msk_precode(d, n, f, FLRC_ALT, 0);
		first = pre + 1U; /* pattern bit i is f[pre + 1 + i] */
	} else {
		memcpy(f, d, n);
		first = pre - (rx->marker_len[stream] - 8U * sy->len); /* the tail of the preamble is part of it */
	}
	/* Another slot's pattern also counts at the true end and behind it: a frame of that slot must not match this one. */
	last = slot == stream ? first : (n >= len ? n - len + 1U : 0U);
	for (unsigned int w = 0; w < last; w++) {
		unsigned int errs = 0;

		for (unsigned int i = 0; i < len; i++) {
			errs += (unsigned int)(f[w + i] ^ ((rx->pat[slot] >> i) & 1U));
		}
		best = errs < best ? errs : best;
	}
	return best;
}

static void set_tol(struct flrc_phy *rx, unsigned int slot)
{
	unsigned int dist = false_distance(rx, slot, slot), tol = rx->cfg.sync_tol;

	/* Noise has to flip more than half of the distance to a window of the preamble to take it for the word. */
	rx->near[slot] = dist <= rx->cfg.sync_tol;
	rx->near_any = rx->near_any || rx->near[slot];
	if (dist == 0U) {
		tol = 0U;
	} else if (tol > (dist - 1U) / 2U) {
		tol = (dist - 1U) / 2U;
	}
	rx->tol[slot] = (uint8_t)tol;
	rx->reach[slot] = (uint8_t)(dist == 0U ? 0U : MIN(dist - 1U, 255U));
}

/* The tolerance of every slot also stays below half the distance to the other slots' frames, so a frame of one
 * slot is never taken for another's (the sync match goes by the lowest error count, but must not be ambiguous). */
static void clamp_slots(struct flrc_phy *rx)
{
	for (unsigned int a = 0; a < FLRC_PHY_SYNC_SLOTS; a++) {
		for (unsigned int b = 0; b < FLRC_PHY_SYNC_SLOTS; b++) {
			unsigned int dist;

			if (a == b || rx->cfg.sync[a].len == 0U || rx->cfg.sync[b].len == 0U) {
				continue;
			}
			dist = false_distance(rx, a, b);
			rx->reach[a] = (uint8_t)MIN((unsigned int)rx->reach[a],
						    dist == 0U ? 0U : dist - 1U);
			if (dist == 0U) {
				rx->tol[a] = 0U;
			} else if (rx->tol[a] > (dist - 1U) / 2U) {
				rx->tol[a] = (uint8_t)((dist - 1U) / 2U);
			}
		}
	}
}

/*
 * Matches are searched with more errors than the sync word is allowed (SEARCH_EXTRA): the carrier
 * offset the acquisition starts from is off after a short preamble (the trigger comes late, the
 * marker is not alternating) and the weak isolated bits of the marker are decided wrongly until the
 * data aided fit at the match (refine_cfo()). Such a match counts when the decisions, made again
 * with the fitted offset, are within the tolerance (sync_confirmed()). A tolerance that the
 * distances limit (near the preamble) is not widened, and the widened one stays below every
 * distance to a window of the preamble or to another slot's frame (rx->reach): a word that far off
 * would match them in every frame.
 */
#define SEARCH_EXTRA 5U

static uint8_t search_tol(const struct flrc_phy *rx, unsigned int slot)
{
	unsigned int tol = rx->tol[slot];

	if (tol == rx->cfg.sync_tol && tol != 0U) {
		tol = MIN(tol + SEARCH_EXTRA, MIN(8U, rx->pat_len[slot] / 2U));
		tol = MAX(MIN(tol, rx->reach[slot]), rx->tol[slot]);
	}
	return (uint8_t)tol;
}

static int setup_sync(struct flrc_phy *rx)
{
	bool any = false;
	struct flrc_phy_sync none = {0};

	gfsk_sync_init(&rx->sync);
	rx->near_any = false;
	for (unsigned int s = 0; s < FLRC_PHY_SYNC_SLOTS; s++) {
		const struct flrc_phy_sync *sy = &rx->cfg.sync[s];

		if (sy->len == 0U) {
			continue;
		}
		any = true;
		build_pattern(rx, s, sy);
		set_tol(rx, s);
	}
	clamp_slots(rx);
	for (unsigned int s = 0; s < FLRC_PHY_SYNC_SLOTS; s++) {
		if (rx->cfg.sync[s].len != 0U &&
		    gfsk_sync_set(&rx->sync, s, rx->pat[s], rx->pat_len[s], search_tol(rx, s)) !=
			    0) {
			return -EINVAL;
		}
	}
	if (!any) { /* FLRC with the sync word off: the preamble alone */
		build_pattern(rx, 0, &none);
		set_tol(rx, 0);
		if (gfsk_sync_set(&rx->sync, 0, rx->pat[0], rx->pat_len[0], search_tol(rx, 0)) !=
		    0) {
			return -EINVAL;
		}
	}
	/* The true word can end as late as the longest pattern behind the last candidate, then its header. */
	{
		unsigned int wait = rx->cfg.header ? (is_flrc(&rx->cfg) ? 16U : 9U) : AMBIG_WAIT, plen = 0;

		for (unsigned int s = 0; s < FLRC_PHY_SYNC_SLOTS; s++) {
			plen = rx->pat_len[s] > plen && (rx->cfg.sync[s].len != 0U || s == 0U) ? rx->pat_len[s] : plen;
		}
		wait += plen;
		rx->cand_wait = (uint8_t)(wait > CAND_WAIT_MAX ? CAND_WAIT_MAX : wait);
	}
	return 0;
}

uint8_t flrc_phy_sync_tol(const struct flrc_phy *rx, unsigned int slot)
{
	return slot < FLRC_PHY_SYNC_SLOTS ? rx->tol[slot] : 0U;
}

#define RETIME_MIN_PRE_BITS 16U /* GFSK_D2_ACQ_RETIME from this preamble length on */

static void d2_cfg(const struct flrc_phy_cfg *cfg, struct gfsk_d2_cfg *dc)
{
	memset(dc, 0, sizeof(*dc));
	dc->in_rate_hz = cfg->fs_hz;
	dc->bit_rate_hz = cfg->rate_hz;
	dc->if_hz = cfg->if_hz;
	dc->cfo_hz = cfg->cfo_prior_hz;
	dc->flags = GFSK_D2_ACQ_MIXED | GFSK_D2_IDLE_GATE; /* FLRC's preamble does not alternate, and a short one ends in the window */
	/* The half symbol retiming needs the preamble to outlast the first symbols: with 8 bits it lost frames
	 * at 10 to 14 dB Eb/N0 (46 to 37 of 60) and gained only at 18 dB. */
	if (cfg->pre_bits == 0U || cfg->pre_bits >= RETIME_MIN_PRE_BITS) {
		dc->flags |= GFSK_D2_ACQ_RETIME;
	}
	dc->bt_q8 = cfg->bt_q8;
	dc->h_q12 = cfg->h_q12;
	dc->dc_shift = cfg->dc_shift != 0U ? cfg->dc_shift : (cfg->if_hz == 0 ? DEFAULT_DC_SHIFT : 0U);
	dc->trig_db = cfg->trig_db != 0U ? cfg->trig_db : DEFAULT_TRIG_DB;
}

static size_t sym_bytes(void)
{
	return FLRC_PHY_SYM_CAP * sizeof(struct gfsk_d2_sym);
}

static uint32_t ring_cap_of(const struct flrc_phy_cfg *cfg)
{
	uint32_t cap = 1U;

	if (cfg->ring_samples == 0U) {
		return 0U;
	}
	while (cap < cfg->ring_samples && cap < FLRC_RING_MAX) {
		cap <<= 1;
	}
	return cap;
}

#define ALIGN_PAD 16U

/* The coded frame's bits (one a byte) and the survivor words of the Viterbi decoder: only for the
 * coding rates. */
#define FEC_BITS_BYTES (((size_t)FLRC_FEC_MAX_CODED + 7U) & ~(size_t)7U)
#define FEC_INFO_BYTES (((size_t)FLRC_FEC_MAX_INFO + 7U) & ~(size_t)7U)

size_t flrc_phy_fec_bytes(const struct flrc_phy_cfg *cfg)
{
	if (!is_flrc(cfg) || cfg->cr == FLRC_PHY_CR_1) {
		return 0U;
	}
	return FEC_BITS_BYTES + FEC_INFO_BYTES + FLRC_FEC_SCRATCH_WORDS * sizeof(uint64_t) +
	       ALIGN_PAD;
}

static void *align16(void *p);

int flrc_phy_fec_attach(struct flrc_phy *rx, void *mem, size_t size)
{
	uint8_t *p = align16(mem);

	if (!rx->coded) {
		return 0;
	}
	if (mem == NULL || size < flrc_phy_fec_bytes(&rx->cfg)) {
		return -EINVAL;
	}
	rx->cbit = p;
	rx->csurv = (uint64_t *)(void *)(p + FEC_BITS_BYTES + FEC_INFO_BYTES);
	return 0;
}

int flrc_phy_mem_split(const struct flrc_phy_cfg *cfg, size_t *hot, size_t *ring)
{
	if (flrc_phy_cfg_check(cfg) != 0) {
		return -EINVAL;
	}
	*hot = sym_bytes() + ALIGN_PAD;
	*ring = (size_t)ring_cap_of(cfg) * 2U * sizeof(int16_t) + ALIGN_PAD;
	return 0;
}

size_t flrc_phy_mem_size(const struct flrc_phy_cfg *cfg)
{
	size_t hot, ring;

	if (flrc_phy_mem_split(cfg, &hot, &ring) != 0) {
		return 0;
	}
	return hot + ring + flrc_phy_fec_bytes(cfg);
}

static void *align16(void *p)
{
	return (void *)(((uintptr_t)p + 15U) & ~(uintptr_t)15U);
}

int flrc_phy_init_split(struct flrc_phy *rx, const struct flrc_phy_cfg *cfg, void *hot_mem,
			size_t hot_size, void *ring_mem, size_t ring_size, flrc_phy_frame_cb_t cb,
			void *user)
{
	struct gfsk_d2_cfg dc;
	size_t hot, ring;
	uint32_t cap;
	int ret = flrc_phy_mem_split(cfg, &hot, &ring);

	if (ret != 0) {
		return ret;
	}
	if (hot_mem == NULL || ((uintptr_t)hot_mem & 3U) != 0U || hot_size < hot ||
	    (cfg->ring_samples != 0U && (ring_mem == NULL || ((uintptr_t)ring_mem & 3U) != 0U ||
					 ring_size < ring))) {
		return -EINVAL;
	}
	cap = ring_cap_of(cfg);
	memset(rx, 0, sizeof(*rx));
	rx->cfg = *cfg;
	rx->cb = cb;
	rx->user = user;
	rx->sym = (struct gfsk_d2_sym *)align16(hot_mem);
	rx->coded = flrc_phy_fec_bytes(cfg) != 0U;
	rx->ring_own.iq = cap != 0U ? (int16_t *)align16(ring_mem) : NULL;
	rx->ring_own.mask = cap != 0U ? cap - 1U : 0U;
	rx->ring = &rx->ring_own;
	d2_cfg(cfg, &dc);
	if (gfsk_d2_init(&rx->d2, &dc) != 0) {
		return -EINVAL;
	}
	if (setup_sync(rx) != 0) {
		return -EINVAL;
	}
	flrc_phy_reset(rx);
	return 0;
}

int flrc_phy_init(struct flrc_phy *rx, const struct flrc_phy_cfg *cfg, void *mem, size_t mem_size,
		  flrc_phy_frame_cb_t cb, void *user)
{
	size_t hot, ring;

	int ret;

	if (flrc_phy_mem_split(cfg, &hot, &ring) != 0 || mem == NULL ||
	    mem_size < hot + ring + flrc_phy_fec_bytes(cfg)) {
		return -EINVAL;
	}
	ret = flrc_phy_init_split(rx, cfg, mem, hot, (uint8_t *)mem + hot, ring, cb, user);
	if (ret == 0) {
		ret = flrc_phy_fec_attach(rx, (uint8_t *)mem + hot + ring, flrc_phy_fec_bytes(cfg));
	}
	return ret;
}

void flrc_phy_reset(struct flrc_phy *rx)
{
	struct flrc_phy_ring *r = rx->ring;

	gfsk_d2_reset(&rx->d2);
	gfsk_sync_reset(&rx->sync);
	memset(&rx->stats, 0, sizeof(rx->stats));
	rx->nin = 0;
	rx->nstage = 0;
	rx->state = FLRC_PHY_ST_SEARCH;
	cand_clear(rx);
	rx->drop_syms_acc = 0;
	/* the consumer owns rd: what the producer has published so far is dropped */
	__atomic_store_n(&r->rd, __atomic_load_n(&r->wr, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
	rx->drop_base = __atomic_load_n(&r->dropped, __ATOMIC_RELAXED);
}

FLRC_HOT(crc_feed) static void crc_feed(struct flrc_phy *rx, unsigned int bit)
{
	if (rx->crc_w != 0U) {
		rx->crc_reg = flrc_phy_crc_step(rx->crc_reg, bit, rx->crc_w, rx->crc_poly);
	}
}

/* Enter the CRC state after the payload, or finish. */
static bool payload_end(struct flrc_phy *rx)
{
	if (rx->crc_w == 0U) {
		return true;
	}
	rx->state = FLRC_PHY_ST_CRC;
	rx->n = 0;
	rx->crc_rx = 0;
	return false;
}

/* One data bit (after the precoding and whitening) of the frame; true when the frame is complete. */
FLRC_HOT(field_bit) static bool field_bit(struct flrc_phy *rx, unsigned int d)
{
	struct flrc_phy_frame *f = &rx->frame;

	switch (rx->state) {
	case FLRC_PHY_ST_HEADER:
		rx->hdr = (rx->hdr << 1) | d;
		crc_feed(rx, d);
		if (++rx->n < rx->hdr_bits) {
			return false;
		}
		f->header_present = true;
		f->header = (uint16_t)rx->hdr;
		f->len = is_flrc(&rx->cfg) ? (uint8_t)(rx->hdr & 0x7FU) : (uint8_t)(rx->hdr >> 1);
		rx->pay_bits = (uint16_t)(8U * f->len);
		memset(f->payload, 0, f->len);
		rx->n = 0;
		if (f->len == 0U) {
			return payload_end(rx);
		}
		rx->state = FLRC_PHY_ST_PAYLOAD;
		return false;
	case FLRC_PHY_ST_PAYLOAD:
		f->payload[rx->n >> 3] |= (uint8_t)(d << (7U - (rx->n & 7U)));
		crc_feed(rx, d);
		if (++rx->n < rx->pay_bits) {
			return false;
		}
		return payload_end(rx);
	default: /* FLRC_PHY_ST_CRC */
		rx->crc_rx = (rx->crc_rx << 1) | d;
		return ++rx->n >= rx->crc_w;
	}
}

/* Inputs of the Viterbi pass that reads the length header of a variable frame: 16 and the tail's
 * worth. */
#define FEC_LOOK_STEPS 30U

static enum flrc_fec_rate fec_rate(const struct flrc_phy *rx)
{
	return rx->cfg.cr == FLRC_PHY_CR_3_4 ? FLRC_FEC_3_4 : FLRC_FEC_1_2;
}

/* Coded bits behind @p steps data bits of the stream (the tail included in neither). */
static unsigned int coded_of(const struct flrc_phy *rx, unsigned int steps)
{
	return (unsigned int)flrc_fec_coded_bits(steps, fec_rate(rx));
}

/* The frame's data bits (header, payload, CRC) are all in: decode and run them through the framer.
 */
FLRC_PLACE(fec_finish) static bool fec_finish(struct flrc_phy *rx, unsigned int n_info)
{
	uint8_t *info = rx->cbit + FEC_BITS_BYTES;
	bool done = false;

	(void)flrc_fec_decode(rx->cbit, rx->cn, n_info, fec_rate(rx), rx->csurv, info);
	for (unsigned int i = 0; i < n_info && !done; i++) {
		done = field_bit(rx, info[i]);
	}
	if (!done) { /* the header read differently the second time: not this frame */
		rx->cfail = true;
		rx->crc_rx = rx->crc_reg ^ 1U;
	}
	return true;
}

/* One coded bit of the frame; true when the frame is complete (decoded at its end). */
FLRC_PLACE(coded_bit) static bool coded_bit(struct flrc_phy *rx, unsigned int d)
{
	if (rx->cn >= FLRC_FEC_MAX_CODED) {
		return false;
	}
	rx->cbit[rx->cn++] = (uint8_t)d;
	if (rx->ctotal == 0U) {
		uint8_t *head = rx->cbit + FEC_BITS_BYTES;
		unsigned int len;

		if (rx->cn < rx->clook) {
			return false;
		}
		(void)flrc_fec_decode_open(rx->cbit, rx->cn, FEC_LOOK_STEPS, 16U, fec_rate(rx),
					   rx->csurv, head);
		len = 0;
		for (unsigned int i = 9U; i < 16U; i++) {
			len = (len << 1) | head[i];
		}
		rx->cinfo = (uint16_t)(16U + 8U * len + rx->crc_w);
		rx->ctotal = (uint16_t)coded_of(rx, rx->cinfo);
	}
	if (rx->cn < rx->ctotal) {
		return false;
	}
	return fec_finish(rx, rx->cinfo);
}

/* One decided bit (after the invert) of the stream behind the sync word. */
FLRC_HOT(rx_bit) static bool rx_bit(struct flrc_phy *rx, unsigned int bit)
{
	unsigned int d = bit;

	if (is_flrc(&rx->cfg)) {
		d = rx->dprev ^ bit ^ ((rx->jidx + FLRC_ALT) & 1U);
		rx->dprev = (uint8_t)d;
		rx->jidx++;
		if (rx->coded && rx->cbit != NULL) {
			return coded_bit(rx, d);
		}
	} else if (rx->cfg.whiten) {
		d ^= flrc_phy_whiten_next(&rx->wh);
	}
	return field_bit(rx, d);
}

/* The symbols of the sync match: its end is @p lag symbols before the one being processed. */
/* Returns whether the offset was fitted. */
static bool refine_cfo(struct flrc_phy *rx, unsigned int slot, uint32_t lag)
{
	unsigned int plen = rx->pat_len[slot];
	uint64_t pat = rx->pat[slot];
	uint32_t after = rx->blk_ns - 1U - rx->blk_k; /* symbols of this block behind the current one */

	if (rx->cfg.invert) { /* the receiver's bits are the pattern's inverse */
		pat = ~pat & (plen >= 64U ? ~0ULL : ((1ULL << plen) - 1U));
	}
	if (gfsk_d2_refine_cfo(&rx->d2, lag + after, pat, plen, true) != INT32_MIN) {
		rx->recheck = true;
		return true;
	}
	rx->stats.refine_skipped++;
	return false;
}

/* The match's bits decided again with the offset refine_cfo() fitted: within the slot's tolerance?
 * A bit that is not in the symbol history any more cannot be judged (the match does not stand: fail
 * closed). */
static bool sync_confirmed(struct flrc_phy *rx, unsigned int slot, uint32_t lag)
{
	unsigned int plen = rx->pat_len[slot], errors = 0;
	uint32_t after = rx->blk_ns - 1U - rx->blk_k;

	for (unsigned int k = 0; k < plen; k++) {
		int bit = gfsk_d2_ring_sym(&rx->d2, after + lag + (plen - 1U - k), NULL);

		if (bit < 0) {
			return false;
		}
		errors += ((unsigned int)bit ^ (rx->cfg.invert ? 1U : 0U)) !=
			  (unsigned int)((rx->pat[slot] >> k) & 1U);
	}
	return errors <= rx->tol[slot];
}

/* Samples of @p bits bits. */
static uint32_t bits_samples(const struct flrc_phy *rx, uint32_t bits)
{
	return (uint32_t)(((uint64_t)bits * rx->cfg.fs_hz + rx->cfg.rate_hz / 2U) / rx->cfg.rate_hz);
}

/*
 * The report of a finished frame (CRC good or not); @p t is the stamp of its last bit, @p cfo and @p ppm
 * the receiver's estimates at that time (a frame decoded again from the record is reported late, after the
 * acquisition may have reset them).
 */
FLRC_PLACE(deliver) static void deliver(struct flrc_phy *rx, uint32_t t, int32_t cfo, int32_t ppm)
{
	struct flrc_phy_frame *f = &rx->frame;

	f->crc_present = rx->crc_w != 0U;
	f->crc_rx = rx->crc_rx;
	f->crc_calc = rx->crc_reg;
	f->crc_ok = !f->crc_present || f->crc_rx == f->crc_calc;
	f->power_cdb = rx->power_cdb;
	f->cfo_hz = cfo;
	f->clock_ppm = ppm;
	/* the transmitter's bits are longer by ppm: its rate is lower by that (rounded to the nearest Hz) */
	f->rate_hz = (uint32_t)(((uint64_t)rx->cfg.rate_hz * 1000000U + (uint64_t)(1000000 + ppm) / 2U) /
				(uint64_t)(1000000 + ppm));
	f->end_sample = (rx->nin & ~0xFFFFFFFFULL) | t;
	if (f->end_sample > rx->nin) {
		f->end_sample -= 1ULL << 32;
	}
	rx->stats.frames++;
	gfsk_d2_frame_end(&rx->d2, t); /* the samples to the release of the burst are the tail */
	if (!f->crc_ok) {
		rx->stats.crc_bad++;
	}
	rx->state = FLRC_PHY_ST_SEARCH;
	cand_clear(rx);
	gfsk_sync_reset(&rx->sync);
	if (rx->cb != NULL) {
		rx->cb(f, rx->user);
	}
}

static void deliver_live(struct flrc_phy *rx, uint32_t t)
{
	deliver(rx, t, gfsk_d2_cfo_hz(&rx->d2), gfsk_d2_clock_ppm(&rx->d2));
}

/* The frame under way is given up: counted as aborted, back to the search. */
static void drop_frame(struct flrc_phy *rx)
{
	rx->stats.aborted++;
	rx->state = FLRC_PHY_ST_SEARCH;
	cand_clear(rx);
	gfsk_sync_reset(&rx->sync);
}

/*
 * With bits or candidates lost the true frame may be among them (a prefix plus frame larger than
 * the record is a design limit): a frame whose CRC fails is then a false one.
 */
static bool frame_is_false(const struct flrc_phy *rx)
{
	return rx->cfail || (rx->rec_lost && rx->crc_rx != rx->crc_reg);
}

/*
 * The frame that ended with bit @p end - 1 (counted from the record's start, also past its end):
 * the stamp is that of the last bit less the bits after it.
 */
static void deliver_rec(struct flrc_phy *rx, uint32_t end)
{
	if (frame_is_false(rx)) {
		drop_frame(rx);
		return;
	}
	deliver(rx, rx->snap_t - bits_samples(rx, rx->raw_n + rx->raw_over - end), rx->snap_cfo,
		rx->snap_ppm);
}

/* The estimates a late report needs: what the receiver says now (it is reset at the next burst). */
static void snap_estimates(struct flrc_phy *rx)
{
	rx->snap_cfo = gfsk_d2_cfo_hz(&rx->d2);
	rx->snap_ppm = gfsk_d2_clock_ppm(&rx->d2);
}

/* The framer's state for a frame whose sync word ended as @p m says (the bits behind it come next). */
FLRC_PLACE(begin_frame) static void begin_frame(struct flrc_phy *rx, const struct gfsk_sync_match *m)
{
	struct flrc_phy_frame *f = &rx->frame;
	const struct flrc_phy_sync *sy = &rx->cfg.sync[m->slot];

	memset(f, 0, sizeof(*f));
	f->mode = rx->cfg.mode;
	f->sync_slot = m->slot;
	f->sync_err = m->errors;
	f->sync_sample = (rx->nin & ~0xFFFFFFFFULL) | m->t_end;
	if (f->sync_sample > rx->nin) {
		f->sync_sample -= 1ULL << 32;
	}
	rx->slot = m->slot;
	rx->n = 0;
	rx->hdr = 0;
	rx->wh = FLRC_PHY_WHITEN_SEED;
	rx->jidx = rx->marker_len[m->slot];
	rx->dprev = rx->marker_last[m->slot];
	rx->crc_w = (uint8_t)flrc_phy_crc_width(rx->cfg.mode, rx->cfg.crc);
	rx->crc_poly = flrc_phy_crc_poly(rx->cfg.mode, rx->cfg.crc);
	rx->crc_reg = rx->crc_w != 0U ? crc_init(rx->crc_w) : 0U;
	if (is_flrc(&rx->cfg) && sy->len == 4U) { /* the CRC covers the sync word */
		for (unsigned int i = 0; i < 4U; i++) {
			for (int k = 7; k >= 0; k--) {
				crc_feed(rx, (sy->word[i] >> k) & 1U);
			}
		}
	}
	rx->cn = 0;
	rx->clook = 0;
	rx->ctotal = 0;
	rx->cfail = false;
	if (rx->cfg.header) {
		rx->state = FLRC_PHY_ST_HEADER;
		rx->hdr_bits = is_flrc(&rx->cfg) ? 16U : 9U;
		if (rx->cbit != NULL) {
			rx->clook = (uint16_t)coded_of(rx, FEC_LOOK_STEPS - FLRC_FEC_TAIL);
		}
	} else {
		rx->state = FLRC_PHY_ST_PAYLOAD;
		f->len = rx->cfg.length;
		rx->pay_bits = (uint16_t)(8U * rx->cfg.length);
		if (rx->cbit != NULL) {
			rx->cinfo = (uint16_t)(rx->pay_bits + rx->crc_w);
			rx->ctotal = (uint16_t)coded_of(rx, rx->cinfo);
		}
	}
}

/* The record of the bits behind the earliest candidate, for decoding them from another candidate. */
FLRC_PLACE(raw_put) static void raw_put(struct flrc_phy *rx, unsigned int bit)
{
	unsigned int n = rx->raw_n;

	if (n < FLRC_PHY_RAW_BITS) {
		if ((n & 7U) == 0U) {
			rx->raw[n >> 3] = 0;
		}
		rx->raw[n >> 3] |= (uint8_t)(bit << (7U - (n & 7U)));
		rx->raw_n = (uint16_t)(n + 1U);
	} else {
		rx->rec_lost = true;
		rx->raw_over += rx->raw_over != UINT16_MAX ? 1U : 0U;
	}
}

static unsigned int raw_bit(const struct flrc_phy *rx, unsigned int i)
{
	return (rx->raw[i >> 3] >> (7U - (i & 7U))) & 1U;
}

static void raw_set(struct flrc_phy *rx, unsigned int i, unsigned int bit)
{
	rx->raw[i >> 3] = (uint8_t)((rx->raw[i >> 3] & ~(1U << (7U - (i & 7U)))) | (bit << (7U - (i & 7U))));
}

/*
 * Decode the record from candidate @p j; true when a frame came out of it (rx holds it, CRC checked or
 * not, and rx->end is the record bit behind it). Else the bits the frame needs go to cand[j].need.
 */
FLRC_PLACE(replay) static bool replay(struct flrc_phy *rx, unsigned int j)
{
	begin_frame(rx, &rx->cand[j].m);
	for (unsigned int i = rx->cand[j].off; i < rx->raw_n; i++) {
		if (rx_bit(rx, raw_bit(rx, i))) {
			rx->end = (uint16_t)(i + 1U);
			return true;
		}
	}
	if (rx->cbit != NULL) {
		rx->cand[j].need =
			(uint16_t)(rx->cand[j].off + (rx->ctotal != 0U ? rx->ctotal : rx->clook));
		return false;
	}
	rx->cand[j].need = rx->state == FLRC_PHY_ST_HEADER ? (uint16_t)(rx->raw_n + 8U) :
			   (uint16_t)(rx->cand[j].off + (rx->cfg.header ? rx->hdr_bits : 0U) + rx->pay_bits + rx->crc_w);
	return false;
}

enum resolved {
	RES_NONE,  /* nothing to report */
	RES_WAIT,  /* a candidate's frame is not all in the record yet */
	RES_OK,    /* rx holds the frame to report, rx->end its end */
};

/*
 * The first candidate's frame failed its CRC, or was cut off: the other candidates decode the record. The
 * first with a good CRC is the frame; else the first candidate's own frame is reported (bad CRC) if it was
 * complete. Without @p final, a candidate whose frame is not all there yet (it ends earlier than the first's,
 * unless a header gave it a longer length) is waited for (alt_at is the record bit it needs).
 */
FLRC_PLACE(resolve) static enum resolved resolve(struct flrc_phy *rx, bool final)
{
	bool wait = false;

	rx->alt_at = FLRC_PHY_RAW_BITS;
	for (unsigned int j = 1; j < rx->ncand; j++) {
		if (replay(rx, j)) {
			if (rx->crc_rx == rx->crc_reg) {
				return RES_OK;
			}
		} else if (rx->cand[j].need <= FLRC_PHY_RAW_BITS) {
			wait = true;
			rx->alt_at = rx->cand[j].need < rx->alt_at ? rx->cand[j].need : rx->alt_at;
		}
	}
	if (wait && !final) {
		rx->state = FLRC_PHY_ST_ALT;
		return RES_WAIT;
	}
	return replay(rx, 0) ? RES_OK : RES_NONE;
}

/* A frame is complete; @p end is the record bit behind it (candidates: the first one's frame, at @p t). */
FLRC_PLACE(frame_done) static void frame_done(struct flrc_phy *rx, uint32_t t, unsigned int end)
{
	if (!rx->rec) {
		if (frame_is_false(rx)) { /* one candidate left of a list that lost some */
			drop_frame(rx);
			return;
		}
		deliver_live(rx, t);
		return;
	}
	if (rx->ncand > 1U && rx->crc_w != 0U && rx->crc_rx != rx->crc_reg) {
		switch (resolve(rx, false)) {
		case RES_WAIT:
			return;
		case RES_OK:
			end = rx->end;
			break;
		default: /* the record overflowed: replaying the first candidate left a partial frame */
			drop_frame(rx);
			return;
		}
	}
	deliver_rec(rx, end);
}

/* The burst is over (or another begins) with a frame under way. */
FLRC_PLACE(abort_frame) static void abort_frame(struct flrc_phy *rx)
{
	if (rx->rec && rx->ncand > 1U && resolve(rx, true) == RES_OK) {
		deliver_rec(rx, rx->end);
		return;
	}
	drop_frame(rx);
}

/*
 * Start the frame behind match @p m (@p t: stamp of the symbol being processed). Behind candidates
 * (rx->ncand) the bits since the match come from the record (they can be more than the symbol
 * history holds, and the record is kept for the other candidates), else from the history. Returns
 * true when the match was rejected (more errors than the tolerance after the offset fit): the
 * receiver is then as before the call (offset, lock, re-decision) and the caller may try another
 * match. The frame's sync_err and sync_mask are those of the search, from before the fit.
 */
FLRC_PLACE(start_frame)
static bool start_frame(struct flrc_phy *rx, const struct gfsk_sync_match *m, uint32_t t)
{
	const bool recorded = rx->ncand != 0U;
	unsigned int plen = rx->pat_len[m->slot];
	uint32_t lag = (uint32_t)(rx->sync.count - (m->bit_pos + plen));
	bool fitted;
	const int32_t cfo_before = gfsk_d2_cfo_hz(&rx->d2);
	const bool locked_before = gfsk_d2_cfo_locked(&rx->d2);
	const bool recheck_before = rx->recheck;

	if (lag > 63U && !recorded) {
		rx->stats.aborted++;
		return false;
	}
	/*
	 * The acquisition's carrier offset estimate sums the products of d over about 20 symbols after the
	 * trigger: a short AGC preamble (8 to 16 bits) ends inside them, and the marker's data biases the
	 * sum by up to Rb / 8. The marker and sync word are known, so the offset left is fitted to them now
	 * (gfsk_d2_refine_cfo(), data aided) and applied before the header is decoded. The tracking loop
	 * does not follow the carrier: the offset stays what it is here until the next burst.
	 */
	fitted = refine_cfo(rx, m->slot, lag);
	if (m->errors > rx->tol[m->slot] && !(fitted && sync_confirmed(rx, m->slot, lag))) {
		if (fitted) {
			gfsk_d2_restore_cfo(&rx->d2, cfo_before, locked_before);
			rx->recheck = recheck_before;
		}
		rx->stats.sync_rejected++;
		return true;
	}
	rx->stats.syncs++;
	rx->power_cdb = gfsk_d2_power_db(&rx->d2);
	if (rx->power_cdb != INT32_MIN) { /* no power stays no power */
		rx->power_cdb += 602 * (int32_t)rx->cfg.in_shift; /* 6.02 dB per bit */
	}
	snap_estimates(rx);
	begin_frame(rx, m);
	if (!recorded &&
	    lag + plen <= 64U) { /* the decisions the match was found on, against its pattern */
		rx->frame.sync_mask = ((rx->sync.reg >> (64U - lag - plen)) ^ rx->pat[m->slot]) &
				      (plen < 64U ? (1ULL << plen) - 1ULL : ~0ULL);
	}
	/* The bits that came in while the search settled on the best of its run (and waited for the candidates). */
	for (uint32_t i = lag; i > 0U; i--) { /* i - 1 symbols back from the newest */
		unsigned int idx = recorded ? (unsigned int)rx->raw_n - i : 0U;
		unsigned int bit = recorded ? raw_bit(rx, idx) :
				   (unsigned int)(rx->sync.reg >> (63U - (i - 1U))) & 1U;
		int redone = rx->recheck ? gfsk_d2_ring_sym(&rx->d2, rx->blk_ns - 1U - rx->blk_k + (i - 1U), NULL) : -1;

		if (redone >= 0) { /* decided again with the refined offset (and before the invert) */
			bit = (unsigned int)redone ^ (rx->cfg.invert ? 1U : 0U);
			if (recorded) {
				raw_set(rx, idx, bit);
			}
		}
		if (rx_bit(rx, bit)) {
			/* t is that of the newest symbol; the frame ended i - 1 bits before it */
			frame_done(rx, t - bits_samples(rx, i - 1U), rx->raw_n - (i - 1U));
			if (rx->state == FLRC_PHY_ST_SEARCH) {
				return false;
			}
			break; /* waiting for the candidates: the rest of the bits is in the record */
		}
	}
	return false;
}

static void new_burst(struct flrc_phy *rx)
{
	if (rx->state != FLRC_PHY_ST_SEARCH) {
		abort_frame(rx);
	}
	rx->state = FLRC_PHY_ST_SEARCH;
	cand_clear(rx);
	gfsk_sync_reset(&rx->sync);
}

/*
 * The acquisition has just settled the carrier offset, about 20 symbols into the burst: the symbols
 * the sync search saw before were decided with the nominal one (up to a quarter turn off at 12 % of
 * the bit rate, which costs the first bits of a short preamble's marker). Decide them again from
 * the receiver's ring of phase steps and run the search over them anew.
 */
FLRC_PLACE(resync) static void resync(struct flrc_phy *rx)
{
	uint32_t t[64];
	uint32_t m = rx->sync.count < 64U ? (uint32_t)rx->sync.count : 64U;
	uint32_t after = rx->blk_ns - 1U - rx->blk_k;

	for (uint32_t j = 0; j < m; j++) {
		t[j] = rx->sync.tt[(rx->sync.head - m + j) & 63U];
	}
	gfsk_sync_reset(&rx->sync);
	cand_clear(rx);
	for (uint32_t j = 0; j < m; j++) {
		int16_t soft;
		int bit = gfsk_d2_ring_sym(&rx->d2, after + m - j, &soft);

		if (bit < 0) {
			return; /* no ring for this detector: the search starts over from here */
		}
		if (rx->cfg.invert) {
			bit ^= 1;
			soft = (int16_t)-soft;
		}
		(void)gfsk_sync_push_soft(&rx->sync, (uint8_t)bit, soft, t[j]);
	}
}

/* ------------------------------------------------------------------ sync candidates */

FLRC_PLACE(cand_end) static uint64_t cand_end(const struct flrc_phy *rx, const struct gfsk_sync_match *m)
{
	return m->bit_pos + rx->pat_len[m->slot];
}

/* A match is better with fewer errors, then a higher score. */
FLRC_PLACE(match_better) static bool match_better(const struct gfsk_sync_match *a, const struct gfsk_sync_match *b)
{
	return a->errors < b->errors || (a->errors == b->errors && a->score > b->score);
}

/*
 * Keep a candidate. The first one starts the record of the bits behind its end (from the symbol history) and
 * holds the acquisition (the frame is near). When the list is full the newest goes (the one the judging prefers
 * stays the newest): the earlier ones stay, among them the true end when at most FLRC_PHY_CANDS - 2 matches
 * precede it (a preamble of 32 bits makes 14 for the shortest pattern).
 */
FLRC_PLACE(cand_add) static void cand_add(struct flrc_phy *rx, const struct gfsk_sync_match *m)
{
	uint64_t end = cand_end(rx, m);
	unsigned int at = rx->ncand;

	for (unsigned int i = 0; i < rx->ncand; i++) {
		if (rx->cand[i].m.slot == m->slot && rx->cand[i].m.bit_pos == m->bit_pos) {
			return;
		}
	}
	if (rx->ncand == 0U) {
		uint32_t lag = (uint32_t)(rx->sync.count - end);

		if (lag > 63U) {
			return;
		}
		gfsk_d2_hold(&rx->d2);
		rx->raw_end = end;
		rx->raw_n = 0;
		rx->raw_over = 0;
		rx->rec_lost = false;
		rx->rec = true;
		for (uint32_t i = lag; i > 0U; i--) {
			raw_put(rx, (unsigned int)(rx->sync.reg >> (63U - (i - 1U))) & 1U);
		}
	} else if (end < rx->raw_end || end - rx->raw_end >= FLRC_PHY_RAW_BITS) {
		return; /* another slot's, from before the record */
	}
	if (at == FLRC_PHY_CANDS) { /* the newest one makes room for a newer one (the earlier ones stay) */
		rx->rec_lost = true; /* a candidate is lost: the true one may be it */
		at = 0;
		for (unsigned int i = 1; i < FLRC_PHY_CANDS; i++) {
			if (cand_end(rx, &rx->cand[i].m) > cand_end(rx, &rx->cand[at].m)) {
				at = i;
			}
		}
		if (cand_end(rx, &rx->cand[at].m) > end) {
			return; /* older than all that are kept: not the newest */
		}
	} else {
		rx->ncand++;
	}
	rx->cand[at].m = *m;
	rx->cand[at].off = (uint16_t)(end - rx->raw_end);
}

/*
 * Is the header behind the candidate whose frame starts at record bit @p off one a transmitter sends? FLRC:
 * the nine RFU bits zero, the length 1 to 127; GFSK: the zero bit zero and the length not 0. The bits
 * go through the framer's own decoding, which leaves rx in the search state again.
 */
FLRC_PLACE(hdr_plausible) static bool hdr_plausible(struct flrc_phy *rx, const struct gfsk_sync_match *m, unsigned int off)
{
	unsigned int hb = is_flrc(&rx->cfg) ? 16U : 9U;
	unsigned int h;

	begin_frame(rx, m);
	if (rx->coded && rx->cbit != NULL) { /* the header's code bits give it through the open decode */
		for (unsigned int k = 0; k < rx->clook && rx->ctotal == 0U; k++) {
			(void)rx_bit(rx, raw_bit(rx, off + k));
		}
		h = 0;
		for (unsigned int k = 0; k < hb && rx->ctotal != 0U; k++) {
			h = (h << 1) | rx->cbit[FEC_BITS_BYTES + k];
		}
		rx->state = FLRC_PHY_ST_SEARCH;
		return h != 0U && h <= FLRC_MAX_LEN;
	}
	for (unsigned int k = 0; k < hb; k++) {
		(void)rx_bit(rx, raw_bit(rx, off + k));
	}
	h = rx->frame.header;
	rx->state = FLRC_PHY_ST_SEARCH;
	return is_flrc(&rx->cfg) ? (h != 0U && h <= FLRC_MAX_LEN) : ((h & 1U) == 0U && (h >> 1) != 0U);
}

/*
 * The candidates are judged: those whose bits are not all there, or (with a header) with an implausible
 * header go; the newest of the rest starts the frame (the old rule: the last match of the preamble's
 * alternation), and with a CRC the others stay for resolve(), which decodes the record of the bits again
 * from them if the CRC of the first fails.
 */
FLRC_PLACE(judge_cands) static void judge_cands(struct flrc_phy *rx, uint32_t t)
{
	struct flrc_phy_cand tmp[FLRC_PHY_CANDS];
	unsigned int n = 0, need = rx->cfg.header ? (is_flrc(&rx->cfg) ? 16U : 9U) : 1U;

	if (rx->coded && rx->cbit != NULL && rx->cfg.header) { /* the header's code bits plus the look ahead */
		need = coded_of(rx, FEC_LOOK_STEPS - FLRC_FEC_TAIL);
	}
	for (unsigned int i = 0; i < rx->ncand; i++) {
		uint64_t end = cand_end(rx, &rx->cand[i].m);
		unsigned int at = n;

		if (rx->cand[i].off + need > rx->raw_n ||
		    (rx->cfg.header && !hdr_plausible(rx, &rx->cand[i].m, rx->cand[i].off))) {
			continue;
		}
		while (at > 0U && cand_end(rx, &tmp[at - 1U].m) < end) { /* newest first */
			tmp[at] = tmp[at - 1U];
			at--;
		}
		tmp[at] = rx->cand[i];
		n++;
	}
	if (n == 0U) {
		cand_clear(rx);
		return;
	}
	memcpy(rx->cand, tmp, n * sizeof(tmp[0]));
	rx->snap_t = t;
	do { /* the next candidate when the sync confirmation rejects one */
		rx->ncand = (uint8_t)n; /* start_frame() reads the record from the candidates on */
		rx->rec = n > 1U && flrc_phy_crc_width(rx->cfg.mode, rx->cfg.crc) != 0U;
		if (!start_frame(rx, &rx->cand[0].m, t)) {
			break;
		}
		n--;
		memmove(&rx->cand[0], &rx->cand[1], n * sizeof(rx->cand[0]));
	} while (n != 0U);
	if (rx->state != FLRC_PHY_ST_SEARCH) {
		struct gfsk_sync_match m;

		while (gfsk_sync_take(&rx->sync, &m)) {
		}
		if (!rx->rec) {
			rx->ncand = 0;
		}
	} else {
		cand_clear(rx);
	}
}

/* Start the frame of the best of @p n matches; when the sync confirmation rejects it, of the next
 * best. */
FLRC_PLACE(start_best_match)
static void start_best_match(struct flrc_phy *rx, struct gfsk_sync_match *found, unsigned int n,
			     uint32_t t)
{
	while (n != 0U) {
		unsigned int best = 0;

		for (unsigned int i = 1; i < n; i++) {
			best = match_better(&found[i], &found[best]) ? i : best;
		}
		if (!start_frame(rx, &found[best], t)) {
			return;
		}
		found[best] = found[--n];
	}
}

/*
 * Matches of the sync search. A match of a word that does not lie near the preamble starts the frame at
 * once (the usual case; of several the one with the fewest errors); every other match is a candidate, and
 * the candidates are judged when no newer one has come for rx->cand_wait bits (@p force: now, the burst
 * is over, and a word that is not near is not a frame any more).
 */
FLRC_PLACE(search_step) static void search_step(struct flrc_phy *rx, uint32_t t, bool force)
{
	struct gfsk_sync_match m, found[GFSK_SYNC_QUEUE];
	unsigned int nfound = 0;

	if (force) {
		(void)gfsk_sync_flush(&rx->sync);
	}
	while (gfsk_sync_take(&rx->sync, &m)) {
		if (rx->ncand == 0U && !rx->near[m.slot]) {
			if (!force && nfound < GFSK_SYNC_QUEUE) {
				found[nfound++] = m;
			}
			continue;
		}
		cand_add(rx, &m);
	}
	if (nfound != 0U && rx->ncand == 0U) {
		start_best_match(rx, found, nfound, t);
		return;
	}
	for (unsigned int i = 0; i < nfound; i++) {
		cand_add(rx, &found[i]);
	}
	if (rx->ncand != 0U) {
		uint64_t newest = 0;

		for (unsigned int i = 0; i < rx->ncand; i++) {
			uint64_t end = cand_end(rx, &rx->cand[i].m);

			newest = end > newest ? end : newest;
		}
		if (force || rx->sync.count - newest >= rx->cand_wait) {
			judge_cands(rx, t);
		}
	}
}

/* A symbol while the other candidates' frames are waited for (the bit is in the record). */
FLRC_HOT(alt_symbol) static void alt_symbol(struct flrc_phy *rx)
{
	if (rx->raw_n >= rx->alt_at) {
		enum resolved r = resolve(rx, false);

		if (r == RES_OK) {
			deliver_rec(rx, rx->end);
		} else if (r == RES_NONE) {
			abort_frame(rx);
		}
	}
	if (rx->state == FLRC_PHY_ST_ALT && rx->raw_n >= FLRC_PHY_RAW_BITS) {
		abort_frame(rx);
	}
}

FLRC_HOT(on_symbol) static void on_symbol(struct flrc_phy *rx, const struct gfsk_d2_sym *s)
{
	unsigned int bit = s->bit ^ (rx->cfg.invert ? 1U : 0U);
	int16_t soft = rx->cfg.invert ? (int16_t)-s->soft : s->soft;

	FLRC_PROF_BEGIN(t_sym);

	if ((s->flags & GFSK_D2_SYM_FIRST) != 0U) { /* exact burst boundary, wherever it falls in the block */
		new_burst(rx);
	}
	if ((s->flags & GFSK_D2_SYM_RETUNE) != 0U && rx->state == FLRC_PHY_ST_SEARCH) {
		resync(rx);
	}

	if (rx->state != FLRC_PHY_ST_SEARCH) {
		if (rx->rec) { /* candidates are left: keep the bits for them */
			raw_put(rx, bit);
			rx->snap_t = s->t;
			if (rx->state == FLRC_PHY_ST_ALT) {
				alt_symbol(rx);
				FLRC_PROF_END(t_sym, FLRC_PROF_ON_SYMBOL);
				return;
			}
		}
		FLRC_PROF_BEGIN(t_bit);
		const bool done = rx_bit(rx, bit);

		FLRC_PROF_END(t_bit, FLRC_PROF_RX_BIT);
		if (done) {
			frame_done(rx, s->t, (unsigned int)rx->raw_n + rx->raw_over);
		}
		FLRC_PROF_END(t_sym, FLRC_PROF_ON_SYMBOL);
		return;
	}
	FLRC_PROF_BEGIN(t_push);
	(void)gfsk_sync_push_soft(&rx->sync, (uint8_t)bit, soft, s->t);
	FLRC_PROF_END(t_push, FLRC_PROF_SYNC_PUSH);
	if (rx->sync.nready != 0U || rx->ncand != 0U) {
		if (rx->rec) { /* the candidates wait for later ones: keep the bits behind them */
			raw_put(rx, bit);
			if (rx->raw_n >= FLRC_PHY_RAW_BITS) { /* an alternation as long as the record */
				rx->stats.aborted++;
				cand_clear(rx);
				gfsk_sync_reset(&rx->sync);
				FLRC_PROF_END(t_sym, FLRC_PROF_ON_SYMBOL);
				return;
			}
		}
		FLRC_PROF_BEGIN(t_search);
		search_step(rx, s->t, false);
		FLRC_PROF_END(t_search, FLRC_PROF_SEARCH);
	}
	FLRC_PROF_END(t_sym, FLRC_PROF_ON_SYMBOL);
}

/* One block of n samples (already planar in bi/bq) through the receiver and the framer. */
FLRC_HOT(run_block) static void run_block(struct flrc_phy *rx, size_t n)
{
	size_t ns;

	rx->nin += n;
	if (rx->rec) { /* the estimates of a frame reported from the record (see deliver()) */
		snap_estimates(rx);
	}
	ns = gfsk_d2_push(&rx->d2, rx->bi, rx->bq, n, rx->sym, FLRC_PHY_SYM_CAP);
	rx->stats.dropped_syms = rx->drop_syms_acc + gfsk_d2_dropped(&rx->d2);
	rx->blk_ns = (uint32_t)ns;
	for (size_t k = 0; k < ns; k++) {
		rx->blk_k = (uint32_t)k;
		on_symbol(rx, &rx->sym[k]);
		if (rx->recheck) { /* the offset changed: the rest of the block is decided again */
			for (size_t j = k + 1U; j < ns; j++) {
				int redone = gfsk_d2_ring_sym(&rx->d2, (uint32_t)(ns - 1U - j), NULL);

				if (redone >= 0) {
					rx->sym[j].bit = (uint8_t)redone;
				}
			}
			rx->recheck = false;
		}
	}
	if (rx->d2.state == GFSK_D2_IDLE) {
		if (rx->state != FLRC_PHY_ST_SEARCH) {
			abort_frame(rx);
		} else if (rx->near_any && rx->sync.count != 0U) {
			/* The burst is over: candidates still waiting for later ones are judged now. */
			rx->blk_ns = 1U;
			rx->blk_k = 0U;
			search_step(rx, (uint32_t)rx->nin, true);
			if (rx->state != FLRC_PHY_ST_SEARCH) { /* the frame the judging started is cut off */
				abort_frame(rx);
			} else {
				cand_clear(rx);
				gfsk_sync_reset(&rx->sync);
			}
		}
	}
}

/*
 * Samples go through the receiver in blocks of FLRC_PHY_BLK counted from the reset, whatever the size
 * of the calls, so the result does not depend on how the stream was cut.
 */
FLRC_HOT(stage) static void stage(struct flrc_phy *rx, const int16_t *iq, size_t n)
{
	FLRC_PROF_BEGIN(t_stage);
	for (size_t k = 0; k < n; k++) {
		rx->bi[rx->nstage] = (int16_t)(iq[2U * k] >> rx->cfg.in_shift);
		rx->bq[rx->nstage] = (int16_t)(iq[2U * k + 1U] >> rx->cfg.in_shift);
		if (++rx->nstage == FLRC_PHY_BLK) {
			rx->nstage = 0;
			run_block(rx, FLRC_PHY_BLK);
		}
	}
	FLRC_PROF_END(t_stage, FLRC_PROF_STAGE);
}

FLRC_PLACE(flrc_phy_feed) void flrc_phy_feed(struct flrc_phy *rx, const int16_t *iq, size_t n)
{
	stage(rx, iq, n);
}

uint32_t flrc_phy_fe_produce(struct flrc_phy *rx, const int16_t *iq, uint32_t n)
{
	struct flrc_phy_ring *r = rx->ring;
	uint32_t wr = r->wr; /* the producer's own */
	uint32_t room, take;

	if (r->iq == NULL) {
		__atomic_store_n(&r->dropped, r->dropped + n, __ATOMIC_RELEASE); /* the producer's own: no RMW */
		return 0;
	}
	room = (r->mask + 1U) - (wr - __atomic_load_n(&r->rd, __ATOMIC_ACQUIRE));
	take = n < room ? n : room;
	FLRC_PROF_BEGIN(t_copy);
	for (uint32_t k = 0; k < take; k++) {
		uint32_t at = (wr + k) & r->mask;

		r->iq[2U * at] = iq[2U * k];
		r->iq[2U * at + 1U] = iq[2U * k + 1U];
	}
	FLRC_PROF_END(t_copy, FLRC_PROF_FE_PRODUCE);
	__atomic_store_n(&r->wr, wr + take, __ATOMIC_RELEASE);
	if (take != n) {
		__atomic_store_n(&r->dropped, r->dropped + (n - take), __ATOMIC_RELEASE);
	}
	return take;
}

size_t flrc_phy_ingest(struct flrc_phy *rx, const int16_t *iq, size_t n)
{
	return flrc_phy_fe_produce(rx, iq, (uint32_t)n);
}

uint32_t flrc_phy_fe_avail(const struct flrc_phy *rx)
{
	return __atomic_load_n(&rx->ring->wr, __ATOMIC_ACQUIRE) - rx->ring->rd;
}

/* One block (up to FLRC_PHY_BLK samples) of the ring. */
FLRC_HOT(take_block) static uint32_t take_block(struct flrc_phy *rx, uint32_t max)
{
	struct flrc_phy_ring *r = rx->ring;
	uint32_t rd = r->rd; /* the consumer's own */
	uint32_t c = flrc_phy_fe_avail(rx);

	c = c < FLRC_PHY_BLK ? c : FLRC_PHY_BLK;
	c = c < max ? c : max;
	/* The block may wrap the ring: stage it in at most two pieces. */
	for (uint32_t left = c; left != 0U;) {
		uint32_t at = rd & r->mask;
		uint32_t run = r->mask + 1U - at < left ? r->mask + 1U - at : left;

		stage(rx, &r->iq[2U * at], run);
		rd += run;
		left -= run;
	}
	__atomic_store_n(&r->rd, rd, __ATOMIC_RELEASE);
	rx->stats.overrun = __atomic_load_n(&r->dropped, __ATOMIC_ACQUIRE) - rx->drop_base;
	return c;
}

size_t flrc_phy_pump(struct flrc_phy *rx, size_t max)
{
	size_t done = 0;

	while (done < max) {
		uint32_t c = take_block(rx, (uint32_t)(max - done < FLRC_PHY_BLK ? max - done : FLRC_PHY_BLK));

		if (c == 0U) {
			break;
		}
		done += c;
		if (rx->yield != NULL) {
			rx->yield(rx->yield_ctx);
		}
	}
	return done;
}

bool flrc_phy_work(struct flrc_phy *rx)
{
	(void)take_block(rx, FLRC_PHY_BLK);
	return flrc_phy_fe_avail(rx) != 0U;
}

void flrc_phy_set_yield(struct flrc_phy *rx, void (*fn)(void *ctx), void *ctx)
{
	rx->yield = fn;
	rx->yield_ctx = ctx;
}

int flrc_phy_fe_attach(struct flrc_phy *rx, struct flrc_phy_ring *ring, int16_t *iq, uint32_t cap)
{
	if (iq == NULL || ring == NULL || cap == 0U || (cap & (cap - 1U)) != 0U || cap > FLRC_RING_MAX) {
		return -EINVAL;
	}
	ring->iq = iq;
	ring->mask = cap - 1U;
	ring->wr = ring->rd = ring->dropped = 0;
	rx->ring = ring;
	flrc_phy_reset(rx);
	return 0;
}

void flrc_phy_fe_detach(struct flrc_phy *rx)
{
	rx->ring = &rx->ring_own;
	flrc_phy_reset(rx);
}

int32_t flrc_phy_slack(const struct flrc_phy *rx)
{
	return rx->ring->iq == NULL ? 0 : (int32_t)(rx->ring->mask + 1U - flrc_phy_fe_avail(rx));
}

bool flrc_phy_in_burst(const struct flrc_phy *rx)
{
	return rx->d2.state != GFSK_D2_IDLE;
}

void flrc_phy_flush(struct flrc_phy *rx)
{
	static const int16_t zero[2U * FLRC_PHY_BLK];
	size_t left = (size_t)TAIL_SYMS * rx->cfg.fs_hz / rx->cfg.rate_hz + FLRC_PHY_BLK;

	/* what the ring holds now: a producer that goes on does not keep this from returning */
	for (uint32_t todo = flrc_phy_fe_avail(rx); todo != 0U;) {
		uint32_t got = take_block(rx, todo);

		if (got == 0U) {
			break;
		}
		todo -= got;
	}
	for (; left > 0U; left -= left < FLRC_PHY_BLK ? left : FLRC_PHY_BLK) {
		stage(rx, zero, left < FLRC_PHY_BLK ? left : FLRC_PHY_BLK);
	}
	if (rx->state != FLRC_PHY_ST_SEARCH) {
		abort_frame(rx); /* the candidates may still hold the frame */
	}
	/*
	 * The zeros pulled the noise floor of the power trigger down to nothing (and nothing after
	 * them is a noise level), so the receiver starts over: sample 0 of a new stream, the floor
	 * learned again from the first symbols. The statistics stay.
	 */
	rx->drop_syms_acc += gfsk_d2_dropped(&rx->d2);
	rx->stats.dropped_syms = rx->drop_syms_acc;
	gfsk_d2_reset(&rx->d2);
	gfsk_sync_reset(&rx->sync);
	cand_clear(rx);
	rx->nin = 0;
	rx->nstage = 0;
	rx->state = FLRC_PHY_ST_SEARCH;
}

struct collect {
	struct flrc_phy_frame *out;
	size_t max, n;
	flrc_phy_frame_cb_t cb;
	void *user;
};

static void collect_cb(const struct flrc_phy_frame *f, void *user)
{
	struct collect *c = user;

	if (c->n < c->max) {
		c->out[c->n] = *f;
	}
	c->n++;
}

size_t flrc_phy_decode_buffer(struct flrc_phy *rx, const int16_t *iq, size_t n, size_t block,
			      struct flrc_phy_frame *out, size_t max)
{
	struct collect c = {.out = out, .max = max, .cb = rx->cb, .user = rx->user};

	rx->cb = collect_cb;
	rx->user = &c;
	flrc_phy_reset(rx);
	if (block == 0U) {
		block = n;
	}
	for (size_t at = 0; at < n; at += block) {
		flrc_phy_feed(rx, &iq[2U * at], n - at < block ? n - at : block);
	}
	flrc_phy_flush(rx);
	rx->cb = c.cb;
	rx->user = c.user;
	return c.n < max ? c.n : max;
}
