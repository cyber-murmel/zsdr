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
#include <zephyr/net/dhcpv4.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/hostname.h>
#endif
#include "gitver.h"
#include "watchdog.h"

LOG_MODULE_DECLARE(multiapp, LOG_LEVEL_INF);

#if defined(CONFIG_APP_NET_FALLBACK)
/* The Ethernet MAC (S31) and the USB network (S3, S31); never the Wi-Fi interface, which is an Ethernet L2 interface too (wifi_netif.c) */
static struct net_if *ethernet_iface(void)
{
#if DT_NODE_HAS_STATUS(DT_NODELABEL(eth), okay)
	return net_if_lookup_by_dev(DEVICE_DT_GET(DT_NODELABEL(eth)));
#else
	return NULL;
#endif
}

static struct net_if *usb_network_iface(void)
{
#if DT_NODE_HAS_STATUS(DT_NODELABEL(cdc_ncm_eth0), okay) && defined(CONFIG_USBD_CDC_NCM_CLASS)
	return net_if_lookup_by_dev(DEVICE_DT_GET(DT_NODELABEL(cdc_ncm_eth0)));
#else
	return NULL;
#endif
}

/* The client net_config_init() started on main. A USB network class turns the automatic init off (NET_CONFIG_AUTO_INIT),
 * and nothing else asks for a lease: the Ethernet needs one, the USB network must not have one (the PC at the other end
 * is no DHCP server unless the user made it one). A lease takes the fallback's IPv4 address away (app_net_fallback.h). */
static void start_dhcp_client(struct net_if *ethernet)
{
	if (!IS_ENABLED(CONFIG_NET_DHCPV4) || IS_ENABLED(CONFIG_NET_CONFIG_AUTO_INIT)) {
		return;
	}
	LOG_INF("Running dhcpv4 client on Ethernet");
	net_dhcpv4_start(ethernet);
}

/* The name has the postfix of the first link address any interface sets, and the USB network sets a random one
 * before the Ethernet driver comes up: with NET_HOSTNAME_UNIQUE_UPDATE the last setting wins, and this one is the
 * last (it also undoes the USB network's own MAC, set before it). The Ethernet is the board's identity, the USB network the
 * name of a board without one. The mDNS responder, the DNS-SD record and the Host check read the name at each use. */
static void name_after(struct net_if *iface)
{
	const struct net_linkaddr *link = net_if_get_link_addr(iface);
	int ret;

	if (!IS_ENABLED(CONFIG_NET_HOSTNAME_UNIQUE_UPDATE)) {
		return;
	}
	ret = net_hostname_set_postfix(link->addr, link->len);
	if (ret != 0) {
		LOG_WRN("host name not set from the link address: %d", ret);
	}
}

/* A PC remembers the board by its MAC: the USB network gets one from the chip ID, not a new random one at every boot.
 * The interface stays down: the caller brings it up once the name is final. */
static void usb_network_mac_set_down(struct net_if *usb)
{
	int ret;

	/* the MAC may only change while the interface is down */
	(void)net_if_down(usb);
	ret = app_net_mac_set(usb);
	if (ret != 0) {
		LOG_WRN("USB network MAC not set: %d", ret);
	}
}

/* Each interface a board has takes the fallback addresses by itself (app_net_fallback.h): Ethernet first. The order
 * matters: the slot an interface gets at its start scopes its ID, so its ULA and IPv4 candidate follow the order of the
 * starts (the Ethernet's are the board's own, as with one interface): keep this order. The start itself is safe for
 * concurrent callers.
 * The USB network's MAC comes first and the interface stays down until the name is back: the MAC renames the board
 * and every event of the interface going up would carry that name to the DNS-SD record and the Host check. */
static void start_fallbacks(void)
{
	struct net_if *const ethernet = ethernet_iface();
	struct net_if *usb = usb_network_iface();
	bool usb_down = false;
	int ret;

	if (usb != NULL && !multiapp_usb_network_wanted()) {
		/* the class is not registered: the interface reads up with no host behind it and must take no address */
		(void)net_if_down(usb);
		usb = NULL;
	}
	if (usb != NULL && IS_ENABLED(CONFIG_SOC_SERIES_ESP32S31)) {
		usb_network_mac_set_down(usb);
		usb_down = true;
	}
	/* the Ethernet is the board's identity, the USB network the name of a board without one */
	if (ethernet != NULL) {
		/* the default interface (the watchdog, the host name, the VRT extension) is the Ethernet MAC, not the first
		 * one to register */
		net_if_set_default(ethernet);
		name_after(ethernet);
	} else if (usb != NULL) {
		name_after(usb);
	}
	if (usb_down) {
		(void)net_if_up(usb);
	}
	if (ethernet != NULL) {
		start_dhcp_client(ethernet);
		ret = app_net_fallback_start(ethernet);
		if (ret != 0) {
			LOG_WRN("address fallback not started on Ethernet: %d", ret);
		}
	}
	if (usb == NULL) {
		return;
	}
	ret = app_net_fallback_start(usb);
	if (ret != 0) {
		LOG_WRN("address fallback not started on the USB network: %d", ret);
	}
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
	/* The USB device is the network only (no DFU, no trial watchdog): the network is the way in. */
	multiapp_web_start();
	multiapp_wdt_start();
#endif
#if defined(CONFIG_APP_NET_FALLBACK)
	start_fallbacks();
#endif
	multiapp_usb_up();
	multiapp_note_main_stack();
	return 0;
}
