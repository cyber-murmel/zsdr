/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The addresses and the state machine of app_net_fallback_core.c, row by row of the table in the plan: what a board does
 * when a router answers within the wait, when none does, when one comes later, at link down, and when two boards start
 * together.
 */

#include <string.h>

#include <zephyr/ztest.h>

#include "app_net_fallback_core.h"

static const uint8_t id_a[] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef, 0x10, 0x20, 0x30, 0x40};
static const uint8_t id_b[] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef, 0x10, 0x20, 0x30, 0x41};

static struct app_nf machine;

static void before_each(void *unused)
{
	ARG_UNUSED(unused);
	app_nf_init(&machine, id_a, sizeof(id_a));
}

ZTEST_SUITE(nf_addr, NULL, NULL, NULL, NULL, NULL);
ZTEST_SUITE(nf_machine, NULL, NULL, before_each, NULL, NULL);

ZTEST(nf_addr, test_ula_format)
{
	uint8_t address[APP_NF_IPV6_LEN];
	static const uint8_t zero[10];

	app_nf_ula_address(id_a, sizeof(id_a), address);
	zassert_equal(address[0], 0xfd);
	/* subnet 0 and the host part ::1 */
	zassert_mem_equal(&address[6], zero, 2);
	zassert_mem_equal(&address[8], zero, 7);
	zassert_equal(address[15], 1);
}

ZTEST(nf_addr, test_ula_stable_and_distinct)
{
	uint8_t first[APP_NF_IPV6_LEN], again[APP_NF_IPV6_LEN], other[APP_NF_IPV6_LEN];

	app_nf_ula_address(id_a, sizeof(id_a), first);
	app_nf_ula_address(id_a, sizeof(id_a), again);
	app_nf_ula_address(id_b, sizeof(id_b), other);
	zassert_mem_equal(first, again, sizeof(first));
	zassert_true(memcmp(first, other, 6) != 0, "one bit of the ID changes the prefix");
}

ZTEST(nf_addr, test_ipv4_range_and_stability)
{
	uint8_t first[APP_NF_IPV4_LEN], again[APP_NF_IPV4_LEN];

	for (unsigned int attempt = 0; attempt < 5000; attempt++) {
		app_nf_ipv4_candidate(id_a, sizeof(id_a), attempt, first);
		zassert_equal(first[0], 169);
		zassert_equal(first[1], 254);
		zassert_between_inclusive(first[2], 1, 254, "attempt %u", attempt);
	}
	app_nf_ipv4_candidate(id_a, sizeof(id_a), 0, first);
	app_nf_ipv4_candidate(id_a, sizeof(id_a), 0, again);
	zassert_mem_equal(first, again, sizeof(first));
}

ZTEST(nf_addr, test_ipv4_attempts_differ)
{
	uint8_t seen[APP_NF_V4_ATTEMPTS_MAX][APP_NF_IPV4_LEN];

	for (unsigned int attempt = 0; attempt < APP_NF_V4_ATTEMPTS_MAX; attempt++) {
		app_nf_ipv4_candidate(id_a, sizeof(id_a), attempt, seen[attempt]);
		for (unsigned int earlier = 0; earlier < attempt; earlier++) {
			zassert_true(memcmp(seen[earlier], seen[attempt], APP_NF_IPV4_LEN) != 0,
				     "attempt %u repeats %u", attempt, earlier);
		}
	}
}

ZTEST(nf_addr, test_ipv4_boards_differ)
{
	uint8_t one[APP_NF_IPV4_LEN], two[APP_NF_IPV4_LEN];

	app_nf_ipv4_candidate(id_a, sizeof(id_a), 0, one);
	app_nf_ipv4_candidate(id_b, sizeof(id_b), 0, two);
	zassert_true(memcmp(one, two, sizeof(one)) != 0);
}

ZTEST(nf_machine, test_wait_is_5_to_7_seconds)
{
	struct app_nf_step step = app_nf_handle(&machine, APP_NF_LINK_UP);

	zassert_equal(step.action, APP_NF_ARM_TIMER);
	zassert_between_inclusive(step.delay_ms, APP_NF_WAIT_MS, APP_NF_WAIT_MS + APP_NF_JITTER_MAX_MS);
	zassert_equal(machine.state, APP_NF_WAITING);
}

