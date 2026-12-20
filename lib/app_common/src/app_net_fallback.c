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
#include <zephyr/sys/atomic.h>

#include "app_net_fallback.h"
#include "app_net_fallback_core.h"

LOG_MODULE_REGISTER(app_net_fallback, LOG_LEVEL_INF);

#define PREFIX_LEN_BITS     64U
#define PREFIX_LIFETIME_S   1800U
#define WITHDRAWN_LIFETIME_S 1U

#define DEVICE_ID_MAX 16U

static struct {
	struct net_if *iface;
	struct app_nf machine;
	uint8_t id[DEVICE_ID_MAX];
	size_t id_len;
	struct net_in6_addr ula;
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
	struct net_mgmt_event_callback if_cb, ipv4_cb, ipv6_cb;
} fb;

static bool is_link_local_ipv6(const struct net_in6_addr *address)
{
	return net_ipv6_is_ll_addr(address);
}

#if defined(CONFIG_NET_IPV4)
/* Any lease counts while waiting (its probe time is no silence); only a preferred one withdraws an active board */
static bool has_lease(bool preferred_only)
{
	struct net_if_ipv4 *ipv4 = fb.iface->config.ip.ipv4;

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
static bool has_lease(bool preferred_only)
{
	ARG_UNUSED(preferred_only);
	return false;
}
#endif

static bool has_default_router(void)
{
	return net_if_ipv6_router_find_default(fb.iface, NULL) != NULL;
}

/* A prefix that is neither link-local nor ours: a router's, or another board's */
static bool is_foreign_prefix(const struct net_if_ipv6_prefix *prefix)
{
	return prefix->is_used && !is_link_local_ipv6(&prefix->prefix) &&
	       memcmp(prefix->prefix.s6_addr, fb.ula.s6_addr, APP_NF_IPV6_PREFIX_LEN) != 0;
}

static bool has_foreign_prefix(void)
{
	struct net_if_ipv6 *ipv6 = fb.iface->config.ip.ipv6;

	if (ipv6 == NULL) {
		return false;
	}
	for (int i = 0; i < NET_IF_MAX_IPV6_PREFIX; i++) {
		if (is_foreign_prefix(&ipv6->prefix[i])) {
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
static void forget_learned_ipv6(void)
{
	struct net_if_ipv6 *ipv6 = fb.iface->config.ip.ipv6;
	struct net_if_router *router;

	for (int i = 0; i < CONFIG_NET_MAX_ROUTERS; i++) {
		router = net_if_ipv6_router_find_default(fb.iface, NULL);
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

		if (is_foreign_prefix(prefix)) {
			(void)net_if_ipv6_prefix_rm(fb.iface, &address, length_bits);
		}
	}
}

static bool link_is_up(void)
{
	return net_if_is_up(fb.iface) && net_if_is_carrier_ok(fb.iface);
}

static bool link_local_is_ready(void)
{
	return net_if_ipv6_get_ll(fb.iface, NET_ADDR_PREFERRED) != NULL;
}

static void log_address(const char *what, int family, const void *address)
{
	char text[NET_IPV6_ADDR_LEN];

	if (net_addr_ntop(family, address, text, sizeof(text)) != NULL) {
		LOG_INF("%s %s", what, text);
	}
}

static void announce_prefix(void)
{
	struct net_in6_addr prefix = fb.ula;
	struct net_if_ipv6_prefix *entry;

	memset(&prefix.s6_addr[APP_NF_IPV6_PREFIX_LEN], 0, APP_NF_IPV6_LEN - APP_NF_IPV6_PREFIX_LEN);
	entry = net_if_ipv6_prefix_add(fb.iface, &prefix, PREFIX_LEN_BITS, PREFIX_LIFETIME_S);
	if (entry == NULL) {
		LOG_WRN("no slot for the prefix (CONFIG_NET_IF_IPV6_PREFIX_COUNT)");
		return;
	}
	net_if_ipv6_prefix_set_timer(entry, PREFIX_LIFETIME_S);
	(void)net_if_ipv6_prefix_set_advertise(fb.iface, &prefix, PREFIX_LEN_BITS, true);
	fb.announced = link_local_is_ready();
}

static void take_ipv6(void)
{
	if (net_if_ipv6_addr_add(fb.iface, &fb.ula, NET_ADDR_MANUAL, 0) == NULL) {
		LOG_WRN("no slot for the IPv6 address (CONFIG_NET_IF_UNICAST_IPV6_ADDR_COUNT)");
		return;
	}
	fb.ipv6_held = true;
	announce_prefix();
	(void)net_if_ipv6_router_start(fb.iface);
	log_address("no router: IPv6 address", NET_AF_INET6, &fb.ula);
}

static void drop_ipv6(bool link_is_up_now)
{
	struct net_in6_addr prefix = fb.ula;

	if (!fb.ipv6_held) {
		return;
	}
	memset(&prefix.s6_addr[APP_NF_IPV6_PREFIX_LEN], 0, APP_NF_IPV6_LEN - APP_NF_IPV6_PREFIX_LEN);
	if (link_is_up_now && fb.announced) {
		/*
		 * A last RA with a lifetime of 1 s (some stacks round it to 0) deprecates the prefix of the hosts at once;
		 * they may keep their address of it for the rest of its valid lifetime (RFC 4862 5.5.3 e), so a host may
		 * still hold it for a while.
		 */
		struct net_if_ipv6_prefix *entry = net_if_ipv6_prefix_lookup(fb.iface, &prefix, PREFIX_LEN_BITS);

		if (entry != NULL) {
			net_if_ipv6_prefix_set_timer(entry, WITHDRAWN_LIFETIME_S);
			(void)net_if_ipv6_prefix_set_advertise(fb.iface, &prefix, PREFIX_LEN_BITS, true);
		}
	}
	(void)net_if_ipv6_router_stop(fb.iface);
	(void)net_if_ipv6_prefix_rm(fb.iface, &prefix, PREFIX_LEN_BITS);
	(void)net_if_ipv6_addr_rm(fb.iface, &fb.ula);
	fb.ipv6_held = false;
	fb.announced = false;
}

#if defined(CONFIG_NET_IPV4)
static void take_ipv4(void)
{
	static const struct net_in_addr netmask = {.s4_addr = {255, 255, 0, 0}};
	uint32_t address_bits;

	app_nf_ipv4_candidate(fb.id, fb.id_len, fb.machine.v4_attempt, fb.ipv4.s4_addr);
	memcpy(&address_bits, fb.ipv4.s4_addr, sizeof(address_bits));
	/* before the add: its first event may come at once */
	atomic_set(&fb.candidate, (atomic_val_t)address_bits);
	if (net_if_ipv4_addr_add(fb.iface, &fb.ipv4, NET_ADDR_MANUAL, 0) == NULL) {
		atomic_set(&fb.candidate, 0);
		LOG_WRN("no slot for the IPv4 address (CONFIG_NET_IF_UNICAST_IPV4_ADDR_COUNT)");
		return;
	}
	(void)net_if_ipv4_set_netmask_by_addr(fb.iface, &fb.ipv4, &netmask);
	fb.ipv4_held = true;
	log_address("no router: IPv4 address", NET_AF_INET, &fb.ipv4);
}

static void drop_ipv4(void)
{
	if (!fb.ipv4_held) {
		return;
	}
	(void)net_if_ipv4_addr_rm(fb.iface, &fb.ipv4);
	atomic_set(&fb.candidate, 0);
	fb.ipv4_held = false;
}

static void replace_ipv4(void)
{
	drop_ipv4();
	take_ipv4();
}
#else
static void take_ipv4(void)
{
}

static void drop_ipv4(void)
{
}

static void replace_ipv4(void)
{
}
#endif

/* A timer that fired before the change of plan is stale: it must not be taken for the new one */
static void arm_timer(uint32_t delay_ms)
{
	fb.timer_due = false;
	k_work_reschedule(&fb.timer_work, K_MSEC(delay_ms));
}

static void cancel_timer(void)
{
	fb.timer_due = false;
	(void)k_work_cancel_delayable(&fb.timer_work);
}

static void run_step(const struct app_nf_step *step)
{
	switch (step->action) {
	case APP_NF_ARM_TIMER:
		arm_timer(step->delay_ms);
		break;
	case APP_NF_CANCEL_TIMER:
		cancel_timer();
		break;
	case APP_NF_TAKE:
		take_ipv6();
		take_ipv4();
		arm_timer(step->delay_ms);
		break;
	case APP_NF_RENEW:
		announce_prefix();
		arm_timer(step->delay_ms);
		break;
	case APP_NF_WITHDRAW:
		cancel_timer();
		LOG_INF("router or link gone: dropping the fallback addresses");
		drop_ipv6(link_is_up());
		drop_ipv4();
		if (step->delay_ms != 0U) {
			arm_timer(step->delay_ms);
		}
		break;
	case APP_NF_NEXT_V4:
		replace_ipv4();
		break;
	case APP_NF_NOTHING:
		break;
	}
}

static void feed(enum app_nf_event event)
{
	struct app_nf_step step = app_nf_handle(&fb.machine, event);

	run_step(&step);
}

/* A link that went down since the last run counts even if it is up again: what it learned before is stale */
static void feed_link(void)
{
	bool link_ok = link_is_up();
	bool went_down = atomic_set(&fb.went_down, 0) != 0 || !link_ok;

	if (went_down) {
		forget_learned_ipv6();
		if (fb.machine.state != APP_NF_DOWN) {
			feed(APP_NF_LINK_DOWN);
		}
	}
	if (link_ok && fb.machine.state == APP_NF_DOWN) {
		feed(APP_NF_LINK_UP);
	}
}

static void feed_heard(void)
{
	bool active = fb.machine.state == APP_NF_ACTIVE;

	if (fb.machine.state == APP_NF_DOWN) {
		return;
	}
	if (has_lease(active) || has_default_router()) {
		feed(APP_NF_HEARD_ROUTER);
	} else if (has_foreign_prefix()) {
		feed(APP_NF_HEARD_PREFIX);
	} else {
		feed(APP_NF_SILENCE);
	}
}

static void handle_events(struct k_work *work)
{
	enum app_nf_state state_before_heard;

	ARG_UNUSED(work);

	feed_link();
	state_before_heard = fb.machine.state;
	feed_heard();
	if (atomic_set(&fb.refused, 0) != 0 && fb.ipv4_held) {
		feed(APP_NF_V4_REFUSED);
	}
	/* a timer set for the state before what was heard is not the timer of the state after it */
	if (fb.timer_due && fb.machine.state == state_before_heard) {
		fb.timer_due = false;
		feed(APP_NF_TIMER);
	}
	/* the first RA waits for DAD of the link-local address: send it when that is done */
	if (fb.machine.state == APP_NF_ACTIVE && fb.ipv6_held && !fb.announced && link_local_is_ready()) {
		announce_prefix();
	}
}

static void handle_timer(struct k_work *work)
{
	ARG_UNUSED(work);
	fb.timer_due = true;
	k_work_submit(&fb.event_work);
}

/* The ACD events carry the address they are about: ours, or a DHCP address or an earlier candidate */
static bool is_about_our_candidate(const struct net_mgmt_event_callback *callback)
{
	uint32_t reported_bits;

	if (callback->info == NULL || callback->info_length != sizeof(reported_bits)) {
		return false;
	}
	memcpy(&reported_bits, callback->info, sizeof(reported_bits));
	return reported_bits != 0U && reported_bits == (uint32_t)atomic_get(&fb.candidate);
}

static void on_event(struct net_mgmt_event_callback *callback, uint64_t event, struct net_if *iface)
{
	if (iface != fb.iface) {
		return;
	}
	if (event == NET_EVENT_IF_DOWN) {
		(void)atomic_set(&fb.went_down, 1);
	}
	if ((event == NET_EVENT_IPV4_ACD_FAILED || event == NET_EVENT_IPV4_ACD_CONFLICT) &&
	    is_about_our_candidate(callback)) {
		(void)atomic_set(&fb.refused, 1);
	}
	k_work_submit(&fb.event_work);
}

static void register_events(void)
{
	net_mgmt_init_event_callback(&fb.if_cb, on_event, NET_EVENT_IF_UP | NET_EVENT_IF_DOWN);
	net_mgmt_add_event_callback(&fb.if_cb);
	if (IS_ENABLED(CONFIG_NET_IPV4)) {
		net_mgmt_init_event_callback(&fb.ipv4_cb, on_event,
					     NET_EVENT_IPV4_ADDR_ADD | NET_EVENT_IPV4_ADDR_DEL |
						     NET_EVENT_IPV4_ACD_SUCCEED | NET_EVENT_IPV4_ACD_FAILED |
						     NET_EVENT_IPV4_ACD_CONFLICT);
		net_mgmt_add_event_callback(&fb.ipv4_cb);
	}
	net_mgmt_init_event_callback(&fb.ipv6_cb, on_event,
				     NET_EVENT_IPV6_DAD_SUCCEED | NET_EVENT_IPV6_PREFIX_ADD |
					     NET_EVENT_IPV6_PREFIX_DEL | NET_EVENT_IPV6_ROUTER_ADD |
					     NET_EVENT_IPV6_ROUTER_DEL);
	net_mgmt_add_event_callback(&fb.ipv6_cb);
}

static void load_device_id(void)
{
	ssize_t length = hwinfo_get_device_id(fb.id, sizeof(fb.id));

	if (length > 0) {
		fb.id_len = (size_t)length;
		return;
	}
	/* The MAC is shared by the USB network boards, so it is only a last resort that still works on a LAN of unique MACs */
	LOG_WRN("no device ID (%d): addresses from the MAC", (int)length);
	fb.id_len = MIN(sizeof(fb.id), net_if_get_link_addr(fb.iface)->len);
	memcpy(fb.id, net_if_get_link_addr(fb.iface)->addr, fb.id_len);
}

int app_net_fallback_start(struct net_if *iface)
{
	if (iface == NULL) {
		return -EINVAL;
	}
	if (fb.iface != NULL) {
		return fb.iface == iface ? 0 : -EALREADY;
	}
	fb.iface = iface;
	load_device_id();
	app_nf_ula_address(fb.id, fb.id_len, fb.ula.s6_addr);
	app_nf_init(&fb.machine, fb.id, fb.id_len);
	k_work_init(&fb.event_work, handle_events);
	k_work_init_delayable(&fb.timer_work, handle_timer);
	register_events();
	/* the interface may be up already, and a lease may have come */
	k_work_submit(&fb.event_work);
	return 0;
}
