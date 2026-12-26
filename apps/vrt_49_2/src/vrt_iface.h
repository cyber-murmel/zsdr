/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The interfaces vrt_49_2's control path and stream use, named by their devicetree nodes, never by order (the USB
 * network, CDC-NCM, is an Ethernet L2 interface too, and which of the two comes first depends on the init order):
 *
 * - the dwmac Ethernet device (node `eth`): replies and stream are prepared frames of its MAC (dwmac_send_frames());
 * - the USB network (node `cdc_ncm_eth0`), where the build has it: the replies are UDP datagrams through the
 *   stack (ncm_tx.c), the stream is prepared frames for the class (usbd_cdc_ncm_send_frames()). Only the multiapp boards
 *   have the node and the class; the standalone image has neither, and VRT_HAS_NCM is then 0 and the NCM code is not
 *   built.
 */

#ifndef VRT_IFACE_H
#define VRT_IFACE_H

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/net/net_if.h>

#include "vrt_xport.h"

/* The class is registered at run time by the multiapp host (only in a boot whose USB profile has it): the interface
 * exists whenever the node and the class are built, and has no carrier without the cable. */
#if DT_NODE_HAS_STATUS(DT_NODELABEL(cdc_ncm_eth0), okay) && defined(CONFIG_USBD_CDC_NCM_CLASS)
#define VRT_HAS_NCM 1
#else
#define VRT_HAS_NCM 0
#endif

static inline struct net_if *vrt_eth_iface(void)
{
	return net_if_lookup_by_dev(DEVICE_DT_GET(DT_NODELABEL(eth)));
}

/** The USB network interface, NULL in a build without it. */
static inline struct net_if *vrt_ncm_iface(void)
{
#if VRT_HAS_NCM
	return net_if_lookup_by_dev(DEVICE_DT_GET(DT_NODELABEL(cdc_ncm_eth0)));
#else
	return NULL;
#endif
}

/** The index of an interface for vrt_xport_select(), 0 for none. */
static inline uint8_t vrt_if_index(const struct net_if *iface)
{
	return iface == NULL ? 0U : (uint8_t)net_if_get_by_iface((struct net_if *)iface);
}

/** The transport of the datagrams that came in on interface `ifidx`. */
static inline enum vrt_xport vrt_xport_of(uint8_t ifidx)
{
	return vrt_xport_select(ifidx, vrt_if_index(vrt_eth_iface()), vrt_if_index(vrt_ncm_iface()));
}

#endif /* VRT_IFACE_H */
