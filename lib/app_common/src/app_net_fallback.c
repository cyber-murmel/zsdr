/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The glue of app_net_fallback_core.c to the network stack. The net_mgmt callbacks only record and schedule: the work
 * item reads the facts (link, lease, routers, prefixes) from the stack and feeds the state machine, so nothing here
 * blocks on the system work queue (it feeds the liveness watchdog).
 */

#include <errno.h>
#include <string.h>

#include <zephyr/drivers/hwinfo.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_core.h>
#include <zephyr/net/net_event.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/ethernet_mgmt.h>
#include <zephyr/sys/atomic.h>

#include "app_net_fallback.h"
#include "app_net_fallback_core.h"

LOG_MODULE_REGISTER(app_net_fallback, LOG_LEVEL_INF);

#define PREFIX_LEN_BITS     64U
#define PREFIX_LIFETIME_S   1800U
#define WITHDRAWN_LIFETIME_S 1U

#define DEVICE_ID_MAX 16U

/* One state per interface: its own ULA, IPv4 candidate, timer and state machine, driven by its own events. */
struct fb_iface {
	struct net_if *iface;
	struct app_nf machine;
	struct net_in_addr ipv4;
	bool ipv6_held;
	bool ipv4_held;
	/* the RA that carries the prefix went out (it needs a preferred link-local address) */
	bool announced;
	bool timer_due;
	/* our IPv4 candidate as the 32 bits of its address, 0 when none is held: the events name the address they are about */
	atomic_t candidate;
	atomic_t refused;
	atomic_t went_down;
	struct k_work event_work;
	struct k_work_delayable timer_work;
};

/* The Ethernet MAC and the USB network: more would be Wi-Fi, which never takes the fallback. A build without an
 * Ethernet driver (the S3) has the USB network alone. */
#define FB_IFACES (IS_ENABLED(CONFIG_ETH_DRIVER) ? 2 : 1)

static struct fb_iface fbs[FB_IFACES];
static struct net_mgmt_event_callback if_cb, ipv4_cb, ipv6_cb;
static bool events_registered;
/* the chip's ID, read once: every interface scopes it by its slot */
static uint8_t chip_id[DEVICE_ID_MAX];
static size_t chip_id_len;

/* The interface's ID (the chip's, scoped by its slot), made where it is used: no copy per interface in RAM. */
static size_t scoped_id(const struct fb_iface *f, uint8_t id[DEVICE_ID_MAX])
{
	return app_nf_scoped_id(chip_id, chip_id_len, (unsigned int)(f - fbs), id, DEVICE_ID_MAX);
}

/* The interface's ULA, derived where it is used: it takes no RAM per interface. */
static struct net_in6_addr ula_of(const struct fb_iface *f)
{
	uint8_t id[DEVICE_ID_MAX];
	size_t id_len = scoped_id(f, id);
	struct net_in6_addr ula;

	app_nf_ula_address(id, id_len, ula.s6_addr);
	return ula;
}

static bool is_link_local_ipv6(const struct net_in6_addr *address)
{
	return net_ipv6_is_ll_addr(address);
}

#if defined(CONFIG_NET_IPV4)
/* Any lease counts while waiting (its probe time is no silence); only a preferred one withdraws an active board */
static bool has_lease(struct fb_iface *f, bool preferred_only)
{
	struct net_if_ipv4 *ipv4 = f->iface->config.ip.ipv4;

	if (ipv4 == NULL) {
		return false;
	}
	for (int i = 0; i < NET_IF_MAX_IPV4_ADDR; i++) {
		struct net_if_addr *address = &ipv4->unicast[i].ipv4;

		if (address->is_used && !net_ipv4_is_ll_addr(&address->address.in_addr) &&
		    (!preferred_only || address->addr_state == NET_ADDR_PREFERRED)) {
			return true;
		}
	}
	return false;
}
#else
static bool has_lease(struct fb_iface *f, bool preferred_only)
{
	ARG_UNUSED(f);
	ARG_UNUSED(preferred_only);
	return false;
}
#endif

static bool has_default_router(struct fb_iface *f)
{
	return net_if_ipv6_router_find_default(f->iface, NULL) != NULL;
}

