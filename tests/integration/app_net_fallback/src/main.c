/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * app_net_fallback_start() on the real stack. The dummy Ethernet device keeps the frames the stack sends. Silence gives a
 * router advertisement with router lifetime 0 for the ULA prefix of the device ID, and a 169.254 address probed with
 * ARP; a lease, a default router or a prefix of someone else within the wait gives neither; a lease or router later
 * takes both back with an advertisement of a 1 s lifetime; link down removes both.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/drivers/hwinfo.h>
#include <zephyr/kernel.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/ztest.h>

#include "app_net_fallback.h"
#include "app_net_fallback_core.h"

#define FRAME_MAX      160U
#define FRAME_KEEP     64U
#define ETH_HDR_LEN    14U
#define IPV6_HDR_LEN   40U
#define ICMP_OFFSET    (ETH_HDR_LEN + IPV6_HDR_LEN)
#define ICMP_RA        134U
#define ND_OPT_PREFIX  3U
/* one wait is at most 7 s; the first check after it is 3 s later (DAD of the link-local address, ACD probes) */
#define SILENCE_WAIT_MS 11000
/* an address is tentative until its conflict detection is over: probe wait, 3 probes, announce wait (RFC 5227) */
#define ACD_DONE_MS     11000
#define ARP_FRAME_LEN   42U

struct frame {
	uint16_t length;
	uint8_t bytes[FRAME_MAX];
};

static struct frame frames[FRAME_KEEP];
static atomic_t frame_count;

static uint8_t mac[6] = {0x00, 0x00, 0x5e, 0x00, 0x53, 0x01};

static int capture_send(const struct device *dev, struct net_pkt *pkt)
{
	atomic_val_t slot = atomic_inc(&frame_count);
	size_t length = MIN(net_pkt_get_len(pkt), sizeof(frames[0].bytes));

	ARG_UNUSED(dev);
	if (slot < FRAME_KEEP) {
		net_pkt_cursor_init(pkt);
		if (net_pkt_read(pkt, frames[slot].bytes, length) == 0) {
			frames[slot].length = (uint16_t)length;
		}
	}
	return 0;
}

static void dummy_iface_init(struct net_if *iface)
{
	net_if_set_link_addr(iface, mac, sizeof(mac), NET_LINK_ETHERNET);
	ethernet_init(iface);
}

/* the MAC itself is set by the Ethernet management code (net_if_set_link_addr()) once the driver agrees */
static int dummy_set_config(const struct device *dev, struct net_if *net_iface, enum ethernet_config_type type,
			    const struct ethernet_config *config)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(net_iface);
	ARG_UNUSED(config);
	return type == ETHERNET_CONFIG_TYPE_MAC_ADDRESS ? 0 : -ENOTSUP;
}

static const struct ethernet_api dummy_api = {
	.iface_api.init = dummy_iface_init,
	.send = capture_send,
	.set_config = dummy_set_config,
};

static int dummy_init(const struct device *dev)
{
	ARG_UNUSED(dev);
	return 0;
}

NET_DEVICE_INIT(app_nf_dummy, "app_nf_dummy", dummy_init, NULL, NULL, NULL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &dummy_api,
		ETHERNET_L2, NET_L2_GET_CTX_TYPE(ETHERNET_L2), NET_ETH_MTU);

static struct net_if *iface;
static struct net_in6_addr expected_ula;
static uint8_t device_id[16];
static size_t device_id_len;
static const struct net_in_addr lease = {{{10, 9, 8, 7}}};
static const struct net_in_addr lease_mask = {{{255, 255, 255, 0}}};
static const struct net_in6_addr router_addr = {{{0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}}};
static const struct net_in6_addr foreign_prefix = {{{0x20, 0x01, 0x0d, 0xb8}}};

