/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The USB network (CDC-NCM) as a way out for vrt_49_2's replies (the stream's frames take the class's fast path, rx_send.c).
 * The dwmac path (rx_send.c, net.c) hands prepared frames to the MAC; this one gives UDP datagrams to the network stack, from a context per IP family that is
 * bound to the USB interface (so the interface does not depend on routing) and to the control port (so that every
 * packet comes from the port the host wrote to). The stack resolves the neighbour, adds the IP and UDP headers and
 * the checksum, and the NCM driver packs the datagrams into transfers.
 *
 * The send call takes the destination peer and a scatter list; nothing here holds a stream.
 *
 * Without the USB network in the build (VRT_HAS_NCM 0: the standalone image) the calls are empty stubs, the callers
 * never reach them (no interface has the USB index).
 */

#ifndef VRT_NCM_TX_H
#define VRT_NCM_TX_H

#include <errno.h>
#include <stddef.h>

#include <zephyr/net/net_context.h>
#include <zephyr/shell/shell.h>

#include "peer.h"
#include "vrt_iface.h"

#if VRT_HAS_NCM

/** Share the control port with the sending contexts: call on a control context before it binds. */
int ncm_tx_share_port(struct net_context *ctx);
/** Open the sending contexts of both families on the control port. 0, or -errno. */
int ncm_tx_open(void);
void ncm_tx_close(void);
/** The cable is in and the host has configured the link. */
bool ncm_tx_up(void);
/**
 * One datagram of `count` pieces to `to` from the control port, over the USB interface. 0, or -errno:
 * -ENETDOWN (no carrier: counted, nothing queued), -ENOBUFS (no packet buffer within the stack's wait), others as
 * net_context_sendmsg().
 */
int ncm_tx_send(const struct peer *dest, struct net_iovec *iov, size_t count);
/**
 * Wait up to `timeout_ms` until every datagram handed to ncm_tx_send() is out of the stack's transmit queue (copied into the
 * driver's transfer). The stream's frames take the class's fast path, not this queue: a context sent before them must have
 * passed it, or it would reach the host behind frames that follow it. False: not drained in time (no host reading).
 */
bool ncm_tx_drain(unsigned int timeout_ms);
void ncm_tx_print(const struct shell *sh);

#else

static inline int ncm_tx_share_port(struct net_context *ctx)
{
	ARG_UNUSED(ctx);
	return 0;
}

static inline int ncm_tx_open(void)
{
	return 0;
}

static inline void ncm_tx_close(void)
{
}

static inline bool ncm_tx_up(void)
{
	return false;
}

static inline int ncm_tx_send(const struct peer *dest, struct net_iovec *iov, size_t count)
{
	ARG_UNUSED(dest);
	ARG_UNUSED(iov);
	ARG_UNUSED(count);
	return -ENODEV;
}

static inline bool ncm_tx_drain(unsigned int timeout_ms)
{
	ARG_UNUSED(timeout_ms);
	return true;
}

static inline void ncm_tx_print(const struct shell *sh)
{
	ARG_UNUSED(sh);
}

#endif /* VRT_HAS_NCM */

#endif /* VRT_NCM_TX_H */