ZTEST(nf_machine, test_router_within_the_wait_means_nothing_is_taken)
{
	enum app_nf_event heard[] = {APP_NF_HEARD_ROUTER, APP_NF_HEARD_PREFIX};

	for (size_t i = 0; i < ARRAY_SIZE(heard); i++) {
		app_nf_init(&machine, id_a, sizeof(id_a));
		(void)app_nf_handle(&machine, APP_NF_LINK_UP);
		zassert_equal(app_nf_handle(&machine, heard[i]).action, APP_NF_ARM_TIMER);
		zassert_equal(machine.state, APP_NF_SATISFIED);
		/* the timer of a satisfied board only looks again */
		zassert_equal(app_nf_handle(&machine, APP_NF_TIMER).action, APP_NF_ARM_TIMER);
		zassert_equal(machine.state, APP_NF_SATISFIED);
	}
}

ZTEST(nf_machine, test_silence_takes_both_and_renews)
{
	struct app_nf_step step;

	(void)app_nf_handle(&machine, APP_NF_LINK_UP);
	step = app_nf_handle(&machine, APP_NF_TIMER);
	zassert_equal(step.action, APP_NF_TAKE);
	zassert_equal(step.delay_ms, APP_NF_RENEW_MS);
	zassert_equal(machine.state, APP_NF_ACTIVE);

	step = app_nf_handle(&machine, APP_NF_TIMER);
	zassert_equal(step.action, APP_NF_RENEW);
	zassert_equal(step.delay_ms, APP_NF_RENEW_MS);
	zassert_equal(machine.state, APP_NF_ACTIVE);
}

ZTEST(nf_machine, test_late_router_withdraws)
{
	struct app_nf_step step;

	(void)app_nf_handle(&machine, APP_NF_LINK_UP);
	(void)app_nf_handle(&machine, APP_NF_TIMER);

	step = app_nf_handle(&machine, APP_NF_HEARD_ROUTER);
	zassert_equal(step.action, APP_NF_WITHDRAW);
	zassert_equal(step.delay_ms, APP_NF_RECHECK_MS, "the satisfied board looks again later");
	zassert_equal(machine.state, APP_NF_SATISFIED);
	/* and it stays out while the lease is the board's address */
	zassert_equal(app_nf_handle(&machine, APP_NF_TIMER).action, APP_NF_ARM_TIMER);
	zassert_equal(machine.state, APP_NF_SATISFIED);
}

ZTEST(nf_machine, test_silence_sends_a_satisfied_board_back_to_waiting)
{
	struct app_nf_step step;

	(void)app_nf_handle(&machine, APP_NF_LINK_UP);
	(void)app_nf_handle(&machine, APP_NF_HEARD_ROUTER);

	step = app_nf_handle(&machine, APP_NF_SILENCE);
	zassert_equal(step.action, APP_NF_ARM_TIMER);
	zassert_between_inclusive(step.delay_ms, APP_NF_WAIT_MS, APP_NF_WAIT_MS + APP_NF_JITTER_MAX_MS);
	zassert_equal(machine.state, APP_NF_WAITING);
	zassert_equal(app_nf_handle(&machine, APP_NF_TIMER).action, APP_NF_TAKE);
}

ZTEST(nf_machine, test_silence_changes_nothing_in_the_other_states)
{
	zassert_equal(app_nf_handle(&machine, APP_NF_SILENCE).action, APP_NF_NOTHING);
	zassert_equal(machine.state, APP_NF_DOWN);
	(void)app_nf_handle(&machine, APP_NF_LINK_UP);
	zassert_equal(app_nf_handle(&machine, APP_NF_SILENCE).action, APP_NF_NOTHING);
	(void)app_nf_handle(&machine, APP_NF_TIMER);
	zassert_equal(app_nf_handle(&machine, APP_NF_SILENCE).action, APP_NF_NOTHING);
	zassert_equal(machine.state, APP_NF_ACTIVE);
}

ZTEST(nf_machine, test_foreign_prefix_never_stops_an_active_board)
{
	(void)app_nf_handle(&machine, APP_NF_LINK_UP);
	(void)app_nf_handle(&machine, APP_NF_TIMER);

	zassert_equal(app_nf_handle(&machine, APP_NF_HEARD_PREFIX).action, APP_NF_NOTHING);
	zassert_equal(machine.state, APP_NF_ACTIVE);
}

