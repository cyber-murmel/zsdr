/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The ring sender's glue (ring.h): the slots in PSRAM, the producer (radio thread), the thread that builds and sends the
 * segments and the hook of the TCP stack (tcp_ext_tx.h). The state machine is ring_tcp.c's, the headers tcpframe.c's.
 *
 * Locks: the stack calls the ops with its connection lock held, and the ops take `lock` (a spinlock), never the
 * reverse. The thread calls net_tcp_ext_*() without `lock`. The transmit reference of a slot (rs_tx_begin()) is
 * taken by rt_poll() and dropped by the MAC's completion, so a slot is reused only when it is acknowledged and the
 * MAC is done with it.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/cache.h>
#include <zephyr/drivers/ethernet/eth_dwmac_fast.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/tcp_ext_tx.h>
#include <zephyr/net/websocket.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/fdtable.h>
#include <zephyr/sys/util.h>

#include <zsdr/zsdr_diag16.h>
#include <zsdr/zsdr_place.h>

#include "websocket_internal.h"

#include "pack.h"
#include "radio.h"
#include "ring.h"
#include "ring_tcp.h"
#include "stream.h"
#include "tcpframe.h"

LOG_MODULE_REGISTER(ring, LOG_LEVEL_INF);

#define NSLOT      256U
#define NCTL       4U
#define STRIDE     1536U
#define TCP_OFF    8U /* the segment in the slot: the samples then start 16 aligned */
#define PKT_SAMPLE 1360U
#define PKT_BYTES  (VRT_DATA_HDR_BYTES + PKT_SAMPLE + VRT_TRAILER_BYTES)
#define SEG_BYTES  (4U + PKT_BYTES) /* 1388 */
#define PER_NODE   3U
#define NHDR       72U
#define HDR_STRIDE 128U
#define BATCH      8U
#define NO_SLOT    0xffffU
#define MSS_MIN    SEG_BYTES
#define STACK      2560
#define PRIO       3
#define DRAIN_MS   1000U
#define POLL_MS    20U
#define NPEERS     8U

BUILD_ASSERT(ZSDR_DIAG16_PAYLOAD == PER_NODE * PKT_SAMPLE, "a node is three packets");
BUILD_ASSERT(TCP_OFF + SEG_BYTES <= STRIDE, "a segment fits its slot");
BUILD_ASSERT(NHDR >= CONFIG_DWMAC_NB_TX_DESCS, "a header for every descriptor");
BUILD_ASSERT(TF_HDR6_LEN <= HDR_STRIDE, "a header fits");

/* PSRAM: the slots, their metadata, the pool and the sender, the headers (the MAC reads them from there too) */
static uint8_t slot_buf[NSLOT][STRIDE] ZSDR_PSRAM_NOINIT_ATTR __aligned(64);
static struct rs_slot slot_meta[NSLOT] ZSDR_PSRAM_NOINIT_ATTR;
static struct rs_pool pool ZSDR_PSRAM_NOINIT_ATTR;
static struct rt rt ZSDR_PSRAM_NOINIT_ATTR;
static uint8_t hdr_buf[NHDR][HDR_STRIDE] ZSDR_PSRAM_NOINIT_ATTR __aligned(64);

static struct k_spinlock lock;
static uint8_t hdr_free[NHDR];
static unsigned int hdr_n;
static struct tf_tmpl tmpl;
static struct net_tcp_ext ext;
static struct net_context *conn;
static const struct device *eth;
static bool rt_ready; /* under lock */
static bool rt_inited; /* rt and pool were set up by an attach at least once */
static struct rt_ack pend_ack; /* the latest ack before rt_ready (under lock) */
static bool pend_valid;
static bool detached; /* the stack took the transmit side back (peer FIN, close): never advance snd_nxt (under lock) */
static bool ctl_blocked; /* ops->queue answered -EAGAIN (under lock) */
static atomic_t is_active, closed, stop, drain, outstanding;
static int64_t drain_until;
static uint16_t ip_id;

static K_SEM_DEFINE(wake, 0, 1);
static K_THREAD_STACK_DEFINE(stack, STACK);
static struct k_thread thread;
static bool thread_started;
static bool thread_aborted;

