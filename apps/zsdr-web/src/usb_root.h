/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Which volume the page comes from and what the poll thread does about the stick. Pure functions, no Zephyr: tested
 * on the host (tests/host/test_zsdr_web_usb_root.py).
 */
#ifndef ZSDR_WEB_USB_ROOT_H_
#define ZSDR_WEB_USB_ROOT_H_

#include <stdbool.h>
#include <string.h>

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

/* FAT takes a backslash for a slash and does not tell upper from lower case (ASCII letters here). */
static inline bool path_char_is_slash(char letter)
{
	return letter == '/' || letter == '\\';
}

static inline bool path_chars_match(char first, char second)
{
	if (path_char_is_slash(first) || path_char_is_slash(second)) {
		return path_char_is_slash(first) && path_char_is_slash(second);
	}
	if (first >= 'A' && first <= 'Z') {
		first = (char)(first - 'A' + 'a');
	}
	if (second >= 'A' && second <= 'Z') {
		second = (char)(second - 'A' + 'a');
	}
	return first == second;
}

/**
 * Whether `dst` is `src` itself or lies inside it. A copy of a tree into itself would never end: it reads the
 * directory it is filling. Compared by path components as FAT reads them (no regard to case, a backslash is a slash),
 * so "/USB:/www2" is not inside "/USB:/www", "/USB:/www/A" is the same file as "/USB:/www/a", and a trailing slash on
 * either path changes nothing.
 */
static inline bool path_is_inside(const char *dst, const char *src)
{
	size_t src_len = strlen(src);

	while (src_len > 1U && path_char_is_slash(src[src_len - 1U])) {
		src_len--;
	}
	for (size_t i = 0; i < src_len; i++) {
		if (!path_chars_match(dst[i], src[i])) {
			return false;
		}
	}
	/* a root holds everything */
	return path_char_is_slash(src[src_len - 1U]) || dst[src_len] == '\0' || path_char_is_slash(dst[src_len]);
}

/**
 * Whether `zsdr_web rm` may remove this path: below the stick's page directory only, never the volume root, the page
 * directory itself nor the flash volume (the flash holds the fallback page). A "..", which the file system would
 * follow out of the directory, is refused, and so is a backslash (FAT reads it as a slash: "/USB:/www/\\" would be the page directory).
 */
static inline bool path_is_removable(const char *path)
{
	static const char page_dir[] = "/USB:/www/";

	if (strncmp(path, page_dir, sizeof(page_dir) - 1U) != 0 || strstr(path, "..") != NULL ||
	    strchr(path, '\\') != NULL) {
		return false;
	}
	path += sizeof(page_dir) - 1U;
	while (*path == '/') {
		path++;
	}
	return *path != '\0';
}

#endif