ZTEST(nf_machine, test_link_down_in_each_state)
{
	/* waiting: only the timer is stopped */
	(void)app_nf_handle(&machine, APP_NF_LINK_UP);
	zassert_equal(app_nf_handle(&machine, APP_NF_LINK_DOWN).action, APP_NF_CANCEL_TIMER);
	zassert_equal(machine.state, APP_NF_DOWN);

	/* active: both addresses go */
	(void)app_nf_handle(&machine, APP_NF_LINK_UP);
	(void)app_nf_handle(&machine, APP_NF_TIMER);
	zassert_equal(app_nf_handle(&machine, APP_NF_LINK_DOWN).action, APP_NF_WITHDRAW);
	zassert_equal(machine.state, APP_NF_DOWN);

	/* satisfied: the timer of the next look goes; down already: nothing to undo */
	(void)app_nf_handle(&machine, APP_NF_LINK_UP);
	(void)app_nf_handle(&machine, APP_NF_HEARD_ROUTER);
	zassert_equal(app_nf_handle(&machine, APP_NF_LINK_DOWN).action, APP_NF_CANCEL_TIMER);
	zassert_equal(app_nf_handle(&machine, APP_NF_LINK_DOWN).action, APP_NF_NOTHING);
}

ZTEST(nf_machine, test_link_up_starts_over)
{
	(void)app_nf_handle(&machine, APP_NF_LINK_UP);
	(void)app_nf_handle(&machine, APP_NF_TIMER);
	(void)app_nf_handle(&machine, APP_NF_LINK_DOWN);

	zassert_equal(app_nf_handle(&machine, APP_NF_LINK_UP).action, APP_NF_ARM_TIMER);
	zassert_equal(app_nf_handle(&machine, APP_NF_TIMER).action, APP_NF_TAKE);
}

ZTEST(nf_machine, test_repeated_link_up_does_not_restart_the_wait)
{
	(void)app_nf_handle(&machine, APP_NF_LINK_UP);
	zassert_equal(app_nf_handle(&machine, APP_NF_LINK_UP).action, APP_NF_NOTHING);
}

ZTEST(nf_machine, test_conflicts_move_to_the_next_candidate_then_give_up)
{
	(void)app_nf_handle(&machine, APP_NF_LINK_UP);
	(void)app_nf_handle(&machine, APP_NF_TIMER);

	for (unsigned int conflict = 1; conflict < APP_NF_V4_ATTEMPTS_MAX; conflict++) {
		zassert_equal(app_nf_handle(&machine, APP_NF_V4_REFUSED).action, APP_NF_NEXT_V4);
		zassert_equal(machine.v4_attempt, conflict);
	}
	zassert_equal(app_nf_handle(&machine, APP_NF_V4_REFUSED).action, APP_NF_NOTHING);
	zassert_equal(machine.state, APP_NF_ACTIVE, "IPv6 stays");
}

ZTEST(nf_machine, test_conflict_while_waiting_is_ignored)
{
	(void)app_nf_handle(&machine, APP_NF_LINK_UP);
	zassert_equal(app_nf_handle(&machine, APP_NF_V4_REFUSED).action, APP_NF_NOTHING);
	zassert_equal(machine.state, APP_NF_WAITING);
}

ZTEST(nf_machine, test_two_boards_starting_together)
{
	struct app_nf other;
	struct app_nf_step first, second;
	struct app_nf *early = &machine, *late = &other;

	app_nf_init(&other, id_b, sizeof(id_b));
	first = app_nf_handle(&machine, APP_NF_LINK_UP);
	second = app_nf_handle(&other, APP_NF_LINK_UP);
	if (second.delay_ms < first.delay_ms) {
		early = &other;
		late = &machine;
	}
	zassert_not_equal(first.delay_ms, second.delay_ms, "the jitter tells them apart");

	/* the earlier one announces; the later one hears its prefix and keeps quiet, the earlier one is not switched off */
	zassert_equal(app_nf_handle(early, APP_NF_TIMER).action, APP_NF_TAKE);
	zassert_equal(app_nf_handle(late, APP_NF_HEARD_PREFIX).action, APP_NF_ARM_TIMER);
	zassert_equal(app_nf_handle(early, APP_NF_HEARD_PREFIX).action, APP_NF_NOTHING);
	zassert_equal(early->state, APP_NF_ACTIVE);
	zassert_equal(late->state, APP_NF_SATISFIED);
}

