/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The interface vrt_49_2's control path and stream use: the dwmac Ethernet device, named by its devicetree node.
 * Not "the first Ethernet interface": the USB network (CDC-NCM) is an Ethernet L2 interface too, and which of the
 * two comes first depends on the init order. The stream and the replies are prepared frames of the dwmac MAC
 * (dwmac_send_frames), so a command that comes in on the USB network is not answered: net.c rejects it (the
 * destination address is not one of this interface).
 */

#ifndef VRT_IFACE_H
#define VRT_IFACE_H

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/net/net_if.h>

static inline struct net_if *vrt_eth_iface(void)
{
	return net_if_lookup_by_dev(DEVICE_DT_GET(DT_NODELABEL(eth)));
}

#endif /* VRT_IFACE_H */