/* A prefix that is neither link-local nor ours: a router's, or another board's */
static bool is_foreign_prefix(struct fb_iface *f, const struct net_if_ipv6_prefix *prefix)
{
	struct net_in6_addr ula = ula_of(f);

	return prefix->is_used && !is_link_local_ipv6(&prefix->prefix) &&
	       memcmp(prefix->prefix.s6_addr, ula.s6_addr, APP_NF_IPV6_PREFIX_LEN) != 0;
}

static bool has_foreign_prefix(struct fb_iface *f)
{
	struct net_if_ipv6 *ipv6 = f->iface->config.ip.ipv6;

	if (ipv6 == NULL) {
		return false;
	}
	for (int i = 0; i < NET_IF_MAX_IPV6_PREFIX; i++) {
		if (is_foreign_prefix(f, &ipv6->prefix[i])) {
			return true;
		}
	}
	return false;
}

/*
 * The stack keeps the routers and prefixes it learned across a link down (iface_ipv6_stop() only removes the
 * autoconfigured addresses). A board moved from a LAN to a direct cable would hear that old router and never take the
 * fallback, so what was learned before the link went down goes.
 */
static void forget_learned_ipv6(struct fb_iface *f)
{
	struct net_if_ipv6 *ipv6 = f->iface->config.ip.ipv6;
	struct net_if_router *router;

	for (int i = 0; i < CONFIG_NET_MAX_ROUTERS; i++) {
		router = net_if_ipv6_router_find_default(f->iface, NULL);
		if (router == NULL) {
			break;
		}
		net_if_ipv6_router_rm(router);
	}
	if (ipv6 == NULL) {
		return;
	}
	for (int i = 0; i < NET_IF_MAX_IPV6_PREFIX; i++) {
		struct net_if_ipv6_prefix *prefix = &ipv6->prefix[i];
		struct net_in6_addr address = prefix->prefix;
		uint8_t length_bits = prefix->len;

		if (is_foreign_prefix(f, prefix)) {
			(void)net_if_ipv6_prefix_rm(f->iface, &address, length_bits);
		}
	}
}

static bool link_is_up(struct fb_iface *f)
{
	return net_if_is_up(f->iface) && net_if_is_carrier_ok(f->iface);
}

static bool link_local_is_ready(struct fb_iface *f)
{
	return net_if_ipv6_get_ll(f->iface, NET_ADDR_PREFERRED) != NULL;
}

static void log_address(const char *what, int family, const void *address)
{
	char text[NET_IPV6_ADDR_LEN];

	if (net_addr_ntop(family, address, text, sizeof(text)) != NULL) {
		LOG_INF("%s %s", what, text);
	}
}

static void announce_prefix(struct fb_iface *f)
{
	struct net_in6_addr prefix = ula_of(f);
	struct net_if_ipv6_prefix *entry;

	memset(&prefix.s6_addr[APP_NF_IPV6_PREFIX_LEN], 0, APP_NF_IPV6_LEN - APP_NF_IPV6_PREFIX_LEN);
	entry = net_if_ipv6_prefix_add(f->iface, &prefix, PREFIX_LEN_BITS, PREFIX_LIFETIME_S);
	if (entry == NULL) {
		LOG_WRN("no slot for the prefix (CONFIG_NET_IF_IPV6_PREFIX_COUNT)");
		return;
	}
	net_if_ipv6_prefix_set_timer(entry, PREFIX_LIFETIME_S);
	(void)net_if_ipv6_prefix_set_advertise(f->iface, &prefix, PREFIX_LEN_BITS, true);
	f->announced = link_local_is_ready(f);
}

static void take_ipv6(struct fb_iface *f)
{
	struct net_in6_addr ula = ula_of(f);

	if (net_if_ipv6_addr_add(f->iface, &ula, NET_ADDR_MANUAL, 0) == NULL) {
		LOG_WRN("no slot for the IPv6 address (CONFIG_NET_IF_UNICAST_IPV6_ADDR_COUNT)");
		return;
	}
	f->ipv6_held = true;
	announce_prefix(f);
	(void)net_if_ipv6_router_start(f->iface);
	log_address("no router: IPv6 address", NET_AF_INET6, &ula);
}

