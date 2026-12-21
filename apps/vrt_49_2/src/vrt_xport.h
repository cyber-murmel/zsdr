/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Which path a datagram's reply and stream take, from the interface it came in on. No dependency on the network
 * stack, so the host test (tests/unit/vrt_49_2) runs it.
 */

#ifndef VRT_XPORT_H
#define VRT_XPORT_H

#include <stdint.h>

enum vrt_xport {
	/** Not one of our interfaces: the datagram is refused. */
	VRT_XPORT_NONE,
	/** The dwmac Ethernet: prepared frames straight into the MAC (dwmac_send_frames()), no stack. */
	VRT_XPORT_DWMAC,
	/** The USB network (CDC-NCM): UDP datagrams through the stack from a context bound to that interface. */
	VRT_XPORT_NCM,
};

/**
 * The transport that answers a datagram that came in on interface `ifidx` (net_if_get_by_iface(), 0: none), given the
 * indexes of the two interfaces (0: the build or the boot has none). The same index never names both.
 */
static inline enum vrt_xport vrt_xport_select(uint8_t ifidx, uint8_t dwmac_idx, uint8_t ncm_idx)
{
	if (ifidx == 0U) {
		return VRT_XPORT_NONE;
	}
	if (ifidx == dwmac_idx) {
		return VRT_XPORT_DWMAC;
	}
	return ifidx == ncm_idx ? VRT_XPORT_NCM : VRT_XPORT_NONE;
}

#endif /* VRT_XPORT_H */