ZTEST(nf_machine, test_two_boards_firing_in_one_instant_both_announce)
{
	struct app_nf other;

	app_nf_init(&other, id_b, sizeof(id_b));
	(void)app_nf_handle(&machine, APP_NF_LINK_UP);
	(void)app_nf_handle(&other, APP_NF_LINK_UP);
	(void)app_nf_handle(&machine, APP_NF_TIMER);
	(void)app_nf_handle(&other, APP_NF_TIMER);

	/* each one's own prefix differs, and hearing the other's does not stop either */
	(void)app_nf_handle(&machine, APP_NF_HEARD_PREFIX);
	(void)app_nf_handle(&other, APP_NF_HEARD_PREFIX);
	zassert_equal(machine.state, APP_NF_ACTIVE);
	zassert_equal(other.state, APP_NF_ACTIVE);
}

/* A board with two interfaces (Ethernet and the USB network): each has its own ID scope, addresses and machine. */
ZTEST_SUITE(nf_two_ifaces, NULL, NULL, NULL, NULL, NULL);

static size_t scoped(unsigned int scope, uint8_t *out, size_t size)
{
	return app_nf_scoped_id(id_a, sizeof(id_a), scope, out, size);
}

ZTEST(nf_two_ifaces, test_scope_zero_is_the_chip_id)
{
	uint8_t id[16];
	size_t length = scoped(0, id, sizeof(id));

	zassert_equal(length, sizeof(id_a));
	zassert_mem_equal(id, id_a, sizeof(id_a));
}

ZTEST(nf_two_ifaces, test_the_scopes_derive_different_addresses)
{
	uint8_t id0[16], id1[16], ula0[APP_NF_IPV6_LEN], ula1[APP_NF_IPV6_LEN], v4_0[APP_NF_IPV4_LEN], v4_1[APP_NF_IPV4_LEN];
	size_t length0 = scoped(0, id0, sizeof(id0)), length1 = scoped(1, id1, sizeof(id1));

	zassert_equal(length1, length0 + 1U);
	app_nf_ula_address(id0, length0, ula0);
	app_nf_ula_address(id1, length1, ula1);
	zassert_true(memcmp(ula0, ula1, APP_NF_IPV6_PREFIX_LEN) != 0, "one prefix per link");
	app_nf_ipv4_candidate(id0, length0, 0, v4_0);
	app_nf_ipv4_candidate(id1, length1, 0, v4_1);
	zassert_true(memcmp(v4_0, v4_1, sizeof(v4_0)) != 0, "one IPv4 candidate per link");
}

ZTEST(nf_two_ifaces, test_a_full_id_buffer_is_cut_not_overrun)
{
	uint8_t id[sizeof(id_a)];

	zassert_equal(scoped(1, id, sizeof(id)), sizeof(id_a));
	zassert_mem_equal(id, id_a, sizeof(id_a));
}

ZTEST(nf_two_ifaces, test_the_machines_run_independently)
{
	uint8_t id0[16], id1[16];
	struct app_nf lan, usb;
	size_t length0 = scoped(0, id0, sizeof(id0)), length1 = scoped(1, id1, sizeof(id1));

	app_nf_init(&lan, id0, length0);
	app_nf_init(&usb, id1, length1);
	/* both links come up, a router answers on Ethernet only */
	(void)app_nf_handle(&lan, APP_NF_LINK_UP);
	(void)app_nf_handle(&usb, APP_NF_LINK_UP);
	zassert_equal(app_nf_handle(&lan, APP_NF_HEARD_ROUTER).action, APP_NF_ARM_TIMER);
	zassert_equal(app_nf_handle(&usb, APP_NF_TIMER).action, APP_NF_TAKE, "the direct cable gets the fallback");
	zassert_equal(lan.state, APP_NF_SATISFIED);
	zassert_equal(usb.state, APP_NF_ACTIVE);

	/* the cable is pulled: the LAN's state is untouched */
	zassert_equal(app_nf_handle(&usb, APP_NF_LINK_DOWN).action, APP_NF_WITHDRAW);
	zassert_equal(usb.state, APP_NF_DOWN);
	zassert_equal(lan.state, APP_NF_SATISFIED);
}

ZTEST_SUITE(nf_mac, NULL, NULL, NULL, NULL, NULL);