static void drop_ipv6(struct fb_iface *f, bool link_is_up_now)
{
	struct net_in6_addr ula = ula_of(f);
	struct net_in6_addr prefix = ula;

	if (!f->ipv6_held) {
		return;
	}
	memset(&prefix.s6_addr[APP_NF_IPV6_PREFIX_LEN], 0, APP_NF_IPV6_LEN - APP_NF_IPV6_PREFIX_LEN);
	if (link_is_up_now && f->announced) {
		/*
		 * A last RA with a lifetime of 1 s (some stacks round it to 0) deprecates the prefix of the hosts at once;
		 * they may keep their address of it for the rest of its valid lifetime (RFC 4862 5.5.3 e), so a host may
		 * still hold it for a while.
		 */
		struct net_if_ipv6_prefix *entry = net_if_ipv6_prefix_lookup(f->iface, &prefix, PREFIX_LEN_BITS);

		if (entry != NULL) {
			net_if_ipv6_prefix_set_timer(entry, WITHDRAWN_LIFETIME_S);
			(void)net_if_ipv6_prefix_set_advertise(f->iface, &prefix, PREFIX_LEN_BITS, true);
		}
	}
	(void)net_if_ipv6_router_stop(f->iface);
	(void)net_if_ipv6_prefix_rm(f->iface, &prefix, PREFIX_LEN_BITS);
	(void)net_if_ipv6_addr_rm(f->iface, &ula);
	f->ipv6_held = false;
	f->announced = false;
}

#if defined(CONFIG_NET_IPV4)
static void take_ipv4(struct fb_iface *f)
{
	static const struct net_in_addr netmask = {.s4_addr = {255, 255, 0, 0}};
	uint8_t id[DEVICE_ID_MAX];
	size_t id_len = scoped_id(f, id);
	uint32_t address_bits;

	app_nf_ipv4_candidate(id, id_len, f->machine.v4_attempt, f->ipv4.s4_addr);
	memcpy(&address_bits, f->ipv4.s4_addr, sizeof(address_bits));
	/* before the add: its first event may come at once */
	atomic_set(&f->candidate, (atomic_val_t)address_bits);
	if (net_if_ipv4_addr_add(f->iface, &f->ipv4, NET_ADDR_MANUAL, 0) == NULL) {
		atomic_set(&f->candidate, 0);
		LOG_WRN("no slot for the IPv4 address (CONFIG_NET_IF_UNICAST_IPV4_ADDR_COUNT)");
		return;
	}
	(void)net_if_ipv4_set_netmask_by_addr(f->iface, &f->ipv4, &netmask);
	f->ipv4_held = true;
	log_address("no router: IPv4 address", NET_AF_INET, &f->ipv4);
}

static void drop_ipv4(struct fb_iface *f)
{
	if (!f->ipv4_held) {
		return;
	}
	(void)net_if_ipv4_addr_rm(f->iface, &f->ipv4);
	atomic_set(&f->candidate, 0);
	f->ipv4_held = false;
}

static void replace_ipv4(struct fb_iface *f)
{
	drop_ipv4(f);
	take_ipv4(f);
}
#else
static void take_ipv4(struct fb_iface *f)
{
	ARG_UNUSED(f);
}

static void drop_ipv4(struct fb_iface *f)
{
	ARG_UNUSED(f);
}

static void replace_ipv4(struct fb_iface *f)
{
	ARG_UNUSED(f);
}
#endif

/* A timer that fired before the change of plan is stale: it must not be taken for the new one */
static void arm_timer(struct fb_iface *f, uint32_t delay_ms)
{
	f->timer_due = false;
	k_work_reschedule(&f->timer_work, K_MSEC(delay_ms));
}

static void cancel_timer(struct fb_iface *f)
{
	f->timer_due = false;
	(void)k_work_cancel_delayable(&f->timer_work);
}

static void run_step(struct fb_iface *f, const struct app_nf_step *step)
{
	switch (step->action) {
	case APP_NF_ARM_TIMER:
		arm_timer(f, step->delay_ms);
		break;
	case APP_NF_CANCEL_TIMER:
		cancel_timer(f);
		break;
	case APP_NF_TAKE:
		take_ipv6(f);
		take_ipv4(f);
		arm_timer(f, step->delay_ms);
		break;
	case APP_NF_RENEW:
		announce_prefix(f);
		arm_timer(f, step->delay_ms);
		break;
	case APP_NF_WITHDRAW:
		cancel_timer(f);
		LOG_INF("router or link gone: dropping the fallback addresses");
		drop_ipv6(f, link_is_up(f));
		drop_ipv4(f);
		if (step->delay_ms != 0U) {
			arm_timer(f, step->delay_ms);
		}
		break;
	case APP_NF_NEXT_V4:
		replace_ipv4(f);
		break;
	case APP_NF_NOTHING:
		break;
	}
}

