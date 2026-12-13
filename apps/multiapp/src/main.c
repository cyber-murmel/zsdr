/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * multiapp host (doc/apps/multiapp-internals.md): the USB shell and DFU, the radio, and the
 * apps built as extensions (apps.c).
 */

#include <zephyr/app_version.h>
#include <zephyr/kernel.h>

#include "app_cpu.h"
#if defined(CONFIG_USB_DEVICE_STACK_NEXT)
#include "app_usb.h"
#endif
#include "apps.h"
#include "gitver.h"
#include "watchdog.h"

int main(void)
{
	char ver[48];

	gitver_text(ver, sizeof(ver));
	printk("multiapp %s\n", ver);
	multiapp_wdt_report_reset();
	/*
	 * Before USB and the watchdog, whose interrupts land on the CPU that allocates them: CPU 1 is
	 * the radio's, whose ring masks interrupts. This thread could otherwise come back on it from
	 * anything that makes it wait, such as stopping the shell (src/apps.c).
	 */
	app_cpu_pin_system_threads(0);
	app_cpu_pin_self(0);
	/*
	 * The files while the flash is the host's alone, then the app and the modules it needs, the
	 * radio among them, before USB, whose classes call its handlers (osmosdr's).
	 */
	(void)multiapp_drive_scan();
	/* Without an app (none asked for, or it failed) the PC still has the volume as a USB drive. */
	(void)multiapp_boot();
#if defined(CONFIG_USB_DEVICE_STACK_NEXT)
	/* The USB shell and DFU, and the trial watchdog that reverts an image that hangs. */
	if (app_usb_init() != 0) {
		printk("multiapp: usb init failed\n");
	}
#endif
#if defined(CONFIG_MULTIAPP_WEB)
	/* No USB device (a host only) and no trial watchdog: the network is the way in. */
	multiapp_web_start();
	multiapp_wdt_start();
#endif
	multiapp_usb_up();
	multiapp_note_main_stack();
	return 0;
}