/* the producer's */
static struct ws_pack pack;
static bool pack_init;
static bool run_ready;
static uint32_t cur_gen, last_run_gen, prod_seq;
static bool have_last_run;
static uint64_t run_offset;

struct stats {
	uint32_t node_drops, node_stale, desc_waits, short_sends, ctl_full, ctxs, frames;
};
static struct stats st;

static inline uint8_t *seg_of(uint16_t id)
{
	return &slot_buf[id][TCP_OFF];
}

/* ---- the peers' MACs, learned from the frames the MAC receives ---- */

struct peer {
	uint8_t ip[16];
	uint8_t mac[6];
	bool v6;
	bool valid;
};
static struct peer peers[NPEERS];
static unsigned int peer_next;
static struct k_spinlock peer_lock;

static void peer_learn(const uint8_t *ip, bool v6, const uint8_t *mac)
{
	const size_t n = v6 ? 16U : 4U;
	k_spinlock_key_t key = k_spin_lock(&peer_lock);
	struct peer *p = NULL;

	for (unsigned int i = 0; i < NPEERS; i++) {
		if (peers[i].valid && peers[i].v6 == v6 && memcmp(peers[i].ip, ip, n) == 0) {
			p = &peers[i];
			break;
		}
	}
	if (p == NULL) {
		p = &peers[peer_next];
		peer_next = (peer_next + 1U) % NPEERS;
		memset(p->ip, 0, sizeof(p->ip));
		memcpy(p->ip, ip, n);
		p->v6 = v6;
		p->valid = true;
	}
	memcpy(p->mac, mac, 6);
	k_spin_unlock(&peer_lock, key);
}

static bool peer_find(const uint8_t *ip, bool v6, uint8_t *mac)
{
	const size_t n = v6 ? 16U : 4U;
	k_spinlock_key_t key = k_spin_lock(&peer_lock);
	bool found = false;

	for (unsigned int i = 0; i < NPEERS; i++) {
		if (peers[i].valid && peers[i].v6 == v6 && memcmp(peers[i].ip, ip, n) == 0) {
			memcpy(mac, peers[i].mac, 6);
			found = true;
			break;
		}
	}
	k_spin_unlock(&peer_lock, key);
	return found;
}

/* the frames to port 80 (the page and the stream): the source MAC of the peer or of the router in front of it. Never claims. */
static bool rx_hook(const struct device *dev, const struct dwmac_rx_frame *f, void *user)
{
	const uint8_t *d = f->data;
	const uint8_t *ip, *tcp;
	uint16_t type;

	ARG_UNUSED(dev);
	ARG_UNUSED(user);
	if (f->len < TF_HDR4_LEN) {
		return false;
	}
	type = (uint16_t)((d[12] << 8) | d[13]);
	ip = d + TF_ETH_LEN;
	if (type == 0x0800U) {
		const unsigned int ihl = (ip[0] & 0xfU) * 4U;

		if ((ip[0] >> 4) != 4U || ip[9] != 6U || f->len < TF_ETH_LEN + ihl + TF_TCP_LEN) {
			return false;
		}
		tcp = ip + ihl;
		if (((tcp[2] << 8) | tcp[3]) == 80) {
			peer_learn(ip + 12, false, d + 6);
		}
	} else if (type == 0x86ddU && f->len >= TF_HDR6_LEN) {
		if (ip[6] != 6U) {
			return false;
		}
		tcp = ip + TF_IP6_LEN;
		if (((tcp[2] << 8) | tcp[3]) == 80) {
			peer_learn(ip + 8, true, d + 6);
		}
	}
	return false;
}

static int ring_init(void)
{
	struct net_if *iface = net_if_get_default();

	if (iface == NULL) {
		return 0;
	}
	eth = net_if_get_device(iface);
	if (dwmac_rx_hook_set(eth, rx_hook, NULL, NULL) != 0) {
		LOG_WRN("rx hook not set: no ring sender");
		eth = NULL;
	}
	return 0;
}

SYS_INIT(ring_init, APPLICATION, 91);

/* ---- the headers' pool ---- */

static void hdr_put(uint8_t id)
{
	hdr_free[hdr_n++] = id;
}

/* ---- the control slots ---- */

