/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * DNS-SD advertisement of a service of the board (_http._tcp, _vita49._udp), so that avahi-browse, a GUI browser or
 * macOS Bonjour lists every board. Include it in exactly one file of an image and define each service there with
 * APP_DNS_SD_DEFINE. The instance name is the hostname (zsdr<mac>): Zephyr builds the SRV target and the address
 * records as "<instance>.local", so the two must be equal. The hostname gets its MAC postfix after the build, so the
 * instance is copied at start and on every change.
 * The responder reads the name on its own thread while the event thread renames, and dns_sd.c walks the instance
 * several times per answer. Two records per service take turns: a rename fills the idle one, opens its port, closes
 * the old one's port (dns_sd.c skips a record with port 0) and leaves the old name untouched, so a reader that started
 * on it still sees one consistent name.
 * app_dns_sd_set_port() opens or closes the active record (port 0: not announced) and remembers the port, so a
 * rename while closed leaves the service closed. The records are defined in the host image: DNS_SD_REGISTER_SERVICE
 * adds to a linker section of the image, which a loaded extension cannot do.
 * One window is left: dns_sd.c reads the port twice (the zero check, then the SRV rdata), so a rename or a close
 * between the two reads can send one SRV answer with port 0. Renames happen about once, at boot.
 */

#ifndef APP_DNS_SD_H_
#define APP_DNS_SD_H_

#ifdef CONFIG_MDNS_RESPONDER_DNS_SD

#include <string.h>

#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/net/dns_sd.h>
#include <zephyr/net/hostname.h>
#include <zephyr/net/net_event.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/sys/barrier.h>
#include <zephyr/sys/util.h>

#define APP_DNS_SD_RECORDS 2

struct app_dns_sd {
	char name[APP_DNS_SD_RECORDS][NET_HOSTNAME_MAX_LEN + 1];
	/* Big endian; 0 for the record that is idle, and for both while the service is closed. */
	uint16_t port_be[APP_DNS_SD_RECORDS];
	/* Host order; 0: closed */
	uint16_t port;
	uint8_t active;
	struct k_spinlock lock;
	struct net_mgmt_event_callback callback;
};

/*
 * The responder reads port and name without the lock, so a rename keeps this order: close the old record, write the
 * new name into the idle one (nobody reads it, its port is 0), a full barrier, open it, switch. Never both records
 * are open, and a record is never open while its name is being written.
 */
static inline void app_dns_sd_copy_hostname(struct app_dns_sd *service)
{
	const char *hostname = net_hostname_get();

	K_SPINLOCK(&service->lock) {
		uint8_t old = service->active;
		uint8_t idle = 1U - old;

		if (strncmp(service->name[old], hostname, sizeof(service->name[0]) - 1) != 0) {
			service->port_be[old] = 0U;
			strncpy(service->name[idle], hostname, sizeof(service->name[idle]) - 1);
			barrier_dmem_fence_full();
			service->port_be[idle] = sys_cpu_to_be16(service->port);
			service->active = idle;
		}
	}
}

/* Open the service on @p port (host order), or close it with 0. */
static inline void app_dns_sd_set_port(struct app_dns_sd *service, uint16_t port)
{
	K_SPINLOCK(&service->lock) {
		service->port = port;
		service->port_be[service->active] = sys_cpu_to_be16(port);
	}
}

static inline void app_dns_sd_on_event(struct net_mgmt_event_callback *callback, uint64_t event,
				       struct net_if *iface)
{
	ARG_UNUSED(event);
	ARG_UNUSED(iface);
	app_dns_sd_copy_hostname(CONTAINER_OF(callback, struct app_dns_sd, callback));
}

/*
 * The struct is zero data (bss), so that the S31 web image, which has no spare byte in the internal RAM group that holds
 * initialized data, does not grow it. The callback is added before the first copy, so a hostname set in between is
 * not lost; the copy sees the empty name, fills the idle record and opens it on the port.
 */
static inline void app_dns_sd_start(struct app_dns_sd *service, uint16_t initial_port)
{
	K_SPINLOCK(&service->lock) {
		service->port = initial_port;
	}
	net_mgmt_init_event_callback(&service->callback, app_dns_sd_on_event, NET_EVENT_HOSTNAME_CHANGED);
	net_mgmt_add_event_callback(&service->callback);
	app_dns_sd_copy_hostname(service);
}

/*
 * One service as the variable @p id, announced as <type>.<proto>.local on @p initial_port (0: closed until
 * app_dns_sd_set_port()). @p txt is a literal in the DNS TXT encoding (a length byte before each key=value).
 */
#define APP_DNS_SD_DEFINE(id, type, proto, txt, initial_port)                                                         \
	static struct app_dns_sd id;                                                                                         \
	DNS_SD_REGISTER_SERVICE(id##_0, id.name[0], type, proto, "local", txt, &id.port_be[0]);                              \
	DNS_SD_REGISTER_SERVICE(id##_1, id.name[1], type, proto, "local", txt, &id.port_be[1]);                              \
	static int id##_start(void)                                                                                          \
	{                                                                                                                    \
		app_dns_sd_start(&id, initial_port);                                                                                \
		return 0;                                                                                                           \
	}                                                                                                                    \
	SYS_INIT(id##_start, APPLICATION, 99)

#else

/* Without the responder nothing is announced; the includer guards what uses the variable. */
#define APP_DNS_SD_DEFINE(id, type, proto, txt, initial_port)

#endif /* CONFIG_MDNS_RESPONDER_DNS_SD */

#endif /* APP_DNS_SD_H_ */
