/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The ring sender's frames through the USB network (ring_link.h). */

#include "ring_link.h"
#include "ws_isr.h"

#ifdef CONFIG_ZSDR_WEB_RING_NCM

#include <zephyr/drivers/ethernet/eth_dwmac_fast.h>
#include <zephyr/sys/util.h>
#include <zephyr/usb/class/usbd_cdc_ncm_fast.h>

WS_SEND_FN(ring_ncm_send) int ring_ncm_send(const struct device *ncm, const struct dwmac_tx_frame *frames, unsigned int n)
{
	struct usbd_cdc_ncm_frame copy[RING_NCM_MAX_BATCH];
	int taken;

	if (n == 0U) {
		return 0;
	}
	if (n > RING_NCM_MAX_BATCH) {
		n = RING_NCM_MAX_BATCH;
	}
	for (unsigned int i = 0; i < n; i++) {
		copy[i].b1 = frames[i].b1;
		copy[i].l1 = frames[i].l1;
		copy[i].b2 = frames[i].b2;
		copy[i].l2 = frames[i].l2;
	}
	taken = usbd_cdc_ncm_send_frames(ncm, copy, n);
	if (taken < 0) {
		/* -EACCES (the host has the data interface off) or -EMSGSIZE: the batch is lost. It is released as sent,
		 * not kept: the sender's retransmission timer resends the segments once the link is up. */
		taken = (int)n;
	}
	return taken;
}

#endif