/* The bytes `d` of the stream, whole, for the control path. Under the caller's care of the order. */
static int ctl_put(const void *a, size_t alen, const void *b, size_t blen)
{
	const size_t total = alen + blen;
	k_spinlock_key_t key;
	uint8_t *seg;
	int id;

	if (total == 0U) {
		return 0;
	}
	if (total > SEG_BYTES) {
		return -EMSGSIZE;
	}
	key = k_spin_lock(&lock);
	id = rs_ctl_take(&pool);
	if (id < 0) {
		ctl_blocked = true;
		st.ctl_full++;
	}
	k_spin_unlock(&lock, key);
	if (id < 0) {
		return -EAGAIN;
	}
	seg = seg_of((uint16_t)id);
	memcpy(seg, a, alen);
	if (blen != 0U) {
		memcpy(seg + alen, b, blen);
	}
	sys_cache_data_flush_range(seg, total);
	key = k_spin_lock(&lock);
	rs_ctl_ready(&pool, (uint16_t)id, (uint16_t)total, cs_sum(seg, total));
	k_spin_unlock(&lock, key);
	k_sem_give(&wake);
	return (int)total;
}

/* ---- the stack's hook ---- */

static void ops_ack(void *user, const struct net_tcp_ext_ack *a)
{
	struct rt_ack ra;
	k_spinlock_key_t key;

	ARG_UNUSED(user);
	ra.seq = a->seq;
	ra.ack = a->ack;
	ra.win = a->win;
	ra.len = a->len;
	ra.flags = a->flags & (RT_FIN | RT_SYN | RT_RST); /* the same bits as the TCP header */
	ra.nsack = a->nsack;
	memcpy(ra.sack, a->sack, sizeof(ra.sack));
	key = k_spin_lock(&lock);
	if (rt_ready && !detached) {
		(void)rt_ack_in(&rt, &ra, k_uptime_get_32());
		atomic_set(&ext.snd_una, (atomic_val_t)rt.una);
	} else if (!rt_ready) {
		/* between the attach and rt_init: the latest one is applied when rt is ready */
		pend_ack = ra;
		pend_valid = true;
	}
	k_spin_unlock(&lock, key);
	k_sem_give(&wake);
}

static void ops_detaching(void *user)
{
	k_spinlock_key_t key = k_spin_lock(&lock);

	ARG_UNUSED(user);
	detached = true;
	k_spin_unlock(&lock, key);
	k_sem_give(&wake);
}

static int ops_queue(void *user, const void *data, size_t len, const struct net_msghdr *msg)
{
	size_t total = len;

	ARG_UNUSED(user);
	if (msg != NULL) {
		total = 0U;
		for (size_t i = 0; i < msg->msg_iovlen; i++) {
			total += msg->msg_iov[i].iov_len;
		}
		/* the WebSocket library sends a header and a payload in one call: both in one slot */
		if (msg->msg_iovlen == 2U) {
			return ctl_put(msg->msg_iov[0].iov_base, msg->msg_iov[0].iov_len, msg->msg_iov[1].iov_base,
				       msg->msg_iov[1].iov_len);
		}
		if (msg->msg_iovlen == 1U) {
			return ctl_put(msg->msg_iov[0].iov_base, msg->msg_iov[0].iov_len, NULL, 0);
		}
		return -EINVAL;
	}
	return ctl_put(data, total, NULL, 0);
}

static void ops_closed(void *user, int status)
{
	ARG_UNUSED(user);
	ARG_UNUSED(status);
	atomic_set(&closed, 1);
	k_sem_give(&wake);
}

static const struct net_tcp_ext_ops ops = {
	.ack = ops_ack,
	.detaching = ops_detaching,
	.queue = ops_queue,
	.closed = ops_closed,
};

/* ---- the sender thread ---- */

static void tx_done(void *arg)
{
	const uint32_t v = (uint32_t)(uintptr_t)arg;
	const uint16_t slot = (uint16_t)(v & 0xffffU);
	const uint8_t hid = (uint8_t)(v >> 16);
	k_spinlock_key_t key = k_spin_lock(&lock);
	const bool blocked = ctl_blocked;

	if (slot != NO_SLOT) {
		rs_tx_done(&pool, slot);
	}
	hdr_put(hid);
	k_spin_unlock(&lock, key);
	atomic_dec(&outstanding);
	if (blocked || atomic_get(&drain) != 0) {
		k_sem_give(&wake);
	}
}

