/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The USB network as a way out (ncm_tx.h). The sending contexts are bound to the interface and to the control port
 * with SO_REUSEPORT on both them and the control contexts (net.c): none of them has a receive callback, so a datagram
 * for the port reaches the control context only.
 */

#include "ncm_tx.h"

#if VRT_HAS_NCM

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_if.h>
#include <zephyr/sys/atomic.h>

LOG_MODULE_DECLARE(vrt, LOG_LEVEL_INF);

BUILD_ASSERT(IS_ENABLED(CONFIG_NET_CONTEXT_REUSEPORT),
	     "the sending contexts share the control port: CONFIG_NET_CONTEXT_REUSEPORT (multiapp/ncm.conf)");
/* the transmit mode's status and samples are raw Ethernet frames of the dwmac MAC only */
BUILD_ASSERT(!IS_ENABLED(CONFIG_APP_VRT_TX), "the USB network carries the receive mode only");

enum { CTX_V6, CTX_V4, CTX_COUNT };

static struct net_context *contexts[CTX_COUNT];
/* written by the sender thread and the control thread */
static struct {
	atomic_t sent, down, errors, last_errno;
} stats;

union address {
	struct net_sockaddr_in6 v6;
	struct net_sockaddr_in v4;
};

int ncm_tx_share_port(struct net_context *ctx)
{
	bool enable = true;

	return net_context_set_option(ctx, NET_OPT_REUSEPORT, &enable, sizeof(enable));
}

static int open_one(net_sa_family_t family, struct net_if *usb, struct net_context **out)
{
	struct net_context *ctx;
	int ret = net_context_get(family, NET_SOCK_DGRAM, NET_IPPROTO_UDP, &ctx);

	if (ret != 0) {
		return ret;
	}
	net_context_bind_iface(ctx, usb);
	ret = ncm_tx_share_port(ctx);
	if (ret == 0 && family == NET_AF_INET6) {
		struct net_sockaddr_in6 address = {.sin6_family = NET_AF_INET6, .sin6_port = net_htons(CONFIG_APP_VRT_PORT)};

		ret = net_context_bind(ctx, (struct net_sockaddr *)&address, sizeof(address));
	} else if (ret == 0) {
		struct net_sockaddr_in address = {.sin_family = NET_AF_INET, .sin_port = net_htons(CONFIG_APP_VRT_PORT)};

		ret = net_context_bind(ctx, (struct net_sockaddr *)&address, sizeof(address));
	}
	if (ret != 0) {
		(void)net_context_put(ctx);
		return ret;
	}
	*out = ctx;
	return 0;
}

int ncm_tx_open(void)
{
	struct net_if *usb = vrt_ncm_iface();
	int ret;

	if (usb == NULL) {
		return -ENODEV;
	}
	atomic_set(&stats.sent, 0);
	atomic_set(&stats.down, 0);
	atomic_set(&stats.errors, 0);
	atomic_set(&stats.last_errno, 0);
	ret = open_one(NET_AF_INET6, usb, &contexts[CTX_V6]);
	if (ret != 0) {
		LOG_ERR("USB network, IPv6 sender: %d", ret);
	}
	/* IPv4 is tried also when IPv6 failed: a host may use only that */
	int ret4 = open_one(NET_AF_INET, usb, &contexts[CTX_V4]);

	if (ret4 != 0) {
		LOG_ERR("USB network, IPv4 sender: %d", ret4);
	}
	return ret != 0 ? ret : ret4;
}

void ncm_tx_close(void)
{
	for (unsigned int k = 0; k < CTX_COUNT; k++) {
		struct net_context *ctx = contexts[k];

		contexts[k] = NULL;
		if (ctx != NULL) {
			(void)net_context_put(ctx);
		}
	}
}

bool ncm_tx_up(void)
{
	struct net_if *usb = vrt_ncm_iface();

	return usb != NULL && net_if_is_up(usb) && net_if_is_carrier_ok(usb);
}

/* the destination as the stack takes it: a link-local address is told its interface by the scope */
static net_socklen_t destination(const struct peer *dest, union address *address)
{
	memset(address, 0, sizeof(*address));
	if (dest->v6) {
		address->v6.sin6_family = NET_AF_INET6;
		address->v6.sin6_port = net_htons(dest->port);
		address->v6.sin6_scope_id = dest->ifidx;
		memcpy(&address->v6.sin6_addr, dest->addr, 16);
		return sizeof(address->v6);
	}
	address->v4.sin_family = NET_AF_INET;
	address->v4.sin_port = net_htons(dest->port);
	memcpy(&address->v4.sin_addr, dest->addr, 4);
	return sizeof(address->v4);
}

int ncm_tx_send(const struct peer *dest, struct net_iovec *iov, size_t count)
{
	struct net_context *ctx = contexts[dest->v6 ? CTX_V6 : CTX_V4];
	union address address;
	struct net_msghdr message = {.msg_name = &address, .msg_iov = iov, .msg_iovlen = count};
	int ret;

	if (ctx == NULL) {
		return -ENOTCONN;
	}
	if (!ncm_tx_up()) {
		/* no host yet: drop instead of queueing stale samples */
		atomic_inc(&stats.down);
		return -ENETDOWN;
	}
	message.msg_namelen = destination(dest, &address);
	ret = net_context_sendmsg(ctx, &message, 0, NULL, K_NO_WAIT, NULL);
	if (ret < 0) {
		atomic_inc(&stats.errors);
		atomic_set(&stats.last_errno, -ret);
		return ret;
	}
	atomic_inc(&stats.sent);
	return 0;
}

void ncm_tx_print(const struct shell *sh)
{
	shell_print(sh, "usb network: %ld sent, %ld while down, %ld errors (last %ld)%s", (long)atomic_get(&stats.sent),
		    (long)atomic_get(&stats.down), (long)atomic_get(&stats.errors), (long)atomic_get(&stats.last_errno), ncm_tx_up() ? "" : ", no carrier");
}

#endif /* VRT_HAS_NCM */
