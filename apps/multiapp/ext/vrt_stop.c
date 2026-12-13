/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The web build's vrt_49_2 has no stop yet: its network callbacks and threads would point into the extension's memory
 * once the host freed it. A stop that fails makes the host reboot into the next app instead (app_stop() and
 * multiapp_request() in src/apps.c). Left out of the standalone image, which is not an extension.
 */

#include <errno.h>

int multiapp_app_stop(void)
{
	return -EBUSY;
}