/* one frame of the batch: the header stamped, the descriptor of the MAC filled in */
static void build_frame(struct dwmac_tx_frame *fr, const struct rt_tx *tx, uint8_t hid)
{
	uint8_t *h = hdr_buf[hid];
	uint16_t slot = NO_SLOT;
	uint64_t sum = 0U;
	uint16_t paylen = 0U;
	uint8_t flags = TF_ACK;
	uint32_t win = (uint32_t)atomic_get(&ext.rcv_wnd);

	if (tx->kind == RT_TX_NEW || tx->kind == RT_TX_RETX) {
		struct rs_slot *s = &slot_meta[tx->slot];

		slot = tx->slot;
		paylen = tx->len;
		if (tx->kind == RT_TX_NEW && tx->loss && s->kind == RS_DATA) {
			/* this core never read the slot's last line since its producer wrote it, but be sure */
			const uintptr_t end = (uintptr_t)seg_of(slot) + paylen;
			const uintptr_t first = ROUND_DOWN(end - 1U, 64U) - 64U;

			sys_cache_data_invd_range((void *)first, ROUND_UP(end, 64U) - first);
			(void)tf_mark_loss(seg_of(slot), paylen, &s->sum);
		}
		sum = s->sum;
		flags |= TF_PSH;
	}
	(void)tf_stamp(&tmpl, h, tx->seq, (uint32_t)atomic_get(&ext.rcv_nxt), (uint16_t)MIN(win, 65535U), flags, paylen,
		       sum, ip_id++);
	fr->b1 = h;
	fr->l1 = tmpl.len;
	fr->b2 = slot == NO_SLOT ? NULL : seg_of(slot);
	fr->l2 = paylen;
	fr->done = tx_done;
	fr->arg = (void *)(uintptr_t)(((uint32_t)hid << 16) | slot);
	fr->stamp = NULL;
}

/* A context packet or nothing, ordered behind the control path's replies (stream.c control()). */
static void context_tick(struct radio_state *rs, bool *ctx_valid, uint8_t *epoch, int64_t *last_ctx, uint8_t *count)
{
	static uint32_t words[STREAM_CTX_WORDS];
	static uint8_t frame[4 + STREAM_CTX_WORDS * 4U];
	size_t hl;
	const int64_t now = k_uptime_get();
	bool changed;
	int n;

	changed = !*ctx_valid || (uint8_t)rs->gen != *epoch;
	if (!(changed || atomic_get(&stream_ctx_req) != 0 || now - *last_ctx >= STREAM_CTX_PERIOD_MS)) {
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&lock);
	const bool room = pool.free_n[RS_CTL] != 0U;

	k_spin_unlock(&lock, key);
	if (!room) {
		return;
	}
	n = stream_context(rs, changed, count, words, STREAM_CTX_WORDS);
	if (n < 0) {
		return;
	}
	/* RFC 6455: the shortest length encoding */
	frame[0] = 0x82U;
	if (n * 4 < 126) {
		frame[1] = (uint8_t)(n * 4);
		hl = 2U;
	} else {
		frame[1] = 126U;
		frame[2] = (uint8_t)((n * 4) >> 8);
		frame[3] = (uint8_t)(n * 4);
		hl = 4U;
	}
	memcpy(frame + hl, words, (size_t)n * 4U);
	if (ctl_put(frame, hl + (size_t)n * 4U, NULL, 0) < 0) {
		return;
	}
	(void)atomic_set(&stream_ctx_req, 0);
	*ctx_valid = true;
	*epoch = (uint8_t)rs->gen;
	*last_ctx = now;
	st.ctxs++;
}

