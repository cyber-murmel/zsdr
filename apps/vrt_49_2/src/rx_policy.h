/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Decisions of the receive mode that are plain arithmetic, so the host test (tests/unit/vrt_49_2) runs them:
 * whether a node that finds the cells full waits for the sender or is dropped.
 */

#ifndef VRT_RX_POLICY_H
#define VRT_RX_POLICY_H

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

/*
 * Nodes kept clear below the point where the ring skips (lag NODES - 1, zsdr_diag16.c): the interrupt's count of finished
 * nodes can be a node or two behind the DMA (SWAP_MARGIN there, 4, has the same reason), and the node is copied and
 * asked after (zsdr_diag16_node_valid()) once the wait is over, so that the last node waited for must still be readable
 * then. A node takes 51 us at 40 and at 80 MS/s, so 4 nodes are 200 us for the wake-up and the copy.
 */
#define VRT_HOLD_MARGIN_NODES 4U

enum vrt_hold {
	/** The cells have room: copy the node. */
	VRT_HOLD_PUSH,
	/** No room, and the ring can wait for the sender: sleep until a cell is released. */
	VRT_HOLD_WAIT,
	/** No room and no time: drop the node (a gap), as before. */
	VRT_HOLD_DROP,
};

/**
 * What to do with a node that is `lag` nodes behind the DMA (zsdr_diag16_node_lag()) in a ring of `ring_nodes`: the ring
 * skips at lag ring_nodes - 1, and a wait is allowed only while `margin` more nodes would still leave the node readable.
 */
static inline enum vrt_hold vrt_hold_decide(bool room, unsigned int lag, unsigned int ring_nodes, unsigned int margin)
{
	if (room) {
		return VRT_HOLD_PUSH;
	}
	return ring_nodes > margin + 1U && lag < ring_nodes - 1U - margin ? VRT_HOLD_WAIT : VRT_HOLD_DROP;
}

/**
 * The longest sleep of a wait that vrt_hold_decide() allowed (ticks of `tick_us`): the time the DMA needs to bring the node to
 * the margin, `node_us` a node. The kernel adds up to a tick to a sleep, which comes off here, so that the sleep does not use
 * up the margin; one tick is the least, or the wait would spin.
 */
static inline uint32_t vrt_hold_sleep_ticks(unsigned int lag, unsigned int ring_nodes, unsigned int margin, uint32_t node_us,
					    uint32_t tick_us)
{
	const unsigned int left = ring_nodes > margin + 1U + lag ? ring_nodes - 1U - margin - lag : 0U;
	const uint32_t ticks = left * node_us / tick_us;

	return ticks > 2U ? ticks - 1U : 1U;
}

/**
 * Whether the radio thread begins another round of starts after a start of 80 MS/s gave up: the configuration's refusals
 * (-EINVAL, -ENOTSUP) never do, `restart_s` 0 never does, and otherwise it is the time since the give-up that counts.
 * A change of a setting does not wait for this: it has its own generation (radio_run()).
 */
static inline bool vrt_rx80_restart_due(int ret, int64_t since_giveup_ms, unsigned int restart_s)
{
	return restart_s != 0U && ret != -EINVAL && ret != -ENOTSUP && since_giveup_ms >= (int64_t)restart_s * 1000;
}

#endif /* VRT_RX_POLICY_H */
