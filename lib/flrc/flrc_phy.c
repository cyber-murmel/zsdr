/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Soft FLRC and SX1280 GFSK framers, see include/zsdr/flrc_phy.h. The modem is lib/gfsk's 2 samples
 * per symbol receiver and sync word search; this file is the sync patterns, the framing state
 * machine (header, payload, CRC, whitening, MSK precoding) and the per frame report.
 */

#include <zsdr/flrc_phy.h>

#include <errno.h>
#include <string.h>

#define FLRC_PRE      0x1E4D25UL /* the fixed 21 bit preamble, MSB first */
#define FLRC_PRE_BITS 21U
#define FLRC_ALT      1U         /* the measured alternation phase of the MSK precoding */
#define FLRC_MAX_LEN  127U
#define GFSK_PRE_TAIL 4U         /* preamble bits (0101) a short GFSK sync pattern starts with */
#define GFSK_LONG_SYNC 3U        /* sync bytes from which the pattern is the sync word alone */
#define DEFAULT_TRIG_DB 5U
#define DEFAULT_DC_SHIFT 14U
#define TAIL_SYMS     24U        /* silence flrc_phy_flush() pushes through */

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

int flrc_phy_cfg_check(const struct flrc_phy_cfg *cfg)
{
	unsigned int used = 0;

	if (cfg->mode > FLRC_PHY_MODE_GFSK) {
		return -EINVAL;
	}
	if (is_flrc(cfg) && cfg->cr != FLRC_PHY_CR_1) {
		return cfg->cr <= FLRC_PHY_CR_1_2 ? -ENOTSUP : -EINVAL;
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

static void setup_sync(struct flrc_phy *rx)
{
	bool any = false;

	gfsk_sync_init(&rx->sync);
	for (unsigned int s = 0; s < FLRC_PHY_SYNC_SLOTS; s++) {
		const struct flrc_phy_sync *sy = &rx->cfg.sync[s];

		if (sy->len == 0U) {
			continue;
		}
		any = true;
		build_pattern(rx, s, sy);
		(void)gfsk_sync_set(&rx->sync, s, rx->pat[s], rx->pat_len[s], rx->cfg.sync_tol);
	}
	if (!any) { /* FLRC with the sync word off: the preamble alone */
		struct flrc_phy_sync none = {0};

		build_pattern(rx, 0, &none);
		(void)gfsk_sync_set(&rx->sync, 0, rx->pat[0], rx->pat_len[0], rx->cfg.sync_tol);
	}
}

static void d2_cfg(const struct flrc_phy_cfg *cfg, struct gfsk_d2_cfg *dc)
{
	memset(dc, 0, sizeof(*dc));
	dc->in_rate_hz = cfg->fs_hz;
	dc->bit_rate_hz = cfg->rate_hz;
	dc->if_hz = cfg->if_hz;
	dc->cfo_hz = cfg->cfo_prior_hz;
	dc->bt_q8 = cfg->bt_q8;
	dc->h_q12 = cfg->h_q12;
	dc->dc_shift = cfg->dc_shift != 0U ? cfg->dc_shift : (cfg->if_hz == 0 ? DEFAULT_DC_SHIFT : 0U);
	dc->trig_db = cfg->trig_db != 0U ? cfg->trig_db : DEFAULT_TRIG_DB;
}

static size_t sym_bytes(void)
{
	return FLRC_PHY_SYM_CAP * sizeof(struct gfsk_d2_sym);
}

size_t flrc_phy_mem_size(const struct flrc_phy_cfg *cfg)
{
	if (flrc_phy_cfg_check(cfg) != 0) {
		return 0;
	}
	return sym_bytes() + (size_t)cfg->ring_samples * 2U * sizeof(int16_t);
}

int flrc_phy_init(struct flrc_phy *rx, const struct flrc_phy_cfg *cfg, void *mem, size_t mem_size,
		  flrc_phy_frame_cb_t cb, void *user)
{
	struct gfsk_d2_cfg dc;
	int ret = flrc_phy_cfg_check(cfg);

	if (ret != 0) {
		return ret;
	}
	if (mem == NULL || ((uintptr_t)mem & 3U) != 0U || mem_size < flrc_phy_mem_size(cfg)) {
		return -EINVAL;
	}
	memset(rx, 0, sizeof(*rx));
	rx->cfg = *cfg;
	rx->cb = cb;
	rx->user = user;
	rx->sym = (struct gfsk_d2_sym *)mem;
	rx->ring = (int16_t *)((uint8_t *)mem + sym_bytes());
	rx->ring_cap = cfg->ring_samples;
	d2_cfg(cfg, &dc);
	if (gfsk_d2_init(&rx->d2, &dc) != 0) {
		return -EINVAL;
	}
	setup_sync(rx);
	flrc_phy_reset(rx);
	return 0;
}

void flrc_phy_reset(struct flrc_phy *rx)
{
	gfsk_d2_reset(&rx->d2);
	gfsk_sync_reset(&rx->sync);
	memset(&rx->stats, 0, sizeof(rx->stats));
	rx->nin = 0;
	rx->nstage = 0;
	rx->state = FLRC_PHY_ST_SEARCH;
	rx->ring_rd = rx->ring_wr = rx->ring_fill = 0;
}

static void frame_done(struct flrc_phy *rx, const struct gfsk_d2_sym *last)
{
	struct flrc_phy_frame *f = &rx->frame;
	int32_t ppm = gfsk_d2_clock_ppm(&rx->d2);

	f->crc_present = rx->crc_w != 0U;
	f->crc_rx = rx->crc_rx;
	f->crc_calc = rx->crc_reg;
	f->crc_ok = !f->crc_present || f->crc_rx == f->crc_calc;
	f->power_cdb = rx->power_cdb;
	f->cfo_hz = gfsk_d2_cfo_hz(&rx->d2);
	f->clock_ppm = ppm;
	f->rate_hz = (uint32_t)(((uint64_t)rx->cfg.rate_hz * 1000000U) / (uint64_t)(1000000 + ppm));
	f->end_sample = (rx->nin & ~0xFFFFFFFFULL) | last->t;
	if (f->end_sample > rx->nin) {
		f->end_sample -= 1ULL << 32;
	}
	rx->stats.frames++;
	if (!f->crc_ok) {
		rx->stats.crc_bad++;
	}
	rx->state = FLRC_PHY_ST_SEARCH;
	gfsk_sync_reset(&rx->sync);
	if (rx->cb != NULL) {
		rx->cb(f, rx->user);
	}
}

static void crc_feed(struct flrc_phy *rx, unsigned int bit)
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
static bool field_bit(struct flrc_phy *rx, unsigned int d)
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

/* One decided bit (after the invert) of the stream behind the sync word. */
static bool rx_bit(struct flrc_phy *rx, unsigned int bit)
{
	unsigned int d = bit;

	if (is_flrc(&rx->cfg)) {
		d = rx->dprev ^ bit ^ ((rx->jidx + FLRC_ALT) & 1U);
		rx->dprev = (uint8_t)d;
		rx->jidx++;
	} else if (rx->cfg.whiten) {
		d ^= flrc_phy_whiten_next(&rx->wh);
	}
	return field_bit(rx, d);
}

static void start_frame(struct flrc_phy *rx, const struct gfsk_sync_match *m, const struct gfsk_d2_sym *cur)
{
	struct flrc_phy_frame *f = &rx->frame;
	unsigned int plen = rx->pat_len[m->slot];
	uint32_t lag = (uint32_t)(rx->sync.count - (m->bit_pos + plen));
	const struct flrc_phy_sync *sy = &rx->cfg.sync[m->slot];

	rx->stats.syncs++;
	if (lag > 63U) {
		rx->stats.aborted++;
		return;
	}
	memset(f, 0, sizeof(*f));
	f->mode = rx->cfg.mode;
	f->sync_slot = m->slot;
	f->sync_err = m->errors;
	f->sync_sample = (rx->nin & ~0xFFFFFFFFULL) | m->t_end;
	if (f->sync_sample > rx->nin) {
		f->sync_sample -= 1ULL << 32;
	}
	/* Not gfsk_d2_refine_cfo(): measured after the trigger's acquisition it adds about +1.5 to +2 % of the
	 * bit rate (the sync word falls into the timing loop's settling), the acquisition's estimate is
	 * within 1 % and the tracking loop keeps it. */
	rx->power_cdb = gfsk_d2_power_db(&rx->d2);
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
	if (rx->cfg.header) {
		rx->state = FLRC_PHY_ST_HEADER;
		rx->hdr_bits = is_flrc(&rx->cfg) ? 16U : 9U;
	} else {
		rx->state = FLRC_PHY_ST_PAYLOAD;
		f->len = rx->cfg.length;
		rx->pay_bits = (uint16_t)(8U * rx->cfg.length);
	}
	/* The bits that came in while the search settled on the best of its run. */
	for (uint32_t i = lag; i > 0U; i--) {
		unsigned int bit = (unsigned int)(rx->sync.reg >> (63U - (i - 1U))) & 1U;

		if (rx_bit(rx, bit)) {
			frame_done(rx, cur);
			return;
		}
	}
}

static void new_burst(struct flrc_phy *rx)
{
	if (rx->state != FLRC_PHY_ST_SEARCH) {
		rx->stats.aborted++;
	}
	rx->state = FLRC_PHY_ST_SEARCH;
	gfsk_sync_reset(&rx->sync);
}

static void on_symbol(struct flrc_phy *rx, const struct gfsk_d2_sym *s)
{
	unsigned int bit = s->bit ^ (rx->cfg.invert ? 1U : 0U);
	int16_t soft = rx->cfg.invert ? (int16_t)-s->soft : s->soft;

	if (rx->state != FLRC_PHY_ST_SEARCH) {
		if (rx_bit(rx, bit)) {
			frame_done(rx, s);
		}
		return;
	}
	(void)gfsk_sync_push_soft(&rx->sync, (uint8_t)bit, soft, s->t);
	if (rx->sync.nready != 0U) {
		struct gfsk_sync_match m;

		(void)gfsk_sync_take(&rx->sync, &m);
		start_frame(rx, &m, s);
		if (rx->state == FLRC_PHY_ST_SEARCH) { /* a frame that ended inside the replay reset the search */
			return;
		}
		/* A second match at the same time (another slot) is the same frame: drop it. */
		while (gfsk_sync_take(&rx->sync, &m)) {
		}
	}
}

/* One block of n samples (already planar in bi/bq) through the receiver and the framer. */
static void run_block(struct flrc_phy *rx, size_t n)
{
	bool idle = rx->d2.state == GFSK_D2_IDLE;
	size_t ns;

	rx->nin += n;
	ns = gfsk_d2_push(&rx->d2, rx->bi, rx->bq, n, rx->sym, FLRC_PHY_SYM_CAP);
	rx->stats.dropped_syms = gfsk_d2_dropped(&rx->d2);
	if (ns != 0U && idle) {
		new_burst(rx);
	}
	for (size_t k = 0; k < ns; k++) {
		on_symbol(rx, &rx->sym[k]);
	}
	if (rx->state != FLRC_PHY_ST_SEARCH && rx->d2.state == GFSK_D2_IDLE) {
		rx->stats.aborted++;
		rx->state = FLRC_PHY_ST_SEARCH;
		gfsk_sync_reset(&rx->sync);
	}
}

/*
 * Samples go through the receiver in blocks of FLRC_PHY_BLK counted from the reset, whatever the size
 * of the calls, so the result does not depend on how the stream was cut.
 */
static void stage(struct flrc_phy *rx, const int16_t *iq, size_t n)
{
	for (size_t k = 0; k < n; k++) {
		rx->bi[rx->nstage] = (int16_t)(iq[2U * k] >> rx->cfg.in_shift);
		rx->bq[rx->nstage] = (int16_t)(iq[2U * k + 1U] >> rx->cfg.in_shift);
		if (++rx->nstage == FLRC_PHY_BLK) {
			rx->nstage = 0;
			run_block(rx, FLRC_PHY_BLK);
		}
	}
}

void flrc_phy_feed(struct flrc_phy *rx, const int16_t *iq, size_t n)
{
	stage(rx, iq, n);
}

size_t flrc_phy_ingest(struct flrc_phy *rx, const int16_t *iq, size_t n)
{
	size_t room = rx->ring_cap - rx->ring_fill, take = n < room ? n : room;

	for (size_t k = 0; k < take; k++) {
		rx->ring[2U * rx->ring_wr] = iq[2U * k];
		rx->ring[2U * rx->ring_wr + 1U] = iq[2U * k + 1U];
		rx->ring_wr = rx->ring_wr + 1U == rx->ring_cap ? 0U : rx->ring_wr + 1U;
	}
	rx->ring_fill += (uint32_t)take;
	rx->stats.overrun += (uint32_t)(n - take);
	return take;
}

bool flrc_phy_work(struct flrc_phy *rx)
{
	size_t c = rx->ring_fill < FLRC_PHY_BLK ? rx->ring_fill : FLRC_PHY_BLK;

	/* The block may wrap the ring: stage it in at most two pieces. */
	while (c != 0U) {
		size_t run = rx->ring_cap - rx->ring_rd < c ? rx->ring_cap - rx->ring_rd : c;

		stage(rx, &rx->ring[2U * rx->ring_rd], run);
		rx->ring_rd = rx->ring_rd + (uint32_t)run == rx->ring_cap ? 0U : rx->ring_rd + (uint32_t)run;
		rx->ring_fill -= (uint32_t)run;
		c -= run;
	}
	return rx->ring_fill != 0U;
}

int32_t flrc_phy_slack(const struct flrc_phy *rx)
{
	return (int32_t)(rx->ring_cap - rx->ring_fill);
}

void flrc_phy_flush(struct flrc_phy *rx)
{
	static const int16_t zero[2U * FLRC_PHY_BLK];
	size_t left = (size_t)TAIL_SYMS * rx->cfg.fs_hz / rx->cfg.rate_hz + FLRC_PHY_BLK;

	while (flrc_phy_work(rx)) {
	}
	for (; left > 0U; left -= left < FLRC_PHY_BLK ? left : FLRC_PHY_BLK) {
		stage(rx, zero, left < FLRC_PHY_BLK ? left : FLRC_PHY_BLK);
	}
	if (rx->state != FLRC_PHY_ST_SEARCH) {
		rx->stats.aborted++;
		rx->state = FLRC_PHY_ST_SEARCH;
	}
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