static void ring_entry(void *p1, void *p2, void *p3)
{
	static struct dwmac_tx_frame fr[BATCH];
	unsigned int nfr = 0U;
	struct radio_state rs;
	uint8_t count = 0U, epoch = 0U;
	bool ctx_valid = false;
	int64_t last_ctx = 0;

	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	while (atomic_get(&stop) == 0 && atomic_get(&closed) == 0) {
		bool draining = atomic_get(&drain) != 0;
		bool did = false;
		k_spinlock_key_t key;
		uint32_t wait;
		bool dt;

		if (draining && k_uptime_get() >= drain_until) {
			break;
		}
		/*
		 * The settings and the context under the lock that the control path's replies take. Never waited for: control()
		 * holds it across a reply whose send may block on this thread (the control slots are freed here). Busy means a
		 * change and its ack are under way: the generation of the pool and the context wait for the next round, the data
		 * of the old generation goes on, so no data of new settings overtakes the ack.
		 */
		if (k_mutex_lock(&stream_tx_lock, K_NO_WAIT) == 0) {
			radio_get(&rs);
			key = k_spin_lock(&lock);
			/* checked again under the lock: ring_detach() sets drain before it changes the generation */
			draining = atomic_get(&drain) != 0;
			if (!draining && pool.gen != rs.gen) {
				rs_set_gen(&pool, rs.gen);
			}
			k_spin_unlock(&lock, key);
			if (!draining) {
				context_tick(&rs, &ctx_valid, &epoch, &last_ctx, &count);
			}
			k_mutex_unlock(&stream_tx_lock);
		}

		/* the frames the MAC had no descriptor for */
		if (nfr != 0U) {
			key = k_spin_lock(&lock);
			const bool gone = detached;

			k_spin_unlock(&lock, key);
			if (gone) {
				/* the stack has the transmit side back: these never go out; release them as a sent frame is */
				atomic_add(&outstanding, (atomic_val_t)nfr);
				for (unsigned int i = 0; i < nfr; i++) {
					tx_done(fr[i].arg);
				}
				nfr = 0U;
			}
		}
		if (nfr != 0U) {
			atomic_add(&outstanding, (atomic_val_t)nfr);
			const int n = dwmac_send_frames(eth, fr, nfr);

			if (n < (int)nfr) {
				atomic_sub(&outstanding, (atomic_val_t)(nfr - (unsigned int)n));
				memmove(fr, fr + n, (nfr - (unsigned int)n) * sizeof(fr[0]));
				st.short_sends++;
			}
			nfr -= (unsigned int)n;
			did = n > 0;
			st.frames += (unsigned int)n;
		}

		/* new frames, while the MAC has descriptors and we have headers */
		while (nfr == 0U) {
			unsigned int burst = 0U;

			for (; burst < BATCH; burst++) {
				const uint32_t now = k_uptime_get_32();
				struct rt_tx tx;
				uint8_t hid;

				if (dwmac_tx_free(eth) <= burst) {
					st.desc_waits++;
					break;
				}
				key = k_spin_lock(&lock);
				if (hdr_n == 0U || detached) {
					k_spin_unlock(&lock, key);
					break;
				}
				rt_set_rcv(&rt, (uint32_t)atomic_get(&ext.rcv_nxt), (uint16_t)atomic_get(&ext.rcv_wnd));
				rt_poll(&rt, now, &tx);
				/* published before the frame can reach the MAC */
				atomic_set(&ext.snd_nxt, (atomic_val_t)rt.nxt);
				hid = tx.kind == RT_TX_NONE || tx.kind == RT_TX_ABORT ? 0U : hdr_free[--hdr_n];
				k_spin_unlock(&lock, key);
				if (tx.kind == RT_TX_NONE) {
					break;
				}
				if (tx.kind == RT_TX_ABORT) {
					LOG_WRN("peer gone: abort");
					thread_aborted = true;
					(void)net_tcp_ext_abort(conn, -ETIMEDOUT);
					atomic_set(&stop, 1);
					break;
				}
				build_frame(&fr[nfr], &tx, hid);
				nfr++;
			}
			if (nfr == 0U) {
				break;
			}
			atomic_add(&outstanding, (atomic_val_t)nfr);
			const int n = dwmac_send_frames(eth, fr, nfr);

			if (n < (int)nfr) {
				atomic_sub(&outstanding, (atomic_val_t)(nfr - (unsigned int)n));
				memmove(fr, fr + n, (nfr - (unsigned int)n) * sizeof(fr[0]));
				st.short_sends++;
			}
			nfr -= (unsigned int)n;
			st.frames += (unsigned int)n;
			did = did || n > 0;
			if (nfr != 0U) {
				break;
			}
		}

		/* room in the control slots again: the blocked send may go on (without our lock, the stack's comes first) */
		key = k_spin_lock(&lock);
		dt = ctl_blocked && pool.free_n[RS_CTL] != 0U;
		if (dt) {
			ctl_blocked = false;
		}
		/* drained: nothing unacknowledged and no control bytes waiting */
		const bool idle = rt.cnt == 0U && pool.ctl_n == 0U && nfr == 0U && atomic_get(&outstanding) == 0;
		wait = rt_wait_ms(&rt, k_uptime_get_32());
		k_spin_unlock(&lock, key);
		if (dt) {
			net_tcp_ext_tx_ready(conn);
		}
		if (draining && idle) {
			break;
		}
		if (!did) {
			/* at least 1 ms: wait is 0 while something is due that this round could not send (no descriptor or header) */
			const uint32_t ms = nfr != 0U ? 1U : MIN(wait, POLL_MS);

			(void)k_sem_take(&wake, K_MSEC(MAX(ms, 1U)));
		}
	}
}

