/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * `macdiag`: the MAC's own counters (receive misses, FIFO overflows with CONFIG_ETH_DWMAC_RX_FAST, the MMC statistics
 * that are not zero).
 */
#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/drivers/ethernet/eth_dwmac_fast.h>

static int cmd_macdiag(const struct shell *sh, size_t argc, char **argv)
{
	struct net_if *iface = net_if_get_default();
	const struct device *dev = net_if_get_device(iface);

#if defined(CONFIG_ETH_DWMAC_RX_FAST)
	struct dwmac_rx_stats rx_stats;

	dwmac_rx_stats_get(dev, &rx_stats);
	shell_print(sh, "dwmac irqs %u starved %u missed %u fifo_overflow %u",
		    rx_stats.irqs, rx_stats.starved, rx_stats.missed,
		    rx_stats.fifo_overflow);
#endif
#if defined(CONFIG_ETH_DWMAC_TX_FAST)
	shell_print(sh, "dwmac tx_underflow %u", dwmac_tx_underflows(dev));
#endif
#if defined(CONFIG_NET_STATISTICS_ETHERNET) && defined(CONFIG_NET_STATISTICS_ETHERNET_VENDOR)
	const struct ethernet_api *api = dev->api;
	struct net_stats_eth *stats =
		api->get_stats_type == NULL ? NULL : api->get_stats_type(dev, iface, ETHERNET_STATS_TYPE_VENDOR);

	for (unsigned int i = 0; stats != NULL && stats->vendor != NULL && stats->vendor[i].key != NULL; i++) {
		if (stats->vendor[i].value != 0U) {
			shell_print(sh, "mmc %s %u", stats->vendor[i].key, (unsigned int)stats->vendor[i].value);
		}
	}
#endif
	shell_print(sh, "net processing_error %u", (unsigned int)iface->stats.processing_error);
	return 0;
}

SHELL_CMD_REGISTER(macdiag, NULL, "MAC counters", cmd_macdiag);
