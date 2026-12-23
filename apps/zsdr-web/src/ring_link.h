/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The ring sender's link: which device its frames go to. Chosen once at attach, by the device of the connection's
 * interface: the Ethernet MAC (dwmac_send_frames(), descriptors, the MAC reads the segments) or the USB network
 * (usbd_cdc_ncm_send_frames(), which copies them into an NTB). ring.c runs one sender loop per link, each with its
 * link's calls as constants, so the Ethernet loop is the loop of a build without the USB link.
 */
#ifndef ZSDR_WEB_RING_LINK_H_
#define ZSDR_WEB_RING_LINK_H_

#include <stddef.h>

struct device;
struct dwmac_tx_frame;

enum ring_link_kind {
	RING_LINK_NONE,  /* a device the ring cannot send through */
	RING_LINK_DWMAC, /* the Ethernet MAC */
	RING_LINK_NCM,   /* the CDC-NCM function */
};

/* the link of the device an interface sits on; a NULL device of a link is never matched */
static inline enum ring_link_kind ring_link_pick(const struct device *iface_dev, const struct device *dwmac_dev,
						 const struct device *ncm_dev)
{
	if (iface_dev == NULL) {
		return RING_LINK_NONE;
	}
	if (iface_dev == dwmac_dev) {
		return RING_LINK_DWMAC;
	}
	if (iface_dev == ncm_dev) {
		return RING_LINK_NCM;
	}
	return RING_LINK_NONE;
}

#define RING_NCM_MAX_BATCH 8U /* the most frames one ring_ncm_send() takes */

/*
 * The frames through the USB network's fast send. It copies them, so the caller releases the consumed ones on return;
 * their `done` is not called. The segments must be readable by this core (the caller invalidates cached ones).
 * A failure of the function (the host has the data interface off, a frame too big) drops the whole batch: the
 * segments are lost, the sender retransmits them. Returns the frames consumed (taken or dropped), at most n and
 * RING_NCM_MAX_BATCH; fewer when the NTB is full (the stack's own frames can take places after the caller read the
 * room), when no NTB buffer is free or when a kick fails after some frames: the caller keeps the rest.
 */
int ring_ncm_send(const struct device *ncm, const struct dwmac_tx_frame *frames, unsigned int n);

#endif
