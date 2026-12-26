/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The decisions of the stream over the USB network that need no network stack, so the host test (tests/unit/vrt_49_2) runs
 * them: how much of the stack's transmit packets the datagrams sent through it (replies, contexts) may hold, the handover
 * between the Ethernet and the USB network, and what became of a batch handed to the class's fast send.
 *
 * The NCM driver blocks its sender while the transfer in flight is not done, and a host that does not read the bulk
 * endpoint (link down, suspend) never finishes it. Every packet queued then stays in the stack's transmit pool; without a
 * limit it would take all of them and the Ethernet side (HTTP, mDNS, MCUmgr) would starve.
 */

#ifndef VRT_NCM_BUDGET_H
#define VRT_NCM_BUDGET_H

#include <stdbool.h>
#include <stddef.h>

/** Transmit packets (CONFIG_NET_PKT_TX_COUNT) that the stream leaves to every other sender. */
#define VRT_NCM_TX_RESERVE 6U

/**
 * The stream may take one more transmit packet: `free_pkts` are free now and more than `reserve` stay free after it.
 * The stream holds at most (pool size - reserve) packets, whatever the host does. (Only the stream's own packets: the replies
 * and contexts of ncm_tx_send(); the stream's frames take the class's fast path, which holds no net_pkt.)
 */
static inline bool vrt_ncm_budget_allows(size_t free_pkts, size_t reserve)
{
	return free_pkts > reserve;
}

/*
 * The handover from Ethernet to the USB network: frames of the old stream are still in the MAC (flush_pending, set by
 * the subscription, ends when the last completes). Their completions set cells.released to old values, so the USB path
 * sends nothing until the MAC has none (mac_frames): it would raise released past cells the MAC still reads, and the late
 * completions would then lower it again. Only the MAC's frames wait for it: frames built for the USB network and held back
 * in pending[] (a flush by an MTU change with a batch not taken) are the USB path's own, and only its send drains them.
 *
 * The way back needs no wait: the class copies a frame before the send returns and the sender released its cell then
 * (vrt_ncm_settle()), so the USB network holds no cell when a subscription moves to the Ethernet; the frames built and not
 * taken are dropped by the subscription. The Ethernet path is therefore never held back (out_ncm false).
 */
enum vrt_ncm_action {
	VRT_NCM_WAIT, /* the old stream is in the MAC: nothing goes, the sender polls */
	VRT_NCM_SEND, /* build frames and hand them to the class (a batch without a carrier is dropped there) */
	VRT_NCM_DROP, /* no carrier and nothing built: the ready cells are lost, so that the ring does not fill up */
};

static inline enum vrt_ncm_action vrt_ncm_round(bool flush_pending, bool mac_frames, unsigned int npend, bool link_up)
{
	if (flush_pending && mac_frames) {
		return VRT_NCM_WAIT;
	}
	if (!link_up && npend == 0U) {
		return VRT_NCM_DROP;
	}
	return VRT_NCM_SEND;
}

/* The sender polls every millisecond for that completion; flush_pending alone is set in every round without a subscriber. */
static inline bool vrt_ncm_waits_for_mac(bool out_ncm, bool flush_pending, bool mac_frames)
{
	return out_ncm && flush_pending && mac_frames;
}

/*
 * Whether the sender wakes by itself every millisecond instead of waiting for a completion or new cells: frames built wait for
 * room (a completion or the class's tx-ready callback wakes it, but a missed one must not stall the stream), the handover waits
 * for the MAC, and a stream over the USB network whose class has another owner of its hooks (fast_missing: -EBUSY) has no
 * tx-ready callback to wait for.
 */
static inline bool vrt_sender_polls(unsigned int npend, bool out_ncm, bool flush_pending, bool mac_frames, bool fast_missing)
{
	return npend != 0U || vrt_ncm_waits_for_mac(out_ncm, flush_pending, mac_frames) || (out_ncm && fast_missing);
}

/* What became of a batch handed to usbd_cdc_ncm_send_frames(): `taken` are in a transfer, `dropped` are lost. */
struct vrt_ncm_fate {
	unsigned int taken;
	unsigned int dropped;
};

/*
 * `result` is what the class returned for `n` frames (or -ENETDOWN when the sender did not call it: no carrier). Frames taken
 * are copied, their cells free. A negative result (-EACCES: the host has the data interface off; -EMSGSIZE; no carrier) drops
 * the whole batch, so that a host that comes back gets fresh samples and not a stale batch; the host sees the gap. Fewer taken
 * than offered (no room: 0, or the NTB filled up) keeps the rest for the next round.
 */
static inline struct vrt_ncm_fate vrt_ncm_settle(int result, unsigned int n)
{
	struct vrt_ncm_fate fate = {0U, 0U};

	if (result < 0) {
		fate.dropped = n;
	} else {
		fate.taken = (unsigned int)result < n ? (unsigned int)result : n;
	}
	return fate;
}

#endif /* VRT_NCM_BUDGET_H */
