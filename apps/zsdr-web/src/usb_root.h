/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Which volume the page comes from and what the poll thread does about the stick. Pure functions, no Zephyr: tested
 * on the host (tests/host/test_zsdr_web_usb_root.py).
 */
#ifndef ZSDR_WEB_USB_ROOT_H_
#define ZSDR_WEB_USB_ROOT_H_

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
 * @param gave_up the last mount failed (unformatted or unreadable stick): no new try until the stick is plugged in
 *        again (ready went false), or `zsdr_web mkfs` formats it
 */
static inline enum usb_act usb_next_act(bool ready, bool mounted, bool stale, bool gave_up)
{
	if (mounted) {
		return (!ready || stale) ? USB_ACT_UNMOUNT : USB_ACT_REFRESH;
	}
	return (ready && !gave_up) ? USB_ACT_MOUNT : USB_ACT_NONE;
}

enum usb_pick {
	USB_PICK_FLASH, /* the page comes from the flash volume */
	USB_PICK_STICK, /* the page comes from the stick */
	/* no page anywhere: the flash volume is not mounted and the stick has none (root stays flash) */
	USB_PICK_NONE,
};

/**
 * Where does the page come from? The stick only when its volume is mounted, healthy and already holds the page's
 * index, so a stick that is still being filled or has no page never replaces a working flash copy. Without the
 * stick the flash serves, if it is mounted.
 * @param stick_page the stick holds the page's index (only meaningful when the volume is mounted)
 */
static inline enum usb_pick usb_pick_root(bool ready, bool mounted, bool stale, bool stick_page, bool flash_mounted)
{
	if (ready && mounted && !stale && stick_page) {
		return USB_PICK_STICK;
	}
	return flash_mounted ? USB_PICK_FLASH : USB_PICK_NONE;
}

#endif