/* ---- attach and detach ---- */

bool ring_active(void)
{
	return atomic_get(&is_active) != 0;
}

void ring_kick(void)
{
	k_sem_give(&wake);
}

static struct net_context *context_of(int ws_sock)
{
	struct websocket_context *w = zvfs_get_fd_obj(ws_sock, NULL, 0);

	if (w == NULL || w->real_sock < 0) {
		return NULL;
	}
	return zvfs_get_fd_obj(w->real_sock, NULL, 0);
}

int ring_attach(int ws_sock)
{
	struct net_tcp_ext_info info;
	uint8_t peer_mac[6];
	const uint8_t *src_ip, *dst_ip;
	uint16_t sport, dport;
	struct net_linkaddr *lladdr;
	bool v6;
	int ret = -EBUSY;

	if (eth == NULL) {
		return -ENODEV;
	}
	if (atomic_get(&is_active) != 0) {
		return -EBUSY;
	}
	/* the previous connection's frames: the MAC is done with them before the slots are reset */
	for (int i = 0; i < 100 && atomic_get(&outstanding) != 0; i++) {
		k_msleep(5);
	}
	if (atomic_get(&outstanding) != 0) {
		return -EBUSY;
	}
	conn = context_of(ws_sock);
	if (conn == NULL) {
		return -ENOENT;
	}
	rs_init(&pool, slot_meta, NSLOT, NCTL);
	rs_set_gen(&pool, radio_gen());
	hdr_n = 0U;
	for (unsigned int i = 0; i < NHDR; i++) {
		hdr_put((uint8_t)i);
	}
	rt_ready = false;
	pend_valid = false;
	detached = false;
	ctl_blocked = false;
	atomic_clear(&closed);
	atomic_clear(&stop);
	atomic_clear(&drain);
	prod_seq = 0U;
	run_ready = false;
	pack_init = false;
	have_last_run = false;
	thread_aborted = false;
	memset(&ext, 0, sizeof(ext));
	ext.ops = &ops;

	/* the 101 response may be unacknowledged still: -EBUSY for a moment */
	for (int i = 0; i < 100; i++) {
		ret = net_tcp_ext_attach(conn, &ext, &info);
		if (ret != -EBUSY) {
			break;
		}
		k_msleep(10);
	}
	if (ret != 0) {
		LOG_INF("no ring sender: attach %d", ret);
		return ret;
	}
	v6 = info.remote.ss_family == NET_AF_INET6;
	if (v6) {
		const struct net_sockaddr_in6 *l = (const struct net_sockaddr_in6 *)&info.local;
		const struct net_sockaddr_in6 *r = (const struct net_sockaddr_in6 *)&info.remote;

		src_ip = l->sin6_addr.s6_addr;
		dst_ip = r->sin6_addr.s6_addr;
		sport = net_ntohs(l->sin6_port);
		dport = net_ntohs(r->sin6_port);
	} else {
		const struct net_sockaddr_in *l = (const struct net_sockaddr_in *)&info.local;
		const struct net_sockaddr_in *r = (const struct net_sockaddr_in *)&info.remote;

		src_ip = l->sin_addr.s4_addr;
		dst_ip = r->sin_addr.s4_addr;
		sport = net_ntohs(l->sin_port);
		dport = net_ntohs(r->sin_port);
	}
	lladdr = net_if_get_link_addr(info.iface);
	if (info.mss < MSS_MIN || lladdr == NULL || lladdr->len != 6U || !peer_find(dst_ip, v6, peer_mac) ||
	    net_if_get_device(info.iface) != eth) {
		LOG_INF("no ring sender: mss %u, peer mac %s", info.mss, lladdr == NULL ? "?" : "unknown");
		/* nothing was sent: hand the connection back as it was */
		(void)net_tcp_ext_detach(conn, info.peer_win);
		return -ENOTSUP;
	}
	tf_tmpl_init(&tmpl, peer_mac, lladdr->addr, v6, src_ip, dst_ip, sport, dport);
	ip_id = (uint16_t)(k_cycle_get_32() & 0xffffU);
	memset(&st, 0, sizeof(st));
	{
		k_spinlock_key_t key = k_spin_lock(&lock);

		rt_init(&rt, &rs_rt_ops, &pool, (uint32_t)atomic_get(&ext.snd_nxt), info.peer_win,
			(uint32_t)atomic_get(&ext.rcv_nxt), info.sack_perm, k_uptime_get_32());
		rt_ready = true;
		rt_inited = true;
		if (pend_valid) {
			pend_valid = false;
			if (!detached) {
				(void)rt_ack_in(&rt, &pend_ack, k_uptime_get_32());
				atomic_set(&ext.snd_una, (atomic_val_t)rt.una);
			}
		}
		k_spin_unlock(&lock, key);
	}
	atomic_set(&is_active, 1);
	thread_started = true;
	k_thread_create(&thread, stack, K_THREAD_STACK_SIZEOF(stack), ring_entry, NULL, NULL, NULL, K_PRIO_PREEMPT(PRIO), 0,
			K_FOREVER);
	k_thread_name_set(&thread, "ws_ring");
	(void)k_thread_cpu_pin(&thread, 0);
	k_thread_start(&thread);
	LOG_INF("ring sender: mss %u, peer window %u, sack %d, %s", info.mss, info.peer_win, info.sack_perm, v6 ? "IPv6" : "IPv4");
	return 0;
}

