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
#include <zephyr/net/net_pkt.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/atomic.h>

#include "ncm_budget.h"

LOG_MODULE_DECLARE(vrt, LOG_LEVEL_INF);

BUILD_ASSERT(IS_ENABLED(CONFIG_NET_CONTEXT_REUSEPORT),
	     "the sending contexts share the control port: CONFIG_NET_CONTEXT_REUSEPORT (multiapp/ncm.conf)");
/* the stream has a transmit queue of its own: a blocked NCM send (no host reading) stops that queue, not the Ethernet's */
BUILD_ASSERT(IS_ENABLED(CONFIG_NET_CONTEXT_PRIORITY) && CONFIG_NET_TC_TX_COUNT >= 2,
	     "NET_CONTEXT_PRIORITY and NET_TC_TX_COUNT >= 2 give the USB network its own queue (multiapp/ncm.conf)");
/* the transmit mode's status and samples are raw Ethernet frames of the dwmac MAC only */
BUILD_ASSERT(!IS_ENABLED(CONFIG_APP_VRT_TX), "the USB network carries the receive mode only");

enum { CTX_V6, CTX_V4, CTX_COUNT };

/* Strict priority mapping with two classes (net_tc_mapping.h): priorities 0-3 are the first queue (everything else),
 * 4-7 the second. */
#define NCM_PRIORITY 4U
/* a sender context that could not be opened is tried again at most this often (the stack's contexts may be free later) */
#define REOPEN_MS 1000

static struct net_context *contexts[CTX_COUNT];
/* written by the sender thread and the control thread */
static struct {
	atomic_t sent, down, errors, last_errno, shed, open_errno;
	/* datagrams handed to the stack, and ones the stack is through with (the driver took them, or they were dropped) */
	atomic_t queued, completed;
} stats;
static int64_t reopen_after;

/* the transmit thread is through with a datagram of ours: the driver has copied it into its transfer, or it was dropped */
static void sent_cb(struct net_context *context, int status, void *user_data)
{
	ARG_UNUSED(context);
	ARG_UNUSED(status);
	ARG_UNUSED(user_data);
	atomic_inc(&stats.completed);
}
/* set while one thread reopens the missing contexts (ncm_tx_send()) */
static atomic_t reopening;

union address {
	struct net_sockaddr_in6 v6;
	struct net_sockaddr_in v4;
};

