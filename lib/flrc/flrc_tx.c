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
	int nb, ret;

	if (tx == NULL || cfg == NULL || payload == NULL || len == 0U) {
		return -EINVAL;
	}
	/* invalid until the frame is complete: a failed init leaves render at 0 samples */
	tx->nbits = 0;

	/* the framers check the whole receiver configuration: give them a sanitised copy */
	phy = cfg->phy;
	phy.fs_hz = 2U * phy.rate_hz;
	phy.if_hz = 0;
	phy.cfo_prior_hz = 0;
	phy.bt_q8 = 0;
	phy.trig_db = 0;
	phy.dc_shift = 0;
	phy.in_shift = 0;
	phy.invert = false;
	phy.sync_tol = 0;
	phy.ring_samples = 0;

	/* the bits go one a byte into the state's buffer, then are packed in place (byte j only
	 * reads bits 8j to 8j + 7, at or after its own index): no frame sized array on the stack
	 */
	nb = flrc_phy_air_bits(&phy, payload, len, tx->packed, sizeof(tx->packed));
	if (nb < 0) {
		return nb;
	}
	if (nb == 0) {
		return -EINVAL;
	}
	for (int j = 0; j < (nb + 7) / 8; j++) {
		uint8_t v = 0;

		for (int k = 0; k < 8; k++) {
			int idx = 8 * j + k;

			v |= (uint8_t)((idx < nb ? (tx->packed[idx] & 1U) : 0U) << (7 - k));
		}
		tx->packed[j] = v;
	}

	memset(&mc, 0, sizeof(mc));
	mc.bit_rate_hz = phy.rate_hz;
	mc.sample_rate_hz = cfg->out_hz;
	mc.h = (phy.mode == FLRC_PHY_MODE_FLRC || phy.h_q12 == 0U) ? 0.5f : (float)phy.h_q12 / 4096.0f;
	mc.bt = (float)cfg->bt_q8 / BT_Q8_ONE;
	mc.if_hz = cfg->if_hz;
	mc.amp = cfg->amp != 0 ? cfg->amp : DEFAULT_AMP;
	mc.ramp_samples = cfg->ramp_samples;
	mc.nbits = (uint32_t)nb;
	ret = gfsk_modx_init(&tx->mod, &mc, tx->packed, ((size_t)nb + 7U) / 8U);
	if (ret > 0) {
		tx->nbits = (uint32_t)nb;
	}
	return ret;
}

uint32_t flrc_tx_half_bw_hz(const struct flrc_tx_cfg *cfg)
{
	const uint32_t h_q12 = (cfg->phy.mode == FLRC_PHY_MODE_FLRC || cfg->phy.h_q12 == 0U) ? 2048U : cfg->phy.h_q12;

	return (uint32_t)(((uint64_t)cfg->phy.rate_hz * (4096U + h_q12)) / 8192U);
}

int flrc_tx_check(struct flrc_tx *tx, const struct flrc_tx_cfg *cfg, const uint8_t *payload, size_t len,
		  size_t max_samples)
{
	int64_t if_abs;
	int ret;

	if (tx == NULL || cfg == NULL || cfg->out_hz == 0U) {
		return -EINVAL;
	}
	if_abs = cfg->if_hz < 0 ? -(int64_t)cfg->if_hz : (int64_t)cfg->if_hz;
	if ((if_abs + flrc_tx_half_bw_hz(cfg)) * 100 >= (int64_t)FLRC_TX_EDGE_PERCENT * cfg->out_hz) {
		return -ERANGE;
	}
	ret = flrc_tx_init(tx, cfg, payload, len);
	if (ret > 0 && (size_t)ret > max_samples) {
		tx->nbits = 0;
		return -ENOSPC;
	}
	return ret;
}

size_t flrc_tx_render(struct flrc_tx *tx, struct zsdr_iq16 *out, size_t n)
{
	if (tx->nbits == 0U) {
		return 0;
	}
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
