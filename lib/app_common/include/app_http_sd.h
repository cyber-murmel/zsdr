/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * DNS-SD advertisement of the board's HTTP server (_http._tcp), so that avahi-browse, a GUI browser or macOS Bonjour
 * lists every board. Include it in exactly one file of an image and define APP_HTTP_SD_PORT first. The instance name is
 * the hostname (zsdr<mac>): Zephyr builds the SRV target and the address records as "<instance>.local", so the two must
 * be equal. The hostname gets its MAC postfix after the build, so the instance is copied at start and on every change.
 * The responder reads the name on its own thread while the event thread renames, and dns_sd.c walks the instance
 * several times per answer. Two records take turns: a rename fills the idle one, opens its port, closes the old one's
 * port (dns_sd.c skips a record with port 0) and leaves the old name untouched, so a reader that started on it still
 * sees one consistent name.
 * One window is left: dns_sd.c reads the port twice (the zero check, then the SRV rdata), so a rename between the two
 * reads can send one SRV answer with port 0. Renames happen about once, at boot.
 */

#ifndef APP_HTTP_SD_H_
#define APP_HTTP_SD_H_

#ifdef CONFIG_MDNS_RESPONDER_DNS_SD

#include <string.h>

#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/net/dns_sd.h>
#include <zephyr/net/hostname.h>
#include <zephyr/net/net_event.h>
#include <zephyr/net/net_mgmt.h>

#ifndef APP_HTTP_SD_PORT
#error "define APP_HTTP_SD_PORT before including app_http_sd.h"
#endif

#define APP_HTTP_SD_RECORDS 2

static char app_http_sd_name[APP_HTTP_SD_RECORDS][NET_HOSTNAME_MAX_LEN + 1] = {CONFIG_NET_HOSTNAME};
/* Big endian; 0 for the record that is idle. */
static uint16_t app_http_sd_port[APP_HTTP_SD_RECORDS] = {sys_cpu_to_be16(APP_HTTP_SD_PORT), 0U};
static uint8_t app_http_sd_active;
static struct k_spinlock app_http_sd_lock;
static struct net_mgmt_event_callback app_http_sd_callback;

static void app_http_sd_copy_hostname(void)
{
	const char *hostname = net_hostname_get();

	K_SPINLOCK(&app_http_sd_lock) {
		uint8_t idle = 1U - app_http_sd_active;

		if (strncmp(app_http_sd_name[app_http_sd_active], hostname,
			    sizeof(app_http_sd_name[0]) - 1) != 0) {
			strncpy(app_http_sd_name[idle], hostname, sizeof(app_http_sd_name[idle]) - 1);
			app_http_sd_port[idle] = sys_cpu_to_be16(APP_HTTP_SD_PORT);
			app_http_sd_port[app_http_sd_active] = 0U;
			app_http_sd_active = idle;
		}
	}
}

static void app_http_sd_on_event(struct net_mgmt_event_callback *callback, uint64_t event, struct net_if *iface)
{
	ARG_UNUSED(callback);
	ARG_UNUSED(event);
	ARG_UNUSED(iface);
	app_http_sd_copy_hostname();
}

static int app_http_sd_init(void)
{
	app_http_sd_copy_hostname();
	net_mgmt_init_event_callback(&app_http_sd_callback, app_http_sd_on_event, NET_EVENT_HOSTNAME_CHANGED);
	net_mgmt_add_event_callback(&app_http_sd_callback);
	return 0;
}

SYS_INIT(app_http_sd_init, APPLICATION, 99);

/* TXT: one key, "path=/" (length byte first) */
DNS_SD_REGISTER_SERVICE(app_http_sd_0, app_http_sd_name[0], "_http", "_tcp", "local", "\x06" "path=/",
			&app_http_sd_port[0]);
DNS_SD_REGISTER_SERVICE(app_http_sd_1, app_http_sd_name[1], "_http", "_tcp", "local", "\x06" "path=/",
			&app_http_sd_port[1]);

#endif /* CONFIG_MDNS_RESPONDER_DNS_SD */

#endif /* APP_HTTP_SD_H_ */
