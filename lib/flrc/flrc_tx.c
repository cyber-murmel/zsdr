/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * FLRC and SX1280 GFSK transmitter: the framers of flrc_phy.c and the modulator gfsk_modx.c.
 * See include/zsdr/flrc_tx.h.
 */

#include <errno.h>
#include <string.h>
#include <zsdr/flrc_tx.h>

#define DEFAULT_AMP 16000
#define BT_Q8_ONE   256.0f

int flrc_tx_init(struct flrc_tx *tx, const struct flrc_tx_cfg *cfg, const uint8_t *payload, size_t len)
{
	struct flrc_phy_cfg phy;
	struct gfsk_modx_cfg mc;
	uint8_t bits[FLRC_TX_MAX_BITS];
	int nb;

	if (tx == NULL || cfg == NULL || payload == NULL || len == 0U) {
		return -EINVAL;
	}
	phy = cfg->phy;
	/* the framers check the receive rate relation: give them one that always holds */
	phy.fs_hz = 2U * phy.rate_hz;
	nb = flrc_phy_air_bits(&phy, payload, len, bits, sizeof(bits));
	if (nb < 0) {
		return nb;
	}
	if (nb == 0) {
		return -EINVAL;
	}
	memset(tx->packed, 0, sizeof(tx->packed));
	for (int k = 0; k < nb; k++) {
		tx->packed[k >> 3] |= (uint8_t)(bits[k] << (7 - (k & 7)));
	}
	tx->nbits = (uint32_t)nb;

	memset(&mc, 0, sizeof(mc));
	mc.bit_rate_hz = phy.rate_hz;
	mc.sample_rate_hz = cfg->out_hz;
	mc.h = (phy.mode == FLRC_PHY_MODE_FLRC || phy.h_q12 == 0U) ? 0.5f : (float)phy.h_q12 / 4096.0f;
	mc.bt = (float)cfg->bt_q8 / BT_Q8_ONE;
	mc.if_hz = cfg->if_hz;
	mc.amp = cfg->amp != 0 ? cfg->amp : DEFAULT_AMP;
	mc.ramp_samples = cfg->ramp_samples;
	mc.nbits = tx->nbits;
	return gfsk_modx_init(&tx->mod, &mc, tx->packed, ((size_t)nb + 7U) / 8U);
}

size_t flrc_tx_render(struct flrc_tx *tx, struct zsdr_iq16 *out, size_t n)
{
	return gfsk_modx_render(&tx->mod, out, n);
}

int flrc_tx_source_init(void *state, const void *cfg, const uint8_t *payload, size_t len)
{
	return flrc_tx_init(state, cfg, payload, len);
}

size_t flrc_tx_source_render(void *state, struct zsdr_iq16 *out, size_t n)
{
	return flrc_tx_render(state, out, n);
}