static void feed(struct fb_iface *f, enum app_nf_event event)
{
	struct app_nf_step step = app_nf_handle(&f->machine, event);

	run_step(f, &step);
}

/* A link that went down since the last run counts even if it is up again: what it learned before is stale */
static void feed_link(struct fb_iface *f)
{
	bool link_ok = link_is_up(f);
	bool went_down = atomic_set(&f->went_down, 0) != 0 || !link_ok;

	if (went_down) {
		forget_learned_ipv6(f);
		if (f->machine.state != APP_NF_DOWN) {
			feed(f, APP_NF_LINK_DOWN);
		}
	}
	if (link_ok && f->machine.state == APP_NF_DOWN) {
		feed(f, APP_NF_LINK_UP);
	}
}

static void feed_heard(struct fb_iface *f)
{
	bool active = f->machine.state == APP_NF_ACTIVE;

	if (f->machine.state == APP_NF_DOWN) {
		return;
	}
	if (has_lease(f, active) || has_default_router(f)) {
		feed(f, APP_NF_HEARD_ROUTER);
	} else if (has_foreign_prefix(f)) {
		feed(f, APP_NF_HEARD_PREFIX);
	} else {
		feed(f, APP_NF_SILENCE);
	}
}

static void handle_events(struct k_work *work)
{
	struct fb_iface *f = CONTAINER_OF(work, struct fb_iface, event_work);
	enum app_nf_state state_before_heard;

	feed_link(f);
	state_before_heard = f->machine.state;
	feed_heard(f);
	if (atomic_set(&f->refused, 0) != 0 && f->ipv4_held) {
		feed(f, APP_NF_V4_REFUSED);
	}
	/* a timer set for the state before what was heard is not the timer of the state after it */
	if (f->timer_due && f->machine.state == state_before_heard) {
		f->timer_due = false;
		feed(f, APP_NF_TIMER);
	}
	/* the first RA waits for DAD of the link-local address: send it when that is done */
	if (f->machine.state == APP_NF_ACTIVE && f->ipv6_held && !f->announced && link_local_is_ready(f)) {
		announce_prefix(f);
	}
}

static void handle_timer(struct k_work *work)
{
	struct fb_iface *f = CONTAINER_OF(k_work_delayable_from_work(work), struct fb_iface, timer_work);

	f->timer_due = true;
	k_work_submit(&f->event_work);
}

/* The ACD events carry the address they are about: ours, or a DHCP address or an earlier candidate */
static bool is_about_our_candidate(const struct fb_iface *f, const struct net_mgmt_event_callback *callback)
{
	uint32_t reported_bits;

	if (callback->info == NULL || callback->info_length != sizeof(reported_bits)) {
		return false;
	}
	memcpy(&reported_bits, callback->info, sizeof(reported_bits));
	return reported_bits != 0U && reported_bits == (uint32_t)atomic_get(&f->candidate);
}

/* The interfaces the slots hold, as the other CPU's callbacks may see them (published with a release store). */
static size_t slot_index(const struct net_if *key, bool free_slot)
{
	const void *held[FB_IFACES];

	for (size_t i = 0; i < FB_IFACES; i++) {
		held[i] = __atomic_load_n(&fbs[i].iface, __ATOMIC_ACQUIRE);
	}
	return free_slot ? app_nf_slot_free(held, FB_IFACES) : app_nf_slot_find(held, FB_IFACES, key);
}

static struct fb_iface *slot_of(const struct net_if *iface)
{
	size_t slot = slot_index(iface, false);

	return slot == APP_NF_NO_SLOT ? NULL : &fbs[slot];
}