int ncm_tx_share_port(struct net_context *ctx)
{
	/* an int as for setsockopt(): the stack refuses a bool of one byte with -EINVAL */
	int enable = 1;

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
	ret = net_context_set_option(ctx, NET_OPT_PRIORITY, &(uint8_t){NCM_PRIORITY}, sizeof(uint8_t));
	if (ret == 0) {
		ret = ncm_tx_share_port(ctx);
	}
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

/* Both families; 0, or the first error (also in stats.open_errno). IPv4 is tried also when IPv6 failed: a host may use only that. */
static int open_missing(void)
{
	struct net_if *usb = vrt_ncm_iface();
	int ret = 0;

	for (unsigned int k = 0; k < CTX_COUNT; k++) {
		if (contexts[k] != NULL) {
			continue;
		}
		int one = open_one(k == CTX_V6 ? NET_AF_INET6 : NET_AF_INET, usb, &contexts[k]);

		if (one != 0) {
			LOG_ERR("USB network, %s sender: %d", k == CTX_V6 ? "IPv6" : "IPv4", one);
			ret = ret != 0 ? ret : one;
		}
	}
	atomic_set(&stats.open_errno, -ret);
	return ret;
}

int ncm_tx_open(void)
{
	if (vrt_ncm_iface() == NULL) {
		return -ENODEV;
	}
	atomic_set(&stats.sent, 0);
	atomic_set(&stats.down, 0);
	atomic_set(&stats.errors, 0);
	atomic_set(&stats.last_errno, 0);
	atomic_set(&stats.shed, 0);
	atomic_set(&stats.queued, 0);
	atomic_set(&stats.completed, 0);
	reopen_after = 0;
	return open_missing();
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

/* a transmit packet is free beyond the reserve of the other senders (ncm_budget.h) */
static bool tx_budget_left(void)
{
	struct k_mem_slab *tx_slab;

	net_pkt_get_info(NULL, &tx_slab, NULL, NULL);
	return vrt_ncm_budget_allows(k_mem_slab_num_free_get(tx_slab), VRT_NCM_TX_RESERVE);
}

/* The source address of the datagram is the one the host sent to (peer.local), as on the Ethernet path: a host tool that
 * connect()s drops a datagram from another address. Fills the control message of `message`, which has room for it. */
static void source_hint(const struct peer *dest, struct net_msghdr *message)
{
	struct net_cmsghdr *cmsg = NET_CMSG_FIRSTHDR(message);

	if (dest->v6) {
		struct net_in6_pktinfo info = {0};

		memcpy(&info.ipi6_addr, dest->local, 16);
		cmsg->cmsg_level = NET_IPPROTO_IPV6;
		cmsg->cmsg_type = ZSOCK_IPV6_PKTINFO;
		cmsg->cmsg_len = NET_CMSG_LEN(sizeof(info));
		memcpy(NET_CMSG_DATA(cmsg), &info, sizeof(info));
		message->msg_controllen = NET_CMSG_SPACE(sizeof(info));
		return;
	}
	struct net_in_pktinfo info = {0};

	memcpy(&info.ipi_spec_dst, dest->local, 4);
	cmsg->cmsg_level = NET_IPPROTO_IP;
	cmsg->cmsg_type = ZSOCK_IP_PKTINFO;
	cmsg->cmsg_len = NET_CMSG_LEN(sizeof(info));
	memcpy(NET_CMSG_DATA(cmsg), &info, sizeof(info));
	message->msg_controllen = NET_CMSG_SPACE(sizeof(info));
}

int ncm_tx_send(const struct peer *dest, struct net_iovec *iov, size_t count)
{
	uint8_t control[NET_CMSG_SPACE(sizeof(struct net_in6_pktinfo))] __aligned(sizeof(long));
	struct net_context *ctx = contexts[dest->v6 ? CTX_V6 : CTX_V4];
	union address address;
	struct net_msghdr message = {.msg_name = &address, .msg_iov = iov, .msg_iovlen = count, .msg_control = control,
				     .msg_controllen = sizeof(control)};
	int ret;

	if (ctx == NULL && k_uptime_get() >= reopen_after) {
		/* the sender and the control thread both get here: one opens, the other tries again later */
		if (atomic_cas(&reopening, 0, 1)) {
			if (contexts[dest->v6 ? CTX_V6 : CTX_V4] == NULL) {
				reopen_after = k_uptime_get() + REOPEN_MS;
				(void)open_missing();
			}
			atomic_set(&reopening, 0);
		}
		ctx = contexts[dest->v6 ? CTX_V6 : CTX_V4];
	}
	if (ctx == NULL) {
		return -ENOTCONN;
	}
	if (!ncm_tx_up()) {
		/* no host yet: drop instead of queueing stale samples */
		atomic_inc(&stats.down);
		return -ENETDOWN;
	}
	if (!tx_budget_left()) {
		/* the host does not read, or the other senders hold the pool: shed the datagram, the host sees the gap */
		atomic_inc(&stats.shed);
		return -ENOBUFS;
	}
	message.msg_namelen = destination(dest, &address);
	source_hint(dest, &message);
	/* counted before the call: the transmit thread may be through with the datagram before it returns */
	atomic_inc(&stats.queued);
	ret = net_context_sendmsg(ctx, &message, 0, sent_cb, K_NO_WAIT, NULL);
	if (ret < 0) {
		atomic_inc(&stats.completed);
		atomic_inc(&stats.errors);
		atomic_set(&stats.last_errno, -ret);
		return ret;
	}
	atomic_inc(&stats.sent);
	return 0;
}

bool ncm_tx_drain(unsigned int timeout_ms)
{
	const int64_t end = k_uptime_get() + timeout_ms;

	while (atomic_get(&stats.completed) - atomic_get(&stats.queued) < 0) {
		if (k_uptime_get() >= end) {
			return false;
		}
		k_usleep(100);
	}
	return true;
}

void ncm_tx_print(const struct shell *sh)
{
	shell_print(sh, "usb network: %ld sent, %ld while down, %ld shed (pool), %ld errors (last %ld)%s",
		    (long)atomic_get(&stats.sent), (long)atomic_get(&stats.down), (long)atomic_get(&stats.shed),
		    (long)atomic_get(&stats.errors), (long)atomic_get(&stats.last_errno), ncm_tx_up() ? "" : ", no carrier");
	if (atomic_get(&stats.open_errno) != 0) {
		shell_warn(sh, "usb network: no sender context (error %ld): the replies and the stream over it fail",
			   (long)atomic_get(&stats.open_errno));
	}
}

#endif /* VRT_HAS_NCM */
