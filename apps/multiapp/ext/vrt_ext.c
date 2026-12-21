/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * vrt_49_2 as an extension of the multiapp host's web build: the live state for the host's /vrt_49_2/info and the
 * page of apps (callbacks, multiapp/web.h), and the stop hook. The rest of the app is the standalone image's code
 * (apps/vrt_49_2/src), which has no HTTP and no stop of its own. Receive only: the web build has no transmit mode.
 *
 * The callbacks run on a thread of the HTTP server: they take spinlocks of a few instructions and no mutex, and
 * they write into the host's buffer.
 */

#include <errno.h>
#include <stdio.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/net_if.h>

#include <multiapp/web.h>

#include "peer.h"
#include "vrt_app.h"

LOG_MODULE_DECLARE(vrt, LOG_LEVEL_INF);

/* The host's _vita49._udp record says tx=0 (web.c). */
BUILD_ASSERT(!IS_ENABLED(CONFIG_APP_VRT_TX), "the host announces a receive only vrt_49_2");

/* The first IPv4 address of the board, "" when it has none yet (the page asks again). */
static void ipv4_text(char *text, size_t size)
{
	struct net_if *iface = net_if_get_first_by_type(&NET_L2_GET_NAME(ETHERNET));

	text[0] = '\0';
	if (iface == NULL || iface->config.ip.ipv4 == NULL) {
		return;
	}
	for (int k = 0; k < NET_IF_MAX_IPV4_ADDR; k++) {
		const struct net_if_addr *ifaddr = &iface->config.ip.ipv4->unicast[k].ipv4;

		if (ifaddr->is_used && net_addr_ntop(NET_AF_INET, &ifaddr->address.in_addr, text, size) != NULL) {
			return;
		}
	}
	text[0] = '\0';
}

static void peer_text(const struct peer *peer, char *text, size_t size)
{
	if (net_addr_ntop(peer->v6 ? NET_AF_INET6 : NET_AF_INET, peer->addr, text, size) == NULL) {
		text[0] = '\0';
	}
}

static int info_json(char *buffer, size_t size)
{
	char address[NET_IPV4_ADDR_LEN], subscriber[NET_INET6_ADDRSTRLEN];
	struct radio_state radio;
	struct peer peer;
	const bool subscribed = rxs_peer(&peer);
	int len;

	ipv4_text(address, sizeof(address));
	peer_text(&peer, subscriber, sizeof(subscriber));
	radio_get(&radio);
	len = snprintf(buffer, size,
		       "{\"address\":\"%s\",\"control_port\":%d,\"subscriber\":%s%s%s,\"subscriber_port\":%u,"
		       "\"rate_hz\":%u,\"frequency_hz\":%llu,\"gain\":%d,\"streaming\":%s,\"dropped_samples\":%llu}",
		       address, CONFIG_APP_VRT_PORT, subscribed ? "\"" : "null", subscribed ? subscriber : "",
		       subscribed ? "\"" : "", subscribed ? peer.port : 0U, radio.rate_hz, (unsigned long long)radio.freq_hz,
		       radio.gain, subscribed && radio.on ? "true" : "false", (unsigned long long)vrt_cells_lost_samples(&cells));
	return (len < 0 || (size_t)len >= size) ? -ENOSPC : len;
}

static bool in_use(char *who, size_t size)
{
	struct peer peer;

	if (!rxs_peer(&peer)) {
		return false;
	}
	peer_text(&peer, who, size);
	return true;
}

static const struct multiapp_web_app web_app = {
	.name = "vrt_49_2",
	.info = info_json,
	.in_use = in_use,
};

void vrt_ext_register(void)
{
	int ret = multiapp_web_register(&web_app);

	if (ret != 0) {
		LOG_ERR("web callbacks: %d", ret);
	}
	/* the control port is bound: net_init() has run */
	multiapp_web_announce_vita49(CONFIG_APP_VRT_PORT);
}

/*
 * The host has removed the callbacks before this call and waited for the running ones (unregistering returns 0 at
 * once); it stays for a host that does not. A stop that cannot finish returns an error: the host reboots instead.
 */
int multiapp_app_stop(void)
{
	/* before the control port closes: no answer may point a client at a dead port */
	multiapp_web_announce_vita49(0);

	int ret = multiapp_web_unregister(&web_app);

	if (ret != 0) {
		return ret;
	}
	return vrt_app_stop();
}
