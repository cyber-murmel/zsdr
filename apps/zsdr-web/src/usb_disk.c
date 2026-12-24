/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The USB host (mass storage class, subsys/usb/host/class/usbh_msc.c) and the volumes of the page. A thread polls the
 * USB disk: once it is ready the stick is mounted as /USB: and, when it has a www directory, the page is served from
 * there; when it is gone the volume is unmounted and the page comes from the flash again.
 *
 * Without CONFIG_ZSDR_WEB_USB_STICK (off by default, apps/zsdr-web/Kconfig; the multiapp web build does not have it, its OTG
 * port is the USB network's) there is no stick and no USB host stack: the page comes from the flash volume, and the
 * shell has no cp and rm.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/shell/shell.h>
#include <zephyr/storage/disk_access.h>
#if defined(CONFIG_ZSDR_WEB_USB_STICK)
#include <zephyr/usb/usbh.h>
#endif
#include <ff.h>

#include <zsdr/zsdr_place.h>

#include "usb_disk.h"
#include "usb_root.h"

#if defined(CONFIG_MULTIAPP_WEB)
/* In the multiapp host the page's files are www/zsdr-web/..., and the host's own reads share this mount. */
#include "apps.h"
#define PAGE_DIR "/zsdr-web"
#else
#define PAGE_DIR ""
#endif

LOG_MODULE_REGISTER(usb_disk, LOG_LEVEL_INF);

#define FLASH_DISK_NAME "FLASH"
#define FLASH_ROOT "/FLASH:/www"
#define USB_ROOT   "/USB:/www"
#define POLL_MS    500
#define STACK_SIZE 2048

#if defined(CONFIG_ZSDR_WEB_USB_STICK)
USBH_CONTROLLER_DEFINE(uhs_ctx, DEVICE_DT_GET(DT_NODELABEL(zephyr_uhc0)));
#endif

static FATFS flash_fat;
static struct fs_mount_t flash_mnt = {
	.type = FS_FATFS,
	.mnt_point = "/FLASH:",
	.fs_data = &flash_fat,
	.flags = FS_MOUNT_FLAG_NO_FORMAT,
};
#if defined(CONFIG_ZSDR_WEB_USB_STICK)
static FATFS usb_fat;
static struct fs_mount_t usb_mnt = {
	.type = FS_FATFS,
	.mnt_point = "/USB:",
	.fs_data = &usb_fat,
	.flags = FS_MOUNT_FLAG_NO_FORMAT,
};
#endif
/*
 * The page's root is always one of two constant strings; switching is one pointer store (no copy over a buffer the
 * HTTP server is reading). The server reads *root_slot (its resource's fs_path) once per request, so one file is
 * never half from each volume, but a page of several requests can be when the root changes between them. The root
 * therefore moves to the stick only when it holds the page's index, and back to the flash at once when it goes. The
 * server has no hook that tells when its files are closed, so a request in flight on the stick when it is unmounted
 * fails (it is cut short, the server thread goes on): accepted.
 */
static const char *root = FLASH_ROOT;
static const char **root_slot;
/* Follow the file system layer's list of mounts: set when fs_mount() worked, cleared only when fs_unmount() worked. */
#if defined(CONFIG_ZSDR_WEB_USB_STICK)
static bool usb_mounted;
/* an unmount failed: the volume is unusable (the stick is gone) but still listed, and the next mount would be -EBUSY */
static bool usb_stale;
/* the last mount of the stick failed: not tried again until the stick is plugged in again */
static bool usb_gave_up;
#endif
/* the flash volume is mounted (set by mount_flash(), cleared when it is unmounted for a format) */
static bool flash_mounted;
/* the "no page" error is logged once per spell */
static bool no_page_logged;

/* the poll thread and the shell's mkfs both change the mount */
static K_MUTEX_DEFINE(disk_lock);

/* commands that write the stick and are running, and whether the host has agreed to unload the app */
static struct k_spinlock command_lock;
static int commands_running;
static bool unload_agreed;

int usb_disk_command_begin(void)
{
	int ret = 0;

	K_SPINLOCK(&command_lock) {
		if (unload_agreed) {
			ret = -EBUSY;
		} else {
			commands_running++;
		}
	}
	return ret;
}

void usb_disk_command_end(void)
{
	K_SPINLOCK(&command_lock) {
		commands_running--;
	}
}

int usb_disk_unload_check(bool close)
{
	int ret = 0;

	K_SPINLOCK(&command_lock) {
		ret = commands_running != 0 ? -EBUSY : 0;
		unload_agreed = unload_agreed || (close && ret == 0);
	}
	return ret;
}

void usb_disk_unload_reopen(void)
{
	K_SPINLOCK(&command_lock) {
		unload_agreed = false;
	}
}

#if defined(CONFIG_ZSDR_WEB_USB_STICK)
static K_THREAD_STACK_DEFINE(usb_stack, STACK_SIZE);
static struct k_thread usb_thread;
#endif

const char *usb_disk_root(void)
{
	return root;
}

static void set_root(const char *path)
{
	root = path;
	if (root_slot != NULL) {
		*root_slot = path;
	}
}

static bool dir_exists(const char *path)
{
	struct fs_dirent ent;

	return fs_stat(path, &ent) == 0 && ent.type == FS_DIR_ENTRY_DIR;
}

#if defined(CONFIG_ZSDR_WEB_USB_STICK)
static bool file_exists(const char *path)
{
	struct fs_dirent ent;

	return fs_stat(path, &ent) == 0 && ent.type == FS_DIR_ENTRY_FILE;
}

static bool stick_ready(void)
{
	return disk_access_status(CONFIG_USBH_MSC_DISK_NAME) == DISK_STATUS_OK;
}

/* the page's entry point, plain or compressed (the server looks for both) */
static bool stick_has_page(void)
{
	return file_exists(USB_ROOT PAGE_DIR "/index.html") || file_exists(USB_ROOT PAGE_DIR "/index.html.gz");
}

/* The root changes only here, in one store: the stick when it is mounted with a page on it, else the flash. */
static void select_root(bool ready)
{
	bool stick_page = ready && usb_mounted && !usb_stale && stick_has_page();
	enum usb_pick pick = usb_pick_root(ready, usb_mounted, usb_stale, stick_page, flash_mounted);
	const char *want = pick == USB_PICK_STICK ? USB_ROOT : FLASH_ROOT;

	if (want != root) {
		LOG_INF("the page is served from %s", want);
	}
	if (pick == USB_PICK_NONE && !no_page_logged) {
		LOG_ERR("no page: %s is not mounted and the stick has none", flash_mnt.mnt_point);
	}
	no_page_logged = pick == USB_PICK_NONE;
	set_root(want);
}
#else
static bool stick_ready(void)
{
	return false;
}

/* No stick: the flash volume serves the page, if it is mounted. */
static void select_root(bool ready)
{
	ARG_UNUSED(ready);
	if (!flash_mounted && !no_page_logged) {
		LOG_ERR("no page: %s is not mounted", flash_mnt.mnt_point);
	}
	no_page_logged = !flash_mounted;
	set_root(FLASH_ROOT);
}
#endif

#if defined(CONFIG_ZSDR_WEB_USB_STICK)
/* The flash page first, then the volume out; the state follows the result, a failure is retried at the next poll. */
static int unmount_stick(void)
{
	int ret;

	set_root(FLASH_ROOT);
	ret = fs_unmount(&usb_mnt);
	if (ret != 0) {
		LOG_ERR("unmount %s: %d (retried)", usb_mnt.mnt_point, ret);
		usb_stale = true;
		return ret;
	}
	usb_mounted = false;
	usb_stale = false;
	return 0;
}

static int mount_stick(void)
{
	int ret = fs_mount(&usb_mnt);

	if (ret != 0) {
		LOG_ERR("mount %s: %d (not tried again until the stick is plugged in again)", usb_mnt.mnt_point, ret);
		usb_gave_up = true;
		return ret;
	}
	usb_gave_up = false;
	usb_mounted = true;
	return 0;
}

/* Returns true when a mount or unmount failed, so that the thread waits longer before it tries again. */
static bool poll_disk(void)
{
	bool ready = stick_ready();
	bool failed = false;

	k_mutex_lock(&disk_lock, K_FOREVER);
	if (!ready) {
		usb_gave_up = false;
	}
	switch (usb_next_act(ready, usb_mounted, usb_stale, usb_gave_up)) {
	case USB_ACT_UNMOUNT:
		failed = unmount_stick() != 0;
		if (!failed) {
			LOG_INF("stick removed");
		}
		break;
	case USB_ACT_MOUNT:
		failed = mount_stick() != 0;
		break;
	case USB_ACT_REFRESH:
	case USB_ACT_NONE:
		break;
	}
	select_root(ready);
	k_mutex_unlock(&disk_lock);
	return failed;
}

static void usb_entry(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	for (;;) {
		/* a failed mount is not tried again at every poll */
		k_msleep(poll_disk() ? 5000 : POLL_MS);
	}
}

#endif /* CONFIG_ZSDR_WEB_USB_STICK */

/*
 * In the multiapp host the host's own reads share the volume: they wait while it is mounted or formatted here and
 * skip their mount while this one holds it (apps.h). flash_release() tells what is true afterwards.
 */
#if defined(CONFIG_MULTIAPP_WEB)
static int flash_claim(void)
{
	return multiapp_drive_claim();
}

static void flash_release(void)
{
	multiapp_drive_hold(flash_mounted);
}
#else
static int flash_claim(void)
{
	return 0;
}

static void flash_release(void)
{
}
#endif

/* Mounts the flash volume and makes its www directory (MCUmgr's file put creates files, not directories). */
static int mount_flash(void)
{
	int ret = flash_claim();

	if (ret == 0) {
		ret = fs_mount(&flash_mnt);
	}
	if (ret != 0) {
		flash_release();
		return ret;
	}
	flash_mounted = true;
	flash_release();
	if (dir_exists("/FLASH:/www")) {
		return 0;
	}
	ret = fs_mkdir("/FLASH:/www");
	LOG_INF("created /FLASH:/www: %d", ret);
	return ret;
}

int usb_disk_init(const char **root_path)
{
	int ret = mount_flash();

	root_slot = root_path;
	set_root(FLASH_ROOT);
	if (ret != 0) {
		LOG_WRN("mount %s: %d (format it with `zsdr_web mkfs flash yes`)", flash_mnt.mnt_point, ret);
	}
#if defined(CONFIG_ZSDR_WEB_USB_STICK)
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
#endif
	return 0;
}

static int cmd_www(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
#if defined(CONFIG_ZSDR_WEB_USB_STICK)
	shell_print(sh, "the page is served from %s (stick %s)", root, usb_mounted ? "mounted" : "not mounted");
#else
	shell_print(sh, "the page is served from %s", root);
#endif
	return 0;
}

/* ---- shell: mkfs, cp, ls ---- */

#define MKFS_WORK_BYTES 32768
#define COPY_BYTES      4096
#define PATH_MAX_LEN    80
#define MAX_DEPTH       4

static uint8_t mkfs_work[MKFS_WORK_BYTES] ZSDR_PSRAM_NOINIT_ATTR __aligned(4);
#if defined(CONFIG_ZSDR_WEB_USB_STICK)
/* PSRAM like mkfs_work: only the shell's cp uses it, and the room in the internal RAM is needed. No DMA sees it (the
 * MSC class copies into its own transfer buffer). A read of the flash disk into PSRAM bounces through a k_malloc() of
 * the HAL (esp_flash_read), so cp from /FLASH needs a little of the system heap. */
static uint8_t copy_buf[COPY_BYTES] ZSDR_PSRAM_NOINIT_ATTR __aligned(4);
#endif

#if defined(CONFIG_ZSDR_WEB_USB_STICK)
static int format_stick(const struct shell *sh)
{
	MKFS_PARM opt = {.fmt = FM_FAT32 | FM_SFD, .n_fat = 1, .align = 0, .n_root = 0, .au_size = 32768};
	FRESULT res;
	int ret;

	if (disk_access_status(CONFIG_USBH_MSC_DISK_NAME) != DISK_STATUS_OK) {
		shell_error(sh, "no USB disk");
		return -ENODEV;
	}
	k_mutex_lock(&disk_lock, K_FOREVER);
	if (usb_mounted) {
		ret = unmount_stick();
		shell_print(sh, "unmount: %d", ret);
		if (ret != 0) {
			select_root(true);
			k_mutex_unlock(&disk_lock);
			return ret;
		}
	}
	shell_print(sh, "formatting FAT32, 32 KB clusters (takes a while)...");
	res = f_mkfs(CONFIG_USBH_MSC_DISK_NAME ":", &opt, mkfs_work, sizeof(mkfs_work));
	shell_print(sh, "f_mkfs: FRESULT %d", (int)res);
	ret = mount_stick();
	select_root(true);
	shell_print(sh, "mount %s: %d, the page is served from %s", usb_mnt.mnt_point, ret, root);
	k_mutex_unlock(&disk_lock);
	return (res == FR_OK && ret == 0) ? 0 : -EIO;
}
#endif /* CONFIG_ZSDR_WEB_USB_STICK */

/* The flash volume is small (FAT12/16, cluster size chosen by FatFs from the partition size). Its automatic mount
 * has no format flag on purpose: only this command formats it. */
static int format_flash(const struct shell *sh)
{
	MKFS_PARM opt = {.fmt = FM_FAT | FM_SFD, .n_fat = 1, .align = 0, .n_root = 0, .au_size = 0};
	uint32_t sector_count = 0;
	FRESULT res;
	int ret;

	k_mutex_lock(&disk_lock, K_FOREVER);
	if (flash_claim() != 0) {
		k_mutex_unlock(&disk_lock);
		shell_error(sh, "the volume is in use by the host, try again");
		return -EBUSY;
	}
	flash_mounted = fs_unmount(&flash_mnt) != 0 && flash_mounted;
	(void)disk_access_ioctl(FLASH_DISK_NAME, DISK_IOCTL_GET_SECTOR_COUNT, &sector_count);
	shell_print(sh, "formatting %s: %u sectors...", FLASH_DISK_NAME, (unsigned int)sector_count);
	res = f_mkfs(FLASH_DISK_NAME ":", &opt, mkfs_work, sizeof(mkfs_work));
	shell_print(sh, "f_mkfs: FRESULT %d", (int)res);
	ret = res == FR_OK ? mount_flash() : -EIO;
	shell_print(sh, "mount %s and create %s: %d", flash_mnt.mnt_point, FLASH_ROOT, ret);
	select_root(stick_ready());
	/* After a failed mkfs or mount the volume is not held: the host then mounts it for each read. */
	flash_release();
	k_mutex_unlock(&disk_lock);
	return ret;
}

/* Start of a command that writes a volume: refused once the host has agreed to stop the app (usb_disk.h). */
static int begin_disk_command(const struct shell *sh)
{
	int ret = usb_disk_command_begin();

	if (ret != 0) {
		shell_error(sh, "the app is being stopped: no disk command now");
	}
	return ret;
}

/* A command that writes a volume, held off from an unload of the app while it runs (usb_disk.h). */
static int run_disk_command(const struct shell *sh, int (*command)(const struct shell *sh))
{
	int ret = begin_disk_command(sh);

	if (ret != 0) {
		return ret;
	}
	ret = command(sh);
	usb_disk_command_end();
	return ret;
}

static int cmd_mkfs(const struct shell *sh, size_t argc, char **argv)
{
#if defined(CONFIG_ZSDR_WEB_USB_STICK)
	bool flash = argc > 2 && strcmp(argv[1], "flash") == 0;
	const char *confirm = argc > 1 ? argv[argc - 1] : "";

	if (strcmp(confirm, "yes") != 0 || argc > 3 || (argc == 3 && !flash)) {
		shell_error(sh, "this erases a volume: `zsdr_web mkfs yes` (USB stick) or `zsdr_web mkfs flash yes`");
		return -EINVAL;
	}
	return run_disk_command(sh, flash ? format_flash : format_stick);
#else
	if (argc != 3 || strcmp(argv[1], "flash") != 0 || strcmp(argv[2], "yes") != 0) {
		shell_error(sh, "this erases the volume: `zsdr_web mkfs flash yes`");
		return -EINVAL;
	}
	return run_disk_command(sh, format_flash);
#endif
}

#if defined(CONFIG_ZSDR_WEB_USB_STICK)
static int copy_file(const struct shell *sh, const char *src, const char *dst, size_t *total_bytes)
{
	struct fs_file_t input_file;
	struct fs_file_t output_file;
	size_t copied_bytes = 0;
	int ret;
	ssize_t read_bytes;

	fs_file_t_init(&input_file);
	fs_file_t_init(&output_file);
	ret = fs_open(&input_file, src, FS_O_READ);
	if (ret != 0) {
		shell_error(sh, "open %s: %d", src, ret);
		return ret;
	}
	ret = fs_open(&output_file, dst, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC);
	if (ret != 0) {
		shell_error(sh, "create %s: %d", dst, ret);
		(void)fs_close(&input_file);
		return ret;
	}
	while ((read_bytes = fs_read(&input_file, copy_buf, sizeof(copy_buf))) > 0) {
		ssize_t written_bytes = fs_write(&output_file, copy_buf, (size_t)read_bytes);

		if (written_bytes != read_bytes) {
			shell_error(sh, "write %s: %d", dst, (int)written_bytes);
			ret = written_bytes < 0 ? (int)written_bytes : -ENOSPC;
			break;
		}
		copied_bytes += (size_t)read_bytes;
	}
	if (read_bytes < 0) {
		shell_error(sh, "read %s: %d", src, (int)read_bytes);
		ret = (int)read_bytes;
	}
	(void)fs_close(&input_file);
	(void)fs_close(&output_file);
	shell_print(sh, "%s -> %s  %u bytes", src, dst, (unsigned int)copied_bytes);
	*total_bytes += copied_bytes;
	return ret;
}

static int copy_tree(const struct shell *sh, const char *src, const char *dst, size_t *total, int depth)
{
	struct fs_dirent source_stat;
	struct fs_dir_t dir;
	struct fs_dirent ent;
	char source_path[PATH_MAX_LEN];
	char dest_path[PATH_MAX_LEN];
	int ret = fs_stat(src, &source_stat);

	if (ret != 0) {
		shell_error(sh, "stat %s: %d", src, ret);
		return ret;
	}
	if (source_stat.type == FS_DIR_ENTRY_FILE) {
		return copy_file(sh, src, dst, total);
	}
	if (depth >= MAX_DEPTH) {
		shell_error(sh, "too deep: %s", src);
		return -ENAMETOOLONG;
	}
	if (!dir_exists(dst)) {
		ret = fs_mkdir(dst);
		if (ret != 0) {
			shell_error(sh, "mkdir %s: %d", dst, ret);
			return ret;
		}
	}
	fs_dir_t_init(&dir);
	ret = fs_opendir(&dir, src);
	if (ret != 0) {
		shell_error(sh, "opendir %s: %d", src, ret);
		return ret;
	}
	while (ret == 0 && fs_readdir(&dir, &ent) == 0 && ent.name[0] != '\0') {
		if (snprintf(source_path, sizeof(source_path), "%s/%s", src, ent.name) >= (int)sizeof(source_path) ||
		    snprintf(dest_path, sizeof(dest_path), "%s/%s", dst, ent.name) >= (int)sizeof(dest_path)) {
			shell_error(sh, "path too long: %s", ent.name);
			ret = -ENAMETOOLONG;
			break;
		}
		ret = copy_tree(sh, source_path, dest_path, total, depth + 1);
	}
	(void)fs_closedir(&dir);
	return ret;
}

static int cmd_cp(const struct shell *sh, size_t argc, char **argv)
{
	const char *src = argc > 1 ? argv[1] : FLASH_ROOT;
	const char *dst = argc > 2 ? argv[2] : USB_ROOT;
	size_t total = 0;
	int ret;

	if (path_is_inside(dst, src)) {
		shell_error(sh, "%s is %s: a tree is not copied into itself", dst, strcmp(dst, src) == 0 ? "the source" : "inside it");
		return -EINVAL;
	}
	ret = begin_disk_command(sh);
	if (ret != 0) {
		return ret;
	}
	k_mutex_lock(&disk_lock, K_FOREVER);
	ret = copy_tree(sh, src, dst, &total, 0);
	shell_print(sh, "copied %u bytes: %d", (unsigned int)total, ret);
	select_root(stick_ready());
	k_mutex_unlock(&disk_lock);
	usb_disk_command_end();
	shell_print(sh, "the page is served from %s", root);
	return ret;
}

/* Removes a tree, one entry at a time: the directory is read again after each removal, which FAT may reorder. */
static int remove_tree(const struct shell *sh, const char *path, int depth)
{
	struct fs_dirent stat;
	struct fs_dir_t dir;
	struct fs_dirent ent;
	char child[PATH_MAX_LEN];
	int ret = fs_stat(path, &stat);

	if (ret != 0) {
		shell_error(sh, "stat %s: %d", path, ret);
		return ret;
	}
	if (stat.type == FS_DIR_ENTRY_DIR && depth >= MAX_DEPTH) {
		shell_error(sh, "too deep: %s", path);
		return -ENAMETOOLONG;
	}
	while (stat.type == FS_DIR_ENTRY_DIR) {
		fs_dir_t_init(&dir);
		ret = fs_opendir(&dir, path);
		if (ret != 0) {
			shell_error(sh, "opendir %s: %d", path, ret);
			return ret;
		}
		ent.name[0] = '\0';
		(void)fs_readdir(&dir, &ent);
		(void)fs_closedir(&dir);
		if (ent.name[0] == '\0') {
			break;
		}
		if (snprintf(child, sizeof(child), "%s/%s", path, ent.name) >= (int)sizeof(child)) {
			shell_error(sh, "path too long: %s", ent.name);
			return -ENAMETOOLONG;
		}
		ret = remove_tree(sh, child, depth + 1);
		if (ret != 0) {
			return ret;
		}
	}
	ret = fs_unlink(path);
	if (ret != 0) {
		shell_error(sh, "remove %s: %d", path, ret);
	}
	return ret;
}

static int cmd_rm(const struct shell *sh, size_t argc, char **argv)
{
	int ret;

	ARG_UNUSED(argc);
	if (!path_is_removable(argv[1])) {
		shell_error(sh, "only a path below /USB:/www/ can be removed");
		return -EINVAL;
	}
	ret = begin_disk_command(sh);
	if (ret != 0) {
		return ret;
	}
	k_mutex_lock(&disk_lock, K_FOREVER);
	ret = remove_tree(sh, argv[1], 0);
	k_mutex_unlock(&disk_lock);
	usb_disk_command_end();
	shell_print(sh, "removed %s: %d", argv[1], ret);
	return ret;
}

#endif /* CONFIG_ZSDR_WEB_USB_STICK */

static int cmd_ls(const struct shell *sh, size_t argc, char **argv)
{
	const char *path = argc > 1 ? argv[1] : root;
	struct fs_dir_t dir;
	struct fs_dirent ent;
	int ret;

	fs_dir_t_init(&dir);
	ret = fs_opendir(&dir, path);
	if (ret != 0) {
		shell_error(sh, "opendir %s: %d", path, ret);
		return ret;
	}
	while (fs_readdir(&dir, &ent) == 0 && ent.name[0] != '\0') {
		if (ent.type == FS_DIR_ENTRY_DIR) {
			shell_print(sh, "%10s  %s/", "<dir>", ent.name);
		} else {
			shell_print(sh, "%10u  %s", (unsigned int)ent.size, ent.name);
		}
	}
	(void)fs_closedir(&dir);
	return 0;
}

#if defined(CONFIG_ZSDR_WEB_USB_STICK)
SHELL_STATIC_SUBCMD_SET_CREATE(zsdr_web_cmds, SHELL_CMD(www, NULL, "the directory the page is served from", cmd_www),
			       SHELL_CMD_ARG(mkfs, NULL,
					"yes | flash yes: format the USB disk (FAT32) or the flash volume (erases it)",
					cmd_mkfs, 1, 2),
			       SHELL_CMD_ARG(cp, NULL, "[src [dst]]: copy a tree, default /FLASH:/www to /USB:/www",
					cmd_cp, 1, 2),
			       SHELL_CMD_ARG(rm, NULL, "path: remove a file or tree below /USB:/www/", cmd_rm, 2, 0),
			       SHELL_CMD_ARG(ls, NULL, "[path]: list a directory with sizes", cmd_ls, 1, 1),
			       SHELL_SUBCMD_SET_END);
#else
SHELL_STATIC_SUBCMD_SET_CREATE(zsdr_web_cmds, SHELL_CMD(www, NULL, "the directory the page is served from", cmd_www),
			       SHELL_CMD_ARG(mkfs, NULL, "flash yes: format the flash volume (erases it)", cmd_mkfs, 3, 0),
			       SHELL_CMD_ARG(ls, NULL, "[path]: list a directory with sizes", cmd_ls, 1, 1),
			       SHELL_SUBCMD_SET_END);
#endif
SHELL_CMD_REGISTER(zsdr_web, &zsdr_web_cmds, "browser SDR", NULL);
