/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The half duplex VITA 49.2 radio over Ethernet of the ESP32-S31-Function-CoreBoard-1: gapless I/Q from the diag16
 * ring to a host (receive mode, what the receive-only predecessor did) and a DAC stream from the host (transmit mode, what
 * the transmit-only predecessor did), one at a time, one subscriber, one control port (UDP 4992). See ../README.rst.
 *
 * The threads: the mode owner (mode.c) brings the library up and owns every switch between the modes, the
 * control thread (net.c) handles the one port, and this one, the main thread, is the transmit stream's control
 * thread (tx_stream.c: the chain on and off, the report at the end of a run) for good.
 */

#include <zephyr/app_version.h>
#include <zephyr/kernel.h>
#include <zephyr/drivers/ethernet/eth_dwmac_fast.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_mgmt.h>

#if defined(CONFIG_APP_NET_FALLBACK) && !defined(LL_EXTENSION_BUILD)
#include "app_net_fallback.h"
#endif
#include "mode.h"
#include "net.h"
#include "vrt_app.h"
#if defined(CONFIG_MULTIAPP_WEB)
#include <multiapp/main_gate.h>
#endif
#if defined(CONFIG_APP_VRT_TX)
#include "tx_boot.h"
#include "tx_shell.h"
#include "tx_stream.h"
#endif

LOG_MODULE_REGISTER(vrt, LOG_LEVEL_INF);

static struct net_mgmt_event_callback addr_cb;
#if defined(CONFIG_MULTIAPP_WEB)
static bool addr_cb_added;
/* main() has run to its end: a stop that came earlier would find nothing set up yet, and main() would then set it up */
static atomic_t main_finished;
#endif

/* The board's addresses to the log: where to point the host tools */
static void addr_event(struct net_mgmt_event_callback *callback, uint64_t event, struct net_if *iface)
{
	ARG_UNUSED(callback);
	if (event == NET_EVENT_IPV4_ADDR_ADD) {
		char text[NET_IPV4_ADDR_LEN];

		for (int k = 0; k < NET_IF_MAX_IPV4_ADDR; k++) {
			struct net_if_addr *ifaddr = &iface->config.ip.ipv4->unicast[k].ipv4;

			if (ifaddr->is_used && net_addr_ntop(NET_AF_INET, &ifaddr->address.in_addr, text, sizeof(text))) {
				LOG_INF("IPv4 address %s", text);
			}
		}
	} else if (event == NET_EVENT_IPV6_ADDR_ADD) {
		char text[NET_IPV6_ADDR_LEN];

		for (int k = 0; k < NET_IF_MAX_IPV6_ADDR; k++) {
			struct net_if_addr *ifaddr = &iface->config.ip.ipv6->unicast[k];

			if (ifaddr->is_used && net_addr_ntop(NET_AF_INET6, &ifaddr->address.in6_addr, text, sizeof(text))) {
				LOG_INF("IPv6 address %s", text);
			}
		}
	}
}

#if defined(CONFIG_MULTIAPP_WEB)
static int bring_up(void);

int main(void)
{
	int ret = bring_up();

	multiapp_main_done(&main_finished);
	return ret;
}

static int bring_up(void)
#else
int main(void)
#endif
{
	struct net_if *iface = net_if_get_first_by_type(&NET_L2_GET_NAME(ETHERNET));
	const struct device *eth;
	int ret;

	LOG_INF("vrt_49_2 %s", APP_VERSION_STRING);
#if defined(CONFIG_APP_VRT_TX)
	tx_mem_report();
#endif
	if (iface == NULL) {
		LOG_ERR("no Ethernet interface");
		vrt_app_failed("no Ethernet interface");
#if defined(CONFIG_APP_VRT_TX)
		tx_stream_ctl_run();
#endif
		return 0;
	}
	net_mgmt_init_event_callback(&addr_cb, addr_event, NET_EVENT_IPV4_ADDR_ADD | NET_EVENT_IPV6_ADDR_ADD);
	net_mgmt_add_event_callback(&addr_cb);
#if defined(CONFIG_MULTIAPP_WEB)
	addr_cb_added = true;
#endif
	eth = net_if_get_device(iface);
	/* what the control path reports to is there before it opens the port: the receive path, the command handler, the
	 * mode owner (a subscriber's first datagram is a request to it) */
	if (rxs_init(iface) != 0) {
		LOG_ERR("the receive path did not initialize");
		vrt_app_failed("the receive path did not initialize");
		return 0;
	}
	rx_ctl_init();
	mode_init(iface);
	ret = net_init(eth, iface);
	if (ret != 0) {
		LOG_ERR("network: %d", ret);
	}
#if defined(CONFIG_APP_NET_FALLBACK) && !defined(LL_EXTENSION_BUILD)
	/* as an extension of multiapp the host makes the call */
	int fallback_ret = app_net_fallback_start(iface);

	if (fallback_ret != 0) {
		LOG_WRN("address fallback not started: %d", fallback_ret);
	}
#endif
#if defined(CONFIG_APP_VRT_TX)
	tx_shell_init(eth, iface);
#endif
	vrt_app_set_up();
#if defined(CONFIG_MULTIAPP_WEB)
	vrt_ext_register();
#endif
#if defined(CONFIG_APP_VRT_TX)
	LOG_INF("receive: vrt_udp (or any VRT receiver) on UDP %d, transmit: vrt_tx (RF only after \"tx init\", \"tx arm\")",
		CONFIG_APP_VRT_PORT);
	/* this thread ends and starts the runs' chain and report (tx_stream.c) */
	tx_stream_ctl_run();
#else
	return 0;
#endif
}

#if defined(CONFIG_MULTIAPP_WEB)
/* Time for a callback that the stack or the MAC started just before its counter reached zero to run out */
#define STOP_SETTLE_MS 10
/*
 * The web build's stop (multiapp_app_stop() in apps/multiapp/ext/vrt_ext.c). The order: the control ports and thread
 * (nothing asks for a subscription any more), the subscription, the receive mode and the owner (the radio off, the
 * radio and sender threads end, the MAC has sent what it held), the frames of the replies, the address callback.
 * Every wait is bounded; the first that fails ends the stop with its error and the host reboots instead. The shell
 * roots and the web callbacks are gone before this runs. Run again after a failed stop it continues where it can.
 */
int vrt_app_stop(void)
{
	int ret = multiapp_main_wait(&main_finished);

	if (ret != 0) {
		return ret;
	}
	ret = net_stop_input();
	if (ret != 0) {
		return ret;
	}
	rxs_unsubscribe();
	ret = mode_stop();
	if (ret != 0) {
		return ret;
	}
	ret = net_stop_output();
	if (ret != 0) {
		return ret;
	}
	if (addr_cb_added) {
		(void)net_mgmt_del_event_callback(&addr_cb);
		addr_cb_added = false;
	}
	k_msleep(STOP_SETTLE_MS);
	return 0;
}
#endif
