/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The volumes the web page comes from: the FAT partition of the flash ("/FLASH:/www") and, while a USB stick with a
 * www directory is in, the stick ("/USB:/www").
 */

#ifndef ZSDR_WEB_USB_DISK_H_
#define ZSDR_WEB_USB_DISK_H_

#include <stdbool.h>

/**
 * Mount the flash volume, with CONFIG_ZSDR_WEB_USB_STICK also bring up the USB host and the thread that follows the stick. `root_path` is the HTTP
 * resource's fs_path: it is set to the current root, and kept up to date with one pointer store.
 */
int usb_disk_init(const char **root_path);

/** The directory the page is served from (changes with the stick). */
const char *usb_disk_root(void);

/**
 * The long commands (cp, rm, mkfs) write the stick and must not be cut short by an unload: each runs between
 * usb_disk_command_begin() (-EBUSY once the unload has been agreed to) and usb_disk_command_end().
 */
int usb_disk_command_begin(void);
void usb_disk_command_end(void);

/**
 * The host's question before it unloads any app (apps/multiapp/src/apps.c, web.c; the commands run in the host):
 * -EBUSY while such a command runs.
 * `close` agrees to the unload: no command starts after it, until `reopen`.
 */
int usb_disk_unload_check(bool close);
void usb_disk_unload_reopen(void);

#endif
