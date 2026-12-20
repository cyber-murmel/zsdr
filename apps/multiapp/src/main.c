/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * multiapp host (doc/apps/multiapp-internals.md): the USB shell and DFU, the radio, and the
 * apps built as extensions (apps.c).
 */

#include <zephyr/app_version.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "app_cpu.h"
#if defined(CONFIG_USB_DEVICE_STACK_NEXT)
#include "app_usb.h"
#endif
#include "apps.h"
#if defined(CONFIG_APP_NET_FALLBACK)
#include "app_net_fallback.h"
#include <zephyr/device.h>
#include <zephyr/net/ethernet.h>
#endif
#include "gitver.h"
#include "watchdog.h"

LOG_MODULE_DECLARE(multiapp, LOG_LEVEL_INF);

#if defined(CONFIG_APP_NET_FALLBACK)
/* The USB network (S3) or the Ethernet MAC (S31); never the Wi-Fi interface, which is an Ethernet L2 interface too (wifi_netif.c) */
static struct net_if *fallback_iface(void)
{
#if DT_NODE_HAS_STATUS(DT_NODELABEL(cdc_ncm_eth0), okay)
	return net_if_lookup_by_dev(DEVICE_DT_GET(DT_NODELABEL(cdc_ncm_eth0)));
#elif DT_NODE_HAS_STATUS(DT_NODELABEL(eth), okay)
	return net_if_lookup_by_dev(DEVICE_DT_GET(DT_NODELABEL(eth)));
#else
	return NULL;
#endif
}
#endif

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
#if defined(CONFIG_APP_NET_FALLBACK)
	int fallback_ret = app_net_fallback_start(fallback_iface());

	if (fallback_ret != 0) {
		LOG_WRN("address fallback not started: %d", fallback_ret);
	}
#endif
	multiapp_usb_up();
	multiapp_note_main_stack();
	return 0;
}
