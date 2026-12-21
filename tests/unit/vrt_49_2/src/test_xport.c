/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Which transport answers a datagram, from the interface it came in on (vrt_xport.h), and that the interface is part of
 * who a subscriber is (a cookie and a stream are for one link). Hardware only: the sockets of the USB network
 * (ncm_tx.c) and the receive hook of the dwmac MAC.
 */

#include <string.h>

#include <zephyr/ztest.h>

#include "ctlproto.h"
#include "peer.h"
#include "vrt_xport.h"

#define DWMAC_IDX 1U
#define NCM_IDX   2U

ZTEST_SUITE(vrt_xport, NULL, NULL, NULL, NULL, NULL);

ZTEST(vrt_xport, test_each_interface_has_its_transport)
{
	zassert_equal(vrt_xport_select(DWMAC_IDX, DWMAC_IDX, NCM_IDX), VRT_XPORT_DWMAC);
	zassert_equal(vrt_xport_select(NCM_IDX, DWMAC_IDX, NCM_IDX), VRT_XPORT_NCM);
}

ZTEST(vrt_xport, test_the_order_of_the_indexes_does_not_matter)
{
	zassert_equal(vrt_xport_select(1U, 2U, 1U), VRT_XPORT_NCM);
	zassert_equal(vrt_xport_select(2U, 2U, 1U), VRT_XPORT_DWMAC);
}

ZTEST(vrt_xport, test_another_interface_is_refused)
{
	zassert_equal(vrt_xport_select(3U, DWMAC_IDX, NCM_IDX), VRT_XPORT_NONE);
	zassert_equal(vrt_xport_select(0U, DWMAC_IDX, NCM_IDX), VRT_XPORT_NONE);
}

ZTEST(vrt_xport, test_a_build_without_the_usb_network_never_answers_over_it)
{
	zassert_equal(vrt_xport_select(DWMAC_IDX, DWMAC_IDX, 0U), VRT_XPORT_DWMAC);
	zassert_equal(vrt_xport_select(NCM_IDX, DWMAC_IDX, 0U), VRT_XPORT_NONE);
	/* index 0 is "none" on both sides: it never matches an interface that is missing */
	zassert_equal(vrt_xport_select(0U, 0U, 0U), VRT_XPORT_NONE);
}

static struct peer host(uint8_t ifidx)
{
	struct peer peer = {.v6 = true, .port = 40000, .ifidx = ifidx};

	/* the same link-local pair of addresses on both links, as a host with two cables has it */
	peer.addr[0] = 0xfeU;
	peer.addr[1] = 0x80U;
	peer.addr[15] = 1U;
	peer.local[0] = 0xfeU;
	peer.local[1] = 0x80U;
	peer.local[15] = 2U;
	memset(peer.mac, 0x22, sizeof(peer.mac));
	return peer;
}

ZTEST(vrt_xport, test_a_subscriber_is_one_link)
{
	const struct peer on_ethernet = host(DWMAC_IDX), on_usb = host(NCM_IDX), again = host(DWMAC_IDX);

	zassert_true(ctl_peer_same(&on_ethernet, &again));
	zassert_false(ctl_peer_same(&on_ethernet, &on_usb));
}

ZTEST(vrt_xport, test_a_cookie_is_for_one_link)
{
	const uint8_t key[16] = {1, 2, 3};
	struct ctl_proto proto;
	const struct peer on_ethernet = host(DWMAC_IDX), on_usb = host(NCM_IDX);
	uint8_t cookie_ethernet[8], cookie_usb[8];

	ctl_proto_init(&proto, key, DWMAC_IDX, 5000);
	ctl_proto_cookie(&proto, &on_ethernet, 7U, cookie_ethernet);
	ctl_proto_cookie(&proto, &on_usb, 7U, cookie_usb);
	zassert_not_equal(memcmp(cookie_ethernet, cookie_usb, sizeof(cookie_usb)), 0);
}
