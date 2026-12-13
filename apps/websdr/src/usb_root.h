/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Which volume the page comes from and what the poll thread does about the stick. Pure functions, no Zephyr: tested
 * on the host (tests/host/test_websdr_usb_root.py).
 */
#ifndef WEBSDR_USB_ROOT_H_
#define WEBSDR_USB_ROOT_H_

#include <stdbool.h>

enum usb_act {
	USB_ACT_NONE,    /* no stick, nothing mounted */
	USB_ACT_MOUNT,   /* the disk is ready and the volume is not mounted */
	USB_ACT_UNMOUNT, /* the disk is gone, or an earlier unmount failed: mount the volume out first */
	USB_ACT_REFRESH, /* mounted and ready: look again whether the stick holds a page */
};

/**
 * What to do with the stick volume.
 * @param ready the USB disk reports DISK_STATUS_OK
 * @param mounted the volume is mounted as far as the file system layer knows (a failed unmount leaves it so)
 * @param stale an unmount failed: the volume must go before the next mount, even if the disk is ready again
 */
static inline enum usb_act usb_next_act(bool ready, bool mounted, bool stale)
{
	if (mounted) {
		return (!ready || stale) ? USB_ACT_UNMOUNT : USB_ACT_REFRESH;
	}
	return ready ? USB_ACT_MOUNT : USB_ACT_NONE;
}

/**
 * Serve the page from the stick? Only when the volume is mounted, healthy and already holds the page's index, so a
 * stick that is still being filled or has no page never replaces the flash copy.
 */
static inline bool usb_serves_page(bool ready, bool mounted, bool stale, bool has_index)
{
	return ready && mounted && !stale && has_index;
}

#endif