static void print_stats(void)
{
	LOG_INF("ring: frames %u new %u retx %u (fast %u sack %u rto %u partial %u) probe %u acks %u dup %u old %u high %u "
		"rtos %u | slots stale %u dropped_oldest %u losses %u | node drops %u stale %u | desc waits %u short %u ctl full %u ctx %u",
		st.frames, rt.st.tx_new, rt.st.tx_retx, rt.st.retx_fast, rt.st.retx_sack, rt.st.retx_rto, rt.st.retx_partial,
		rt.st.tx_probe, rt.st.acks, rt.st.dupacks, rt.st.old_acks, rt.st.high_acks, rt.st.rtos, pool.stale,
		pool.dropped_oldest, pool.losses, st.node_drops, st.node_stale, st.desc_waits, st.short_sends, st.ctl_full,
		st.ctxs);
}

void ring_detach(void)
{
	bool by_stack;

	if (atomic_get(&is_active) == 0 || !thread_started) {
		return;
	}
	/* what was queued (the close reply) goes out and is acknowledged, unsent samples are dropped */
	{
		k_spinlock_key_t key;

		drain_until = k_uptime_get() + DRAIN_MS;
		atomic_set(&drain, 1); /* before the generation: the thread rechecks it under the lock */
		key = k_spin_lock(&lock);
		rs_set_gen(&pool, 0xdeadbeefU);
		k_spin_unlock(&lock, key);
	}
	k_sem_give(&wake);
	if (k_thread_join(&thread, K_MSEC(DRAIN_MS + 2000U)) != 0) {
		atomic_set(&stop, 1);
		k_sem_give(&wake);
		(void)k_thread_join(&thread, K_FOREVER);
	}
	thread_started = false;
	by_stack = atomic_get(&closed) != 0 || thread_aborted;
	{
		k_spinlock_key_t key = k_spin_lock(&lock);

		by_stack = by_stack || detached;
		k_spin_unlock(&lock, key);
	}
	if (!by_stack) {
		/* una == nxt: the stack goes on at snd_nxt (the FIN of the close); else the peer is not keeping up: reset */
		if (net_tcp_ext_detach(conn, (uint16_t)MIN(rt.wnd, 65535U)) != 0) {
			(void)net_tcp_ext_abort(conn, -ECONNABORTED);
		}
	}
	/* no more ops after the detach: a late ack finds rt_ready false */
	{
		k_spinlock_key_t key = k_spin_lock(&lock);

		rt_ready = false;
		k_spin_unlock(&lock, key);
	}
	print_stats();
	atomic_set(&is_active, 0);
}