ZTEST(nf_mac, test_the_mac_is_stable_unicast_and_locally_administered)
{
	uint8_t first[APP_NF_MAC_LEN], again[APP_NF_MAC_LEN], other[APP_NF_MAC_LEN];

	app_nf_mac_address(id_a, sizeof(id_a), first);
	app_nf_mac_address(id_a, sizeof(id_a), again);
	app_nf_mac_address(id_b, sizeof(id_b), other);
	zassert_mem_equal(first, again, sizeof(first), "the same at every boot");
	zassert_true(memcmp(first, other, sizeof(first)) != 0, "one MAC per chip");
	zassert_equal(first[0] & 0x01, 0, "unicast");
	zassert_equal(first[0] & 0x02, 0x02, "locally administered");
}

ZTEST_SUITE(nf_slots, NULL, NULL, NULL, NULL, NULL);

static int eth_marker, usb_marker;

ZTEST(nf_slots, test_events_find_the_slot_of_their_interface)
{
	const void *held[2] = {&eth_marker, &usb_marker};

	zassert_equal(app_nf_slot_find(held, 2, &eth_marker), 0);
	zassert_equal(app_nf_slot_find(held, 2, &usb_marker), 1);
	zassert_equal(app_nf_slot_find(held, 2, held), APP_NF_NO_SLOT, "a foreign interface has no slot");
}

ZTEST(nf_slots, test_a_missing_ethernet_does_not_take_a_slot_meaning)
{
	const void *held[2] = {NULL, &usb_marker};

	/* the lookup of an Ethernet MAC the board lacks gives NULL: it matches the free slot 0 of nobody */
	zassert_equal(app_nf_slot_find(held, 2, NULL), APP_NF_NO_SLOT);
	zassert_equal(app_nf_slot_free(held, 2), 0);
}

ZTEST(nf_slots, test_one_slot_is_full_after_one_interface)
{
	const void *held[1] = {NULL};

	zassert_equal(app_nf_slot_free(held, 1), 0);
	held[0] = &usb_marker;
	zassert_equal(app_nf_slot_free(held, 1), APP_NF_NO_SLOT, "a build with one interface has no second slot");
	zassert_equal(app_nf_slot_find(held, 1, &usb_marker), 0);
}

/* the claim as app_net_fallback_start() makes it: the interface's own slot, else the first free one */
static size_t claim(const void **held, size_t slots, const void *iface)
{
	size_t slot = app_nf_slot_find(held, slots, iface);

	if (slot == APP_NF_NO_SLOT) {
		slot = app_nf_slot_free(held, slots);
		if (slot != APP_NF_NO_SLOT) {
			held[slot] = iface;
		}
	}
	return slot;
}

ZTEST(nf_slots, test_a_second_start_of_an_interface_keeps_its_slot)
{
	const void *held[2] = {NULL, NULL};

	zassert_equal(claim(held, 2, &eth_marker), 0);
	zassert_equal(claim(held, 2, &usb_marker), 1);
	zassert_equal(claim(held, 2, &eth_marker), 0, "found, not given the next free slot");
	zassert_equal(claim(held, 2, &usb_marker), 1);
}

/* The slot scopes the interface's ID, so its ULA and IPv4 candidate follow the order of the starts: the multiapp starts
 * the Ethernet first (main.c) and documents it. */
ZTEST(nf_slots, test_the_addresses_follow_the_order_of_the_starts)
{
	const void *eth_first[2] = {NULL, NULL}, *usb_first[2] = {NULL, NULL};
	uint8_t eth_a[sizeof(id_a) + 4U], eth_b[sizeof(id_a) + 4U];
	size_t len_a, len_b;

	(void)claim(eth_first, 2, &eth_marker);
	(void)claim(eth_first, 2, &usb_marker);
	(void)claim(usb_first, 2, &usb_marker);
	(void)claim(usb_first, 2, &eth_marker);
	len_a = scoped(app_nf_slot_find(eth_first, 2, &eth_marker), eth_a, sizeof(eth_a));
	len_b = scoped(app_nf_slot_find(usb_first, 2, &eth_marker), eth_b, sizeof(eth_b));
	zassert_true(len_a != len_b || memcmp(eth_a, eth_b, len_a) != 0, "the Ethernet's ID depends on its slot");
}
