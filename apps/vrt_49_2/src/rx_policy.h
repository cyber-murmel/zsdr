/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Decisions of the receive mode that are plain arithmetic, so the host test (tests/unit/vrt_49_2) runs them:
 * whether a start of 80 MS/s that gave up is tried again.
 */

#ifndef VRT_RX_POLICY_H
#define VRT_RX_POLICY_H

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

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