/* The test's own work, not the stack's: every case starts from a link that is down and a stack without routers */
static void clean_up(void)
{
	struct net_if_ipv6 *ipv6 = iface->config.ip.ipv6;
	struct net_if_router *router;

	net_if_carrier_off(iface);
	k_msleep(300);
	router = net_if_ipv6_router_lookup(iface, &router_addr);
	if (router != NULL) {
		(void)net_if_ipv6_router_rm(router);
	}
	(void)net_if_ipv4_addr_rm(iface, &lease);
	if (ipv6 != NULL) {
		(void)net_if_ipv6_prefix_rm(iface, &foreign_prefix, 64);
	}
	atomic_set(&frame_count, 0);
	memset(frames, 0, sizeof(frames));
}

static void *suite_setup(void)
{
	ssize_t length = hwinfo_get_device_id(device_id, sizeof(device_id));

	zassert_true(length > 0, "no device ID on this platform");
	device_id_len = (size_t)length;
	app_nf_ula_address(device_id, device_id_len, expected_ula.s6_addr);
	iface = net_if_get_first_by_type(&NET_L2_GET_NAME(ETHERNET));
	zassert_not_null(iface);
	zassert_ok(app_net_fallback_start(iface));
	return NULL;
}

static void before_each(void *unused)
{
	ARG_UNUSED(unused);
	clean_up();
}

ZTEST_SUITE(app_nf, NULL, suite_setup, before_each, NULL, NULL);

static bool has_fallback_ipv4(void)
{
	struct net_if_ipv4 *ipv4 = iface->config.ip.ipv4;

	for (int i = 0; ipv4 != NULL && i < NET_IF_MAX_IPV4_ADDR; i++) {
		if (ipv4->unicast[i].ipv4.is_used && net_ipv4_is_ll_addr(&ipv4->unicast[i].ipv4.address.in_addr)) {
			return true;
		}
	}
	return false;
}

static bool has_fallback_ipv6(void)
{
	return net_if_ipv6_addr_lookup_by_iface(iface, &expected_ula) != NULL;
}

/* An RA for our prefix: the router lifetime of the header and the valid lifetime of the option, or -1 without one */
static int find_ra_for_our_prefix(uint16_t *router_lifetime_s, uint32_t *valid_lifetime_s, int from)
{
	for (int i = from; i < MIN((int)atomic_get(&frame_count), (int)FRAME_KEEP); i++) {
		const uint8_t *f = frames[i].bytes;
		uint16_t length = frames[i].length;

		if (length < ICMP_OFFSET + 16U + 32U || f[ETH_HDR_LEN + 6] != 58 || f[ICMP_OFFSET] != ICMP_RA) {
			continue;
		}
		for (uint16_t at = ICMP_OFFSET + 16U; at + 32U <= length && f[at + 1] != 0; at += f[at + 1] * 8U) {
			if (f[at] == ND_OPT_PREFIX && memcmp(&f[at + 16], expected_ula.s6_addr, APP_NF_IPV6_PREFIX_LEN) == 0) {
				*router_lifetime_s = (uint16_t)((f[ICMP_OFFSET + 6] << 8) | f[ICMP_OFFSET + 7]);
				*valid_lifetime_s = ((uint32_t)f[at + 4] << 24) | ((uint32_t)f[at + 5] << 16) |
						    ((uint32_t)f[at + 6] << 8) | f[at + 7];
				return i;
			}
		}
	}
	return -1;
}

/* An ARP probe (sender 0.0.0.0) for a 169.254 address */
static bool sent_arp_probe_for_fallback(void)
{
	for (int i = 0; i < MIN((int)atomic_get(&frame_count), (int)FRAME_KEEP); i++) {
		const uint8_t *f = frames[i].bytes;

		if (frames[i].length >= 42U && f[12] == 0x08 && f[13] == 0x06 && f[28] == 0 && f[38] == 169 &&
		    f[39] == 254) {
			return true;
		}
	}
	return false;
}

static void bring_link_up(void)
{
	net_if_carrier_on(iface);
}

