/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Addresses for a board that no router serves (a direct cable, a USB network link): after a wait without a DHCPv4
 * lease, an IPv6 default router or a prefix of someone else, the interface takes a ULA address (::1 of a prefix hashed
 * from the chip's device ID) and announces the prefix with a router lifetime of 0, and, where IPv4 is built, an IPv4
 * link-local address checked by address conflict detection. A lease or a default router that shows up later makes it
 * give both back. The interface is named by the caller: Ethernet or USB network, never Wi-Fi.
 */

#ifndef APP_NET_FALLBACK_H_
#define APP_NET_FALLBACK_H_

#include <zephyr/net/net_if.h>

/*
 * Start for iface (once; the interface may be up already). Returns 0, -EINVAL without an interface, -EALREADY when it
 * runs for another one.
 */
int app_net_fallback_start(struct net_if *iface);

#endif /* APP_NET_FALLBACK_H_ */
