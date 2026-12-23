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
 * Start for iface (once; the interface may be up already). Each interface has its own state: its own addresses
 * (the first one started keeps those derived from the chip's ID alone, the second's are scoped by its slot), timer and
 * link events, so that a LAN on Ethernet and a PC on the USB network each get what they need. Returns 0, -EINVAL
 * without an interface, -EALREADY when the table (Ethernet and USB network) is full.
 */
int app_net_fallback_start(struct net_if *iface);

/*
 * Give an Ethernet interface a MAC address derived from the chip's ID: the same at every boot, locally administered.
 * For the USB network, whose driver picks a random one at every boot. The MAC may only change while the interface is
 * down: the caller takes it down and up again (the MAC renames the board, so it can put the name back before the
 * interface comes up). Returns 0 or a negative errno.
 */
int app_net_mac_set(struct net_if *iface);

#endif /* APP_NET_FALLBACK_H_ */