ZTEST(app_nf, test_silence_takes_both_and_announces)
{
	uint16_t router_lifetime_s = 0xffff;
	uint32_t valid_lifetime_s = 0;

	bring_link_up();
	k_msleep(SILENCE_WAIT_MS);

	zassert_true(has_fallback_ipv6(), "ULA address missing");
	zassert_true(has_fallback_ipv4(), "169.254 address missing");
	zassert_true(find_ra_for_our_prefix(&router_lifetime_s, &valid_lifetime_s, 0) >= 0, "no RA for the prefix");
	zassert_equal(router_lifetime_s, 0, "the PC would route through the board");
	zassert_between_inclusive(valid_lifetime_s, 1700U, 1800U);
	zassert_true(sent_arp_probe_for_fallback(), "the IPv4 address was not probed");
}

ZTEST(app_nf, test_lease_within_the_wait_means_nothing)
{
	uint16_t router_lifetime_s;
	uint32_t valid_lifetime_s;

	bring_link_up();
	k_msleep(2000);
	(void)net_if_ipv4_addr_add(iface, &lease, NET_ADDR_DHCP, 0);
	(void)net_if_ipv4_set_netmask_by_addr(iface, &lease, &lease_mask);
	k_msleep(SILENCE_WAIT_MS);

	zassert_false(has_fallback_ipv6());
	zassert_false(has_fallback_ipv4());
	zassert_equal(find_ra_for_our_prefix(&router_lifetime_s, &valid_lifetime_s, 0), -1);
}

ZTEST(app_nf, test_default_router_within_the_wait_means_nothing)
{
	uint16_t router_lifetime_s;
	uint32_t valid_lifetime_s;

	bring_link_up();
	k_msleep(2000);
	zassert_not_null(net_if_ipv6_router_add(iface, &router_addr, true, 1800));
	k_msleep(SILENCE_WAIT_MS);

	zassert_false(has_fallback_ipv6());
	zassert_false(has_fallback_ipv4());
	zassert_equal(find_ra_for_our_prefix(&router_lifetime_s, &valid_lifetime_s, 0), -1);
}

ZTEST(app_nf, test_foreign_prefix_within_the_wait_means_nothing)
{
	uint16_t router_lifetime_s;
	uint32_t valid_lifetime_s;

	bring_link_up();
	k_msleep(2000);
	zassert_not_null(net_if_ipv6_prefix_add(iface, &foreign_prefix, 64, 1800));
	k_msleep(SILENCE_WAIT_MS);

	zassert_false(has_fallback_ipv6());
	zassert_false(has_fallback_ipv4());
	zassert_equal(find_ra_for_our_prefix(&router_lifetime_s, &valid_lifetime_s, 0), -1);
}

ZTEST(app_nf, test_late_lease_takes_both_back_and_announces_the_end)
{
	uint16_t router_lifetime_s = 0xffff;
	uint32_t valid_lifetime_s = 0;
	int before;

	bring_link_up();
	k_msleep(SILENCE_WAIT_MS);
	zassert_true(has_fallback_ipv6() && has_fallback_ipv4());
	before = (int)atomic_get(&frame_count);

	(void)net_if_ipv4_addr_add(iface, &lease, NET_ADDR_DHCP, 0);
	(void)net_if_ipv4_set_netmask_by_addr(iface, &lease, &lease_mask);
	k_msleep(1500);
	zassert_true(has_fallback_ipv6() && has_fallback_ipv4(), "a lease still in its probe time withdrew the board");
	k_msleep(ACD_DONE_MS);

	zassert_false(has_fallback_ipv6());
	zassert_false(has_fallback_ipv4());
	zassert_true(find_ra_for_our_prefix(&router_lifetime_s, &valid_lifetime_s, before) >= 0, "no closing RA");
	zassert_equal(router_lifetime_s, 0);
	/* 1 s, or 0 where the stack rounds it down */
	zassert_true(valid_lifetime_s <= 1U, "the hosts keep the prefix");
}

ZTEST(app_nf, test_late_default_router_takes_both_back)
{
	bring_link_up();
	k_msleep(SILENCE_WAIT_MS);
	zassert_true(has_fallback_ipv6() && has_fallback_ipv4());

	zassert_not_null(net_if_ipv6_router_add(iface, &router_addr, true, 1800));
	k_msleep(1500);

	zassert_false(has_fallback_ipv6());
	zassert_false(has_fallback_ipv4());
}