/* ---- the producer ---- */

void ring_run_start(const struct radio_state *state, uint64_t boot_index, uint64_t ring_index)
{
	if (!pack_init) {
		ws_pack_init(&pack, 1U);
		pack_init = true;
	}
	run_offset = boot_index - ring_index;
	ws_pack_run(&pack, state->rate_hz, boot_index, have_last_run && last_run_gen == state->gen);
	last_run_gen = state->gen;
	have_last_run = true;
	cur_gen = state->gen;
	run_ready = true;
}

void ring_run_end(void)
{
	run_ready = false;
}

void ring_node(const uint8_t *payload, uint64_t index, bool (*valid)(void *arg), void *arg)
{
	static const uint8_t wsh[4] = {0x82U, 0x7eU, PKT_BYTES >> 8, PKT_BYTES & 0xffU};
	const uint64_t step = PKT_SAMPLE / vrt_bytes_per_sample(pack.rate);
	uint16_t id[PER_NODE];
	uint64_t sum[PER_NODE];
	struct ws_pack save;
	k_spinlock_key_t key;
	unsigned int k;

	if (!run_ready) {
		return;
	}
	key = k_spin_lock(&lock);
	if (pool.free_n[RS_DATA] < PER_NODE) {
		/* the link is slower than the radio: the node is dropped before it is packed (the next packet carries the loss bit) */
		k_spin_unlock(&lock, key);
		st.node_drops++;
		ws_pack_loss(&pack);
		return;
	}
	for (k = 0; k < PER_NODE; k++) {
		id[k] = (uint16_t)rs_take(&pool);
	}
	k_spin_unlock(&lock, key);

	save = pack;
	for (k = 0; k < PER_NODE; k++) {
		uint8_t *seg = seg_of(id[k]);
		size_t len = sizeof(wsh);
		uint64_t psum = 0U;

		memcpy(seg, wsh, sizeof(wsh));
		if (ws_pack_add_sum(&pack, seg, &len, payload + k * PKT_SAMPLE, PKT_SAMPLE, index + run_offset + k * step,
				    &psum) != 0) {
			pack = save;
			ws_pack_loss(&pack);
			key = k_spin_lock(&lock);
			for (unsigned int j = 0; j < PER_NODE; j++) {
				rs_put_back(&pool, id[j]);
			}
			k_spin_unlock(&lock, key);
			return;
		}
		sum[k] = psum + 0x827eU + PKT_BYTES; /* the header's words 0x827e and the length */
		sys_cache_data_flush_range(seg, SEG_BYTES);
	}
	/* copy first, ask after: a consumer held off long enough has copied what the DMA wrote */
	if (!valid(arg)) {
		st.node_stale++;
		pack = save;
		ws_pack_loss(&pack);
		key = k_spin_lock(&lock);
		for (k = 0; k < PER_NODE; k++) {
			rs_put_back(&pool, id[k]);
		}
		k_spin_unlock(&lock, key);
		return;
	}
	key = k_spin_lock(&lock);
	for (k = 0; k < PER_NODE; k++) {
		rs_ready(&pool, id[k], SEG_BYTES, sum[k], cur_gen, ++prod_seq);
	}
	k_spin_unlock(&lock, key);
	k_sem_give(&wake);
}

/* ---- shell ---- */

static int cmd_ring(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	if (!rt_inited) {
		shell_print(sh, "ring not attached");
		return 0;
	}
	shell_print(sh, "ring %s, free slots %u, inflight %u B, headers free %u, MAC frames %d", ring_active() ? "on" : "off",
		    rs_free_count(&pool), (unsigned int)rt_inflight_bytes(&rt), hdr_n, (int)atomic_get(&outstanding));
	if (ring_active()) {
		print_stats();
	}
	return 0;
}

SHELL_CMD_REGISTER(ring, NULL, "ring sender counters", cmd_ring);
