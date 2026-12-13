/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * MCUmgr over UDP (lib/app_common/net/mcumgr.conf) behind the arm gate of apps/multiapp/src/netsvc.c, reduced to what
 * this image needs: every command is refused ("access denied") until `mcumgr arm <minutes>` on the shell, and file
 * access is limited to the volumes /FLASH: and /USB:. A reboot disarms. Unlike multiapp, nothing here knows a stream:
 * a flash write stalls the cache for a moment, so do not transfer while the browser listens.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/mgmt/mcumgr/mgmt/callbacks.h>
#include <zephyr/fs/fs.h>
#include <zephyr/mgmt/mcumgr/grp/fs_mgmt/fs_mgmt_callbacks.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/atomic.h>

LOG_MODULE_REGISTER(mcumgr_gate, LOG_LEVEL_INF);

#define MAX_MINUTES 60

/* Uptime second (+1) up to which the gate is open; 0 is closed. */
static atomic_t armed_until;

static uint32_t now_s(void)
{
	return (uint32_t)(k_uptime_get() / MSEC_PER_SEC) + 1U;
}

static bool armed(void)
{
	uint32_t until_s = (uint32_t)atomic_get(&armed_until);

	return until_s != 0U && (int32_t)(until_s - now_s()) > 0;
}

static enum mgmt_cb_return deny(int32_t *result_code)
{
	*result_code = MGMT_ERR_EACCESSDENIED;
	return MGMT_CB_ERROR_RC;
}

static enum mgmt_cb_return cmd_recv(uint32_t event, enum mgmt_cb_return prev, int32_t *result_code,
				    uint16_t *group, bool *abort_more, void *data, size_t size)
{
	ARG_UNUSED(event);
	ARG_UNUSED(group);
	ARG_UNUSED(abort_more);
	ARG_UNUSED(data);
	ARG_UNUSED(size);
	if (prev != MGMT_CB_OK || armed()) {
		return prev;
	}
	LOG_WRN("MCUmgr command refused: disarmed");
	return deny(result_code);
}

static bool path_ok(const char *path)
{
	return (strncmp(path, "/FLASH:/", 8) == 0 || strncmp(path, "/USB:/", 6) == 0) && strstr(path, "..") == NULL;
}

/* The directories above a file that is about to be written, so that `fs put /USB:/www/a.js` needs no mkdir. */
static void make_parents(const char *path)
{
	char dir[CONFIG_MCUMGR_GRP_FS_PATH_LEN + 1];
	size_t path_length_chars = strlen(path);

	if (path_length_chars >= sizeof(dir)) {
		return;
	}
	memcpy(dir, path, path_length_chars + 1U);
	/* the first '/' ends the mount point ("/USB:"), the one after it the first directory */
	for (size_t i = strcspn(dir + 1, "/") + 2U; i < path_length_chars; i++) {
		if (dir[i] == '/') {
			dir[i] = '\0';
			(void)fs_mkdir(dir);
			dir[i] = '/';
		}
	}
}

static enum mgmt_cb_return file_access(uint32_t event, enum mgmt_cb_return prev, int32_t *result_code,
				       uint16_t *group, bool *abort_more, void *data, size_t size)
{
	const struct fs_mgmt_file_access *req = data;

	ARG_UNUSED(event);
	ARG_UNUSED(group);
	ARG_UNUSED(abort_more);
	ARG_UNUSED(size);
	if (prev != MGMT_CB_OK) {
		return prev;
	}
	if (path_ok(req->filename)) {
		if (req->access == FS_MGMT_FILE_ACCESS_WRITE) {
			make_parents(req->filename);
		}
		return prev;
	}
	LOG_WRN("MCUmgr file access refused: %s", req->filename);
	return deny(result_code);
}

static struct mgmt_callback cb_cmd = {.callback = cmd_recv, .event_id = MGMT_EVT_OP_CMD_RECV};
static struct mgmt_callback cb_fs = {.callback = file_access, .event_id = MGMT_EVT_OP_FS_MGMT_FILE_ACCESS};

static int netsvc_init(void)
{
	mgmt_callback_register(&cb_cmd);
	mgmt_callback_register(&cb_fs);
	return 0;
}
SYS_INIT(netsvc_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

static int cmd_arm(const struct shell *sh, size_t argc, char **argv)
{
	char *end;
	long minutes = strtol(argv[1], &end, 10);

	ARG_UNUSED(argc);
	if (*end != '\0' || minutes < 1 || minutes > MAX_MINUTES) {
		shell_error(sh, "minutes: 1 to %d", MAX_MINUTES);
		return -EINVAL;
	}
	atomic_set(&armed_until, (atomic_val_t)(now_s() + (uint32_t)minutes * 60U));
	shell_print(sh, "MCUmgr armed for %ld min (UDP port %d)", minutes, CONFIG_MCUMGR_TRANSPORT_UDP_PORT);
	return 0;
}

static int cmd_disarm(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	atomic_set(&armed_until, 0);
	shell_print(sh, "MCUmgr disarmed");
	return 0;
}

static int cmd_status(const struct shell *sh, size_t argc, char **argv)
{
	uint32_t until_s = (uint32_t)atomic_get(&armed_until);

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	if (armed()) {
		shell_print(sh, "armed, %u s left", (unsigned int)(until_s - now_s()));
	} else {
		shell_print(sh, "disarmed");
	}
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(mcumgr_cmds,
	SHELL_CMD_ARG(arm, NULL, "<minutes 1.." STRINGIFY(MAX_MINUTES) ">: answer MCUmgr commands", cmd_arm, 2, 0),
	SHELL_CMD(disarm, NULL, "Refuse every MCUmgr command", cmd_disarm),
	SHELL_CMD(status, NULL, "The gate", cmd_status),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(mcumgr, &mcumgr_cmds, "MCUmgr (SMP over UDP) arm gate", NULL);
