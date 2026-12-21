/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * How much of the stack's transmit packets the USB network's stream may hold. No dependency on the network stack, so
 * the host test (tests/unit/vrt_49_2) runs it.
 *
 * The NCM driver blocks its sender while the transfer in flight is not done, and a host that does not read the bulk
 * endpoint (link down, suspend) never finishes it. Every packet the stream queued then stays in the stack's transmit
 * pool; without a limit the stream would take all of them and the Ethernet side (HTTP, mDNS, MCUmgr) would starve.
 */

#ifndef VRT_NCM_BUDGET_H
#define VRT_NCM_BUDGET_H

#include <stdbool.h>
#include <stddef.h>

/** Transmit packets (CONFIG_NET_PKT_TX_COUNT) that the stream leaves to every other sender. */
#define VRT_NCM_TX_RESERVE 6U

/**
 * The stream may take one more transmit packet: `free_pkts` are free now and more than `reserve` stay free after it.
 * The stream holds at most (pool size - reserve) packets, whatever the host does.
 */
static inline bool vrt_ncm_budget_allows(size_t free_pkts, size_t reserve)
{
	return free_pkts > reserve;
}

#endif /* VRT_NCM_BUDGET_H */