static void on_event(struct net_mgmt_event_callback *callback, uint64_t event, struct net_if *iface)
{
	struct fb_iface *f = slot_of(iface);

	if (f == NULL) {
		return;
	}
	if (event == NET_EVENT_IF_DOWN) {
		(void)atomic_set(&f->went_down, 1);
	}
	if ((event == NET_EVENT_IPV4_ACD_FAILED || event == NET_EVENT_IPV4_ACD_CONFLICT) &&
	    is_about_our_candidate(f, callback)) {
		(void)atomic_set(&f->refused, 1);
	}
	k_work_submit(&f->event_work);
}

/* One set of callbacks for all interfaces: the events name the one they are about. */
static void register_events(void)
{
	if (events_registered) {
		return;
	}
	events_registered = true;
	net_mgmt_init_event_callback(&if_cb, on_event, NET_EVENT_IF_UP | NET_EVENT_IF_DOWN);
	net_mgmt_add_event_callback(&if_cb);
	if (IS_ENABLED(CONFIG_NET_IPV4)) {
		net_mgmt_init_event_callback(&ipv4_cb, on_event,
					     NET_EVENT_IPV4_ADDR_ADD | NET_EVENT_IPV4_ADDR_DEL |
						     NET_EVENT_IPV4_ACD_SUCCEED | NET_EVENT_IPV4_ACD_FAILED |
						     NET_EVENT_IPV4_ACD_CONFLICT);
		net_mgmt_add_event_callback(&ipv4_cb);
	}
	net_mgmt_init_event_callback(&ipv6_cb, on_event,
				     NET_EVENT_IPV6_DAD_SUCCEED | NET_EVENT_IPV6_PREFIX_ADD |
					     NET_EVENT_IPV6_PREFIX_DEL | NET_EVENT_IPV6_ROUTER_ADD |
					     NET_EVENT_IPV6_ROUTER_DEL);
	net_mgmt_add_event_callback(&ipv6_cb);
}

static void load_device_id(const struct net_if *iface)
{
	ssize_t length;

	if (chip_id_len != 0U) {
		return;
	}
	length = hwinfo_get_device_id(chip_id, sizeof(chip_id));
	if (length > 0) {
		chip_id_len = (size_t)length;
		return;
	}
	/* The MAC is shared by the USB network boards, so it is only a last resort that still works on a LAN of unique MACs */
	LOG_WRN("no device ID (%d): addresses from the MAC", (int)length);
	chip_id_len = MIN(sizeof(chip_id), net_if_get_link_addr((struct net_if *)iface)->len);
	memcpy(chip_id, net_if_get_link_addr((struct net_if *)iface)->addr, chip_id_len);
}

int app_net_fallback_start(struct net_if *iface)
{
	struct fb_iface *f = NULL;
	uint8_t id[DEVICE_ID_MAX];
	size_t id_len;
	size_t slot;

	if (iface == NULL) {
		return -EINVAL;
	}
	if (slot_of(iface) != NULL) {
		return 0;
	}
	slot = slot_index(NULL, true);
	if (slot == APP_NF_NO_SLOT) {
		return -EALREADY;
	}
	f = &fbs[slot];
	load_device_id(iface);
	/* the first interface keeps the addresses a board with one has always had */
	id_len = scoped_id(f, id);
	app_nf_init(&f->machine, id, id_len);
	k_work_init(&f->event_work, handle_events);
	k_work_init_delayable(&f->timer_work, handle_timer);
	/* the callbacks run on the other CPU too: everything above is written before they can see the slot */
	__atomic_store_n(&f->iface, iface, __ATOMIC_RELEASE);
	register_events();
	/* the interface may be up already, and a lease may have come */
	k_work_submit(&f->event_work);
	return 0;
}

int app_net_mac_set(struct net_if *iface)
{
	uint8_t mac[APP_NF_MAC_LEN];
	struct ethernet_req_params params = {0};
	int ret;

	if (iface == NULL) {
		return -EINVAL;
	}
	load_device_id(iface);
	app_nf_mac_address(chip_id, chip_id_len, mac);
	memcpy(params.mac_address.addr, mac, sizeof(mac));
	/* the MAC may only change while the interface is down */
	(void)net_if_down(iface);
	ret = net_mgmt(NET_REQUEST_ETHERNET_SET_MAC_ADDRESS, iface, &params, sizeof(params));
	(void)net_if_up(iface);
	return ret;
}