ZTEST(app_nf, test_learned_router_and_prefix_do_not_survive_a_link_bounce)
{
	bring_link_up();
	k_msleep(2000);
	zassert_not_null(net_if_ipv6_router_add(iface, &router_addr, true, 1800));
	zassert_not_null(net_if_ipv6_prefix_add(iface, &foreign_prefix, 64, 1800));
	k_msleep(1000);
	net_if_carrier_off(iface);
	k_msleep(500);
	/* the cable now goes to a PC: nothing is removed by hand */
	bring_link_up();
	k_msleep(SILENCE_WAIT_MS);

	zassert_true(has_fallback_ipv6(), "the old router held the board back");
	zassert_true(has_fallback_ipv4());
}

ZTEST(app_nf, test_satisfied_board_waits_again_when_the_lease_goes)
{
	bring_link_up();
	k_msleep(2000);
	(void)net_if_ipv4_addr_add(iface, &lease, NET_ADDR_DHCP, 0);
	(void)net_if_ipv4_set_netmask_by_addr(iface, &lease, &lease_mask);
	k_msleep(SILENCE_WAIT_MS);
	zassert_false(has_fallback_ipv6());

	zassert_true(net_if_ipv4_addr_rm(iface, &lease));
	k_msleep(2000);
	zassert_false(has_fallback_ipv6(), "the normal wait comes first");
	k_msleep(SILENCE_WAIT_MS);
	zassert_true(has_fallback_ipv6());
	zassert_true(has_fallback_ipv4());
}

ZTEST(app_nf, test_satisfied_board_waits_again_when_the_router_goes)
{
	struct net_if_router *router;

	bring_link_up();
	k_msleep(2000);
	zassert_not_null(net_if_ipv6_router_add(iface, &router_addr, true, 1800));
	k_msleep(SILENCE_WAIT_MS);
	zassert_false(has_fallback_ipv6());

	router = net_if_ipv6_router_lookup(iface, &router_addr);
	zassert_not_null(router);
	zassert_true(net_if_ipv6_router_rm(router));
	k_msleep(SILENCE_WAIT_MS);
	zassert_true(has_fallback_ipv6());
	zassert_true(has_fallback_ipv4());
}

static int count_fallback_ipv4(struct net_in_addr *first)
{
	struct net_if_ipv4 *ipv4 = iface->config.ip.ipv4;
	int count = 0;

	for (int i = 0; ipv4 != NULL && i < NET_IF_MAX_IPV4_ADDR; i++) {
		if (ipv4->unicast[i].ipv4.is_used && net_ipv4_is_ll_addr(&ipv4->unicast[i].ipv4.address.in_addr)) {
			*first = ipv4->unicast[i].ipv4.address.in_addr;
			count++;
		}
	}
	return count;
}

/* Another host answers for our candidate: the ARP reply of a host that owns the address */
static void inject_arp_reply_for(const uint8_t address[APP_NF_IPV4_LEN])
{
	static const uint8_t other_mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
	uint8_t frame[ARP_FRAME_LEN] = {0};
	struct net_pkt *pkt;

	memcpy(&frame[0], mac, 6);
	memcpy(&frame[6], other_mac, 6);
	frame[12] = 0x08;
	frame[13] = 0x06;
	/* hardware Ethernet, protocol IPv4, 6 and 4 bytes, operation 2 (reply) */
	memcpy(&frame[14], (const uint8_t[]){0, 1, 8, 0, 6, 4, 0, 2}, 8);
	memcpy(&frame[22], other_mac, 6);
	memcpy(&frame[28], address, APP_NF_IPV4_LEN);
	memcpy(&frame[32], mac, 6);
	memcpy(&frame[38], address, APP_NF_IPV4_LEN);

	pkt = net_pkt_rx_alloc_with_buffer(iface, sizeof(frame), NET_AF_UNSPEC, 0, K_SECONDS(1));
	zassert_not_null(pkt);
	zassert_ok(net_pkt_write(pkt, frame, sizeof(frame)));
	if (net_recv_data(iface, pkt) < 0) {
		net_pkt_unref(pkt);
		zassert_unreachable("the frame was not accepted");
	}
}

