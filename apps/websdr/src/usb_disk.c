/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The USB host (mass storage class, subsys/usb/host/class/usbh_msc.c) and the volumes of the page. A thread polls the
 * USB disk: once it is ready the stick is mounted as /USB: and, when it has a www directory, the page is served from
 * there; when it is gone the volume is unmounted and the page comes from the flash again.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/shell/shell.h>
#include <zephyr/storage/disk_access.h>
#include <zephyr/usb/usbh.h>
#include <ff.h>

#include "usb_disk.h"

LOG_MODULE_REGISTER(usb_disk, LOG_LEVEL_INF);

#define FLASH_ROOT "/FLASH:/www"
#define USB_ROOT   "/USB:/www"
#define POLL_MS    500
#define STACK_SIZE 3072

USBH_CONTROLLER_DEFINE(uhs_ctx, DEVICE_DT_GET(DT_NODELABEL(zephyr_uhc0)));

static FATFS flash_fat;
static FATFS usb_fat;
static struct fs_mount_t flash_mnt = {
	.type = FS_FATFS,
	.mnt_point = "/FLASH:",
	.fs_data = &flash_fat,
	.flags = FS_MOUNT_FLAG_NO_FORMAT,
};
static struct fs_mount_t usb_mnt = {
	.type = FS_FATFS,
	.mnt_point = "/USB:",
	.fs_data = &usb_fat,
	.flags = FS_MOUNT_FLAG_NO_FORMAT,
};
/* the static file resource keeps a pointer to this */
static char root[24] = FLASH_ROOT;
static bool usb_mounted;

static K_THREAD_STACK_DEFINE(usb_stack, STACK_SIZE);
static struct k_thread usb_thread;

const char *usb_disk_root(void)
{
	return root;
}

static bool dir_exists(const char *path)
{
	struct fs_dirent ent;

	return fs_stat(path, &ent) == 0 && ent.type == FS_DIR_ENTRY_DIR;
}

static void poll_disk(void)
{
	bool ready = disk_access_status(CONFIG_USBH_MSC_DISK_NAME) == DISK_STATUS_OK;

	if (ready && !usb_mounted) {
		int ret = fs_mount(&usb_mnt);

		if (ret != 0) {
			LOG_ERR("mount %s: %d", usb_mnt.mnt_point, ret);
			/* not again at every poll */
			k_msleep(5000);
			return;
		}
		usb_mounted = true;
		if (dir_exists(USB_ROOT)) {
			(void)strcpy(root, USB_ROOT);
		}
		LOG_INF("stick mounted, the page is served from %s", root);
	} else if (!ready && usb_mounted) {
		(void)strcpy(root, FLASH_ROOT);
		(void)fs_unmount(&usb_mnt);
		usb_mounted = false;
		LOG_INF("stick removed, the page is served from %s", root);
	}
}

static void usb_entry(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	for (;;) {
		poll_disk();
		k_msleep(POLL_MS);
	}
}

int usb_disk_init(void)
{
	int ret = fs_mount(&flash_mnt);

	if (ret != 0) {
		LOG_WRN("mount %s: %d", flash_mnt.mnt_point, ret);
	}
	ret = usbh_init(&uhs_ctx);
	if (ret != 0) {
		LOG_ERR("usbh_init: %d", ret);
		return ret;
	}
	ret = usbh_enable(&uhs_ctx);
	if (ret != 0) {
		LOG_ERR("usbh_enable: %d", ret);
		return ret;
	}
	k_thread_create(&usb_thread, usb_stack, K_THREAD_STACK_SIZEOF(usb_stack), usb_entry, NULL, NULL, NULL,
			K_PRIO_PREEMPT(12), 0, K_NO_WAIT);
	k_thread_name_set(&usb_thread, "usb_disk");
	return 0;
}

static int cmd_www(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	shell_print(sh, "the page is served from %s (stick %s)", root, usb_mounted ? "mounted" : "not mounted");
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(websdr_cmds, SHELL_CMD(www, NULL, "the directory the page is served from", cmd_www),
			       SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(websdr, &websdr_cmds, "browser SDR", NULL);
