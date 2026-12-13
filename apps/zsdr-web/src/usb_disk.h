/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The volumes the web page comes from: the FAT partition of the flash ("/FLASH:/www") and, while a USB stick with a
 * www directory is in, the stick ("/USB:/www").
 */

#ifndef ZSDR_WEB_USB_DISK_H_
#define ZSDR_WEB_USB_DISK_H_

/**
 * Mount the flash volume, bring up the USB host and the thread that follows the stick. `root_path` is the HTTP
 * resource's fs_path: it is set to the current root, and kept up to date with one pointer store.
 */
int usb_disk_init(const char **root_path);

/** The directory the page is served from (changes with the stick). */
const char *usb_disk_root(void);

#endif