ZTEST(app_nf, test_conflict_on_the_candidate_leads_to_the_next_one_without_a_leak)
{
	uint8_t first_candidate[APP_NF_IPV4_LEN];
	uint8_t second_candidate[APP_NF_IPV4_LEN];
	struct net_in_addr held;

	app_nf_ipv4_candidate(device_id, device_id_len, 0, first_candidate);
	app_nf_ipv4_candidate(device_id, device_id_len, 1, second_candidate);
	bring_link_up();
	for (int waited_ms = 0; waited_ms < SILENCE_WAIT_MS && !has_fallback_ipv4(); waited_ms += 50) {
		k_msleep(50);
	}
	zassert_true(has_fallback_ipv4(), "no candidate taken");
	zassert_equal(count_fallback_ipv4(&held), 1);
	zassert_mem_equal(held.s4_addr, first_candidate, APP_NF_IPV4_LEN);

	inject_arp_reply_for(first_candidate);
	k_msleep(1500);

	zassert_equal(count_fallback_ipv4(&held), 1, "a slot leaked or the board has none");
	zassert_mem_equal(held.s4_addr, second_candidate, APP_NF_IPV4_LEN, "no new candidate");
	zassert_true(has_fallback_ipv6());
}

ZTEST(app_nf, test_foreign_prefix_never_stops_an_active_board)
{
	bring_link_up();
	k_msleep(SILENCE_WAIT_MS);
	zassert_not_null(net_if_ipv6_prefix_add(iface, &foreign_prefix, 64, 1800));
	k_msleep(1500);

	zassert_true(has_fallback_ipv6());
	zassert_true(has_fallback_ipv4());
}

ZTEST(app_nf, test_link_down_removes_both_and_link_up_starts_over)
{
	bring_link_up();
	k_msleep(SILENCE_WAIT_MS);
	zassert_true(has_fallback_ipv6() && has_fallback_ipv4());

	net_if_carrier_off(iface);
	k_msleep(1500);
	zassert_false(has_fallback_ipv6());
	zassert_false(has_fallback_ipv4());

	bring_link_up();
	k_msleep(2000);
	zassert_false(has_fallback_ipv6(), "the wait starts again");
	k_msleep(SILENCE_WAIT_MS);
	zassert_true(has_fallback_ipv6());
	zassert_true(has_fallback_ipv4());
}

/* app_net_mac_set(): the MAC from the chip's ID, only on an interface that is down, and it leaves it down (the caller
 * brings it up: the USB network is announced only after that) */
ZTEST(app_nf, test_mac_set_needs_the_interface_down_and_leaves_it_down)
{
	uint8_t expected[APP_NF_MAC_LEN];
	const struct net_linkaddr *link;

	app_nf_mac_address(device_id, device_id_len, expected);
	zassert_equal(app_net_mac_set(NULL), -EINVAL);

	zassert_true(net_if_is_admin_up(iface), "the stack brings the interface up");
	zassert_equal(app_net_mac_set(iface), -EACCES, "an interface that is up keeps its MAC");
	zassert_mem_equal(net_if_get_link_addr(iface)->addr, mac, sizeof(mac));
	zassert_true(net_if_is_admin_up(iface));

	zassert_ok(net_if_down(iface));
	zassert_ok(app_net_mac_set(iface));
	link = net_if_get_link_addr(iface);
	zassert_equal(link->len, sizeof(expected));
	zassert_mem_equal(link->addr, expected, sizeof(expected), "the MAC derived from the chip's ID");
	zassert_false(net_if_is_admin_up(iface), "the function does not bring the interface up");

	/* back to the dummy's own MAC and up, for the cases that follow */
	zassert_ok(net_if_set_link_addr(iface, mac, sizeof(mac), NET_LINK_ETHERNET));
	zassert_ok(net_if_up(iface));
}
