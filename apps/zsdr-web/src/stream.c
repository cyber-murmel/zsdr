/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * From the ring to the WebSocket. The sink (radio thread) packs the nodes into a pool of message buffers, four VRT
 * packets each (pack.c); the sender thread writes the ready ones to the client, ahead of them a context packet when the
 * settings changed and once a second; the connection thread reads the client's control messages. One client at a time.
 *
 * The buffers are PSRAM (plain static arrays: NBUF messages of 16 KB), the queues of their indices internal. Messages
 * of an older generation of the settings are dropped, not sent. When no buffer is free the node is dropped unpacked and
 * the next packet carries the loss bit.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/websocket.h>
#include <zephyr/sys/fdtable.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#include <zsdr/zsdr_diag16.h>
#include <zsdr/zsdr_place.h>
#include <zsdr/zsdr_rx.h>

#include "ctl.h"
#include "pack.h"
#include "radio.h"
#include "ring.h"
#include "slot.h"
#include "stream.h"
#include "vrt_cmd.h"
#include "ws_psram.h"
#include "websocket_internal.h"

LOG_MODULE_REGISTER(stream, LOG_LEVEL_INF);

#define NBUF          24U
#define STREAM_ID     1U
#define CTX_WORDS     STREAM_CTX_WORDS
#define CTX_PERIOD_MS STREAM_CTX_PERIOD_MS
#define SEND_MS       5000
#define POLL_MS       20
#define RECV_MS       200
#define CLOSE_SEND_MS 200 /* a close frame to a peer that may be gone: do not hold up the next client */
#define CLOSE_RETRY_MS 5 /* a close frame that found no room is tried again after this long */
#define CLOSE_REPLACED 4001 /* WebSocket close code (application range): replaced by a newer client */
#define CTL_MAX       192U /* the longest control message is far shorter; the size is bound by the RAM budget (_end) */
/* the connection being served, the one being replaced and the one that replaces it all hold a websocket context */
BUILD_ASSERT(CONFIG_WEBSOCKET_MAX_CONTEXTS >= 3, "newest client wins needs a websocket context per overlapping client");
#define SEND_STACK    1920
#define CONN_STACK    1792
#define PEER_BYTES    48
/*
 * The client's teardown at a stop, one step after the other, each bounded. The receive poll (RECV_MS) comes first;
 * the control reply in progress then:
 *  - with the sender thread, the sends are non-blocking (make_sends_bounded): a reply waits for the sender's send
 *    (SEND_MS) and then makes its own (SEND_MS), then the sender thread ends (SENDER_JOIN_MS);
 *  - with the ring, the socket stays blocking and the stack holds a send for up to CONFIG_NET_SOCKET_MAX_SEND_WAIT
 *    (10 s) when the ring's control slots are full, then the library polls for SEND_MS; the ring's detach follows
 *    (RING_DETACH_MAX_MS, ring.h).
 * Then the wait for the run (RUN_WAIT_MS), the close frame (CLOSE_SEND_MS) and a margin.
 */
#define RUN_WAIT_MS     2000
#define SENDER_JOIN_MS  (SEND_MS + 2000)
#define PLAIN_TEARDOWN_MS (2 * SEND_MS + SENDER_JOIN_MS)
#ifdef CONFIG_ZSDR_WEB_RING
#define RING_TEARDOWN_MS (CONFIG_NET_SOCKET_MAX_SEND_WAIT + SEND_MS + RING_DETACH_MAX_MS)
#else
#define RING_TEARDOWN_MS 0
#endif
#define STOP_JOIN_MS  (RECV_MS + MAX(PLAIN_TEARDOWN_MS, RING_TEARDOWN_MS) + RUN_WAIT_MS + CLOSE_SEND_MS + 1000)

BUILD_ASSERT(ZSDR_DIAG16_PAYLOAD == WS_PKT_PAYLOAD, "a node is a packet");

WS_PSRAM_BUF(uint8_t, bufs, [NBUF][WS_MSG_BYTES], 4);

struct meta {
	size_t len;
	uint32_t gen;
	/* the order of the messages: a gap tells the sender that the ones between were dropped */
	uint32_t seq;
};
static struct meta meta[NBUF];
K_MSGQ_DEFINE(free_q, 1, NBUF, 1);
K_MSGQ_DEFINE(ready_q, 1, NBUF, 1);

/* the sink's (radio thread) */
static struct ws_pack pack;
static bool pack_ready;
static int cur = -1;
static size_t cur_len;
static uint32_t cur_gen;
static uint32_t last_run_gen;
static bool have_last_run;
static atomic_t in_run;
static uint32_t drops;
static uint32_t stale;
static uint32_t flush_seq;
/* boot-relative sample index minus the ring's: both the run start and the nodes use the boot-relative space */
static uint64_t run_offset;
static uint32_t slow, slow_max;

static struct slot slot;
static bool conn_started;
static atomic_t stop_req;
/* set by stream_stop(): no new client, the live one is closed, the threads end */
static atomic_t quit;
static char peer_text[PEER_BYTES];
atomic_t stream_ctx_req;
static int sock = -1;
K_MUTEX_DEFINE(stream_tx_lock);

static K_THREAD_STACK_DEFINE(send_stack, SEND_STACK);
static struct k_thread send_thread;
static bool send_started;  /* send_thread was created and not yet joined */
static bool teardown_hung; /* a client's teardown did not end: the slot takes no more clients */
static K_THREAD_STACK_DEFINE(conn_stack, CONN_STACK);
static struct k_thread conn_thread;
static uint8_t ws_recv_buf[CTL_MAX];

static bool take(void)
{
	uint8_t idx;

	if (k_msgq_get(&free_q, &idx, K_NO_WAIT) != 0) {
		/*
		 * No free buffer: the link is slower than the radio. The node is dropped before it is packed or
		 * copied (the next packet carries the loss bit). Overwriting the oldest queued message instead
		 * looked fresher, but it made the sink pack and copy every node of the overload, and that CPU
		 * and PSRAM traffic, on top of the queue churn, slowed the sender so that the
		 * link delivered less than at a lower request (2.5 MS/s asked: 1.2 delivered, 2.0 asked: 1.9;
		 * dropping the surplus unpacked: 1.8 at both). What waits in the queue is at most NBUF
		 * messages old, the same with either policy.
		 */
		return false;
	}
	cur = idx;
	cur_len = 0U;
	return true;
}

static void flush(void)
{
	uint8_t idx = (uint8_t)cur;

	if (cur < 0) {
		return;
	}
	cur = -1;
	if (cur_len == 0U) {
		(void)k_msgq_put(&free_q, &idx, K_NO_WAIT);
		return;
	}
	meta[idx].len = cur_len;
	meta[idx].gen = cur_gen;
	meta[idx].seq = ++flush_seq;
	(void)k_msgq_put(&ready_q, &idx, K_NO_WAIT);
}

void stream_run_start(const struct radio_state *state, uint64_t boot_index, uint64_t ring_index)
{
	if (!slot_is_busy(&slot)) {
		return;
	}
	if (ring_active()) {
		ring_run_start(state, boot_index, ring_index);
		atomic_set(&in_run, 1);
		return;
	}
	if (!pack_ready) {
		ws_pack_init(&pack, STREAM_ID);
		pack_ready = true;
	}
	flush();
	/* the same settings again (the ring restarted): samples went missing */
	run_offset = boot_index - ring_index;
	ws_pack_run(&pack, state->rate_sps, boot_index, have_last_run && last_run_gen == state->gen);
	last_run_gen = state->gen;
	have_last_run = true;
	cur_gen = state->gen;
	atomic_set(&in_run, 1);
}

void stream_node(const uint8_t *payload, uint64_t index, bool (*valid)(void *arg), void *arg)
{
	struct ws_pack save;
	size_t save_len;
	int ret;

	if (!slot_is_busy(&slot) || atomic_get(&in_run) == 0) {
		return;
	}
	if (ring_active()) {
		ring_node(payload, index, valid, arg);
		return;
	}
	for (;;) {
		if (cur < 0 && !take()) {
			drops++;
			ws_pack_loss(&pack);
			return;
		}
		save = pack;
		save_len = cur_len;
		ret = ws_pack_add(&pack, bufs[cur], &cur_len, payload, ZSDR_DIAG16_PAYLOAD,
				  index + run_offset);
		if (ret == -ENOSPC) {
			flush();
			continue;
		}
		break;
	}
	if (ret != 0) {
		ws_pack_loss(&pack);
		return;
	}
	/* copy first, ask after: a consumer held off long enough has copied what the DMA wrote */
	if (!valid(arg)) {
		stale++;
		pack = save;
		cur_len = save_len;
		ws_pack_loss(&pack);
		return;
	}
	if (cur_len + WS_PKT_BYTES > WS_MSG_BYTES) {
		flush();
	}
}

void stream_run_end(void)
{
	if (ring_active()) {
		ring_run_end();
	}
	flush();
	atomic_set(&in_run, 0);
}

static int send_msg(const void *data, size_t len, enum websocket_opcode opcode)
{
	int ret;

	k_mutex_lock(&stream_tx_lock, K_FOREVER);
	ret = websocket_send_msg(sock, data, len, opcode, false, true, SEND_MS);
	k_mutex_unlock(&stream_tx_lock);
	return ret;
}

static void recycle(uint8_t idx)
{
	(void)k_msgq_put(&free_q, &idx, K_NO_WAIT);
}

int stream_context(const struct radio_state *state, bool changed, uint8_t *count, uint32_t *words, size_t nwords)
{
	struct vrt_clock clk;
	int word_count;

	vrt_clock_seek(&clk, state->rate_sps, radio_boot_index(state->rate_sps));
	word_count = vrt_cmd_context(words, nwords, STREAM_ID, state->rate_sps, state->freq_hz, state->gain,
				     (uint8_t)state->gen, clk.sec, vrt_clock_ps(&clk), changed, *count & 0xfU);
	if (word_count < 0) {
		LOG_ERR("context: %d", word_count);
		return word_count;
	}
	*count = (*count + 1U) & 0xfU;
	return word_count;
}

static int send_context(const struct radio_state *state, bool changed, uint8_t *count)
{
	static uint32_t words[CTX_WORDS];
	int word_count = stream_context(state, changed, count, words, CTX_WORDS);

	if (word_count < 0) {
		return word_count;
	}
	return send_msg(words, (size_t)word_count * 4U, WEBSOCKET_OPCODE_DATA_BINARY);
}

/* what the sender thread remembers between two rounds */
struct sender_state {
	uint8_t count;       /* the context packet counter */
	uint8_t last_epoch;  /* the settings generation of the last context */
	bool ctx_valid;      /* a context went out on this connection */
	int64_t last_ctx_ms; /* uptime of the last context */
	uint32_t last_seq;   /* the sequence number of the last message handled */
	bool have_seq;       /* last_seq is set */
};

/* the caller holds stream_tx_lock: the context goes out when the settings changed, was asked for or is a period old */
static ALWAYS_INLINE int send_context_if_due(struct sender_state *sender,
					     const struct radio_state *state, int64_t now_ms)
{
	bool changed = !sender->ctx_valid || (uint8_t)state->gen != sender->last_epoch;
	int ret;

	if (!changed && !atomic_cas(&stream_ctx_req, 1, 0) && now_ms - sender->last_ctx_ms < CTX_PERIOD_MS) {
		return 0;
	}
	ret = send_context(state, changed, &sender->count);
	if (ret < 0) {
		return ret;
	}
	sender->ctx_valid = true;
	sender->last_epoch = (uint8_t)state->gen;
	sender->last_ctx_ms = now_ms;
	return 0;
}

/* sends the message of buffer idx, marks a gap in the sequence, counts a slow send, gives the buffer back */
static ALWAYS_INLINE int send_ready_message(struct sender_state *sender, uint8_t idx)
{
	int64_t started_ms = k_uptime_get();
	int64_t took_ms;
	int ret;

	if (sender->have_seq && meta[idx].seq != sender->last_seq + 1U) {
		ws_pack_mark_loss(bufs[idx]);
	}
	sender->last_seq = meta[idx].seq;
	sender->have_seq = true;
	ret = send_msg(bufs[idx], meta[idx].len, WEBSOCKET_OPCODE_DATA_BINARY);
	took_ms = k_uptime_get() - started_ms;
	if (took_ms >= 20) {
		slow++;
		slow_max = MAX(slow_max, (uint32_t)took_ms);
	}
	recycle(idx);
	return ret;
}

static void sender_entry(void *p1, void *p2, void *p3)
{
	struct sender_state sender = {0};

	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	while (atomic_get(&stop_req) == 0) {
		struct radio_state state;
		uint8_t idx = 0U;
		bool have = k_msgq_get(&ready_q, &idx, K_MSEC(POLL_MS)) == 0;
		int64_t now_ms = k_uptime_get();
		int ret;

		/* one snapshot for the check and the context: data of settings that are gone is not sent */
		/* the settings and the context under one lock, see control() */
		k_mutex_lock(&stream_tx_lock, K_FOREVER);
		radio_get(&state);
		if (have && meta[idx].gen != state.gen) {
			k_mutex_unlock(&stream_tx_lock);
			sender.last_seq = meta[idx].seq;
			sender.have_seq = true;
			recycle(idx);
			continue;
		}
		ret = send_context_if_due(&sender, &state, now_ms);
		k_mutex_unlock(&stream_tx_lock);
		if (ret < 0) {
			if (have) {
				recycle(idx);
			}
			break;
		}
		if (have && send_ready_message(&sender, idx) < 0) {
			break;
		}
	}
	/* a send failed or the connection is over: the receiver notices through the socket, or has asked */
	atomic_set(&stop_req, 1);
}

static void reply(int length_bytes, char *buf)
{
	if (length_bytes > 0) {
		(void)send_msg(buf, (size_t)length_bytes, WEBSOCKET_OPCODE_DATA_TEXT);
	}
}

static void control(const char *text, size_t len)
{
	struct ctl_req req;
	const char *err = "bad request";
	char out[128];
	uint32_t gen;

	if (ctl_parse(text, len, radio_gain_max(), &req, &err) != 0) {
		reply(ctl_err(out, sizeof(out), err), out);
		return;
	}
	/*
	 * The ack must reach the client before a context of the new settings: stream_tx_lock (recursive) is held from
	 * the change to the end of the ack, so the sender, which sends under it, cannot overtake. No deadlock: the
	 * sender never waits for this thread while holding it, and a send under it is bounded by SEND_MS.
	 */
	k_mutex_lock(&stream_tx_lock, K_FOREVER);
	switch (req.op) {
	case CTL_TUNE:
		gen = radio_set_freq(req.hz);
		break;
	case CTL_RATE:
		gen = radio_set_rate(req.sps);
		break;
	case CTL_GAIN:
		gen = radio_set_gain(req.gain_auto != 0 ? ZSDR_RX_GAIN_AUTO : req.gain);
		break;
	case CTL_START:
		gen = radio_set_on(true);
		break;
	default:
		gen = radio_set_on(false);
		break;
	}
	reply(ctl_ack(out, sizeof(out), (uint8_t)gen, radio_ack_lsb()), out);
	k_mutex_unlock(&stream_tx_lock);
	/* the context follows the ack */
	atomic_set(&stream_ctx_req, 1);
	ring_kick();
}

static void send_close_replaced(int ws_fd, int timeout_ms)
{
	static const uint8_t frame[] = {
		0x88, 2 + 8, /* FIN and close, an unmasked server frame of 10 bytes */
		CLOSE_REPLACED >> 8, CLOSE_REPLACED & 0xff, 'r', 'e', 'p', 'l', 'a', 'c', 'e', 'd'};
	struct websocket_context *context = zvfs_get_fd_obj(ws_fd, NULL, 0);
	const k_timepoint_t end = sys_timepoint_calc(K_MSEC(timeout_ms));
	size_t sent = 0U;

	/*
	 * Not websocket_send_msg(): its sendmsg_all() polls POLLOUT after an EAGAIN and never looks at its deadline when
	 * poll() answers ready. A peer whose window stays shut without the stack taking tx_sem (the ring detached with
	 * a zero window: tx_sem stays at 1) answers ready at once, so the send spins at the priority of this thread for as
	 * long as the window is shut. With the network threads pinned to CPU 0 (the multiapp web build) that starves the
	 * stack, which would end the connection, for good: the board hangs. One non-blocking send, repeated with a sleep
	 * until the deadline, gives up in time and leaves the CPU to the others.
	 */
	if (context == NULL || context->real_sock < 0) {
		return;
	}
	while (sent < sizeof(frame)) {
		const ssize_t ret = zsock_send(context->real_sock, &frame[sent], sizeof(frame) - sent, ZSOCK_MSG_DONTWAIT);

		if (ret > 0) {
			sent += (size_t)ret;
		} else if (sys_timepoint_expired(end)) {
			return;
		} else {
			/* no room, or an error such as a closed peer (an extension cannot read errno): retry until the deadline */
			k_sleep(K_MSEC(CLOSE_RETRY_MS));
		}
	}
}

/*
 * Closes a websocket and its TCP socket in bounded time. websocket_unregister() closes the ws fd, and that sends a
 * close frame with SYS_FOREVER_MS (websocket.c:507 -> websocket_internal_disconnect :489); sendmsg_all (:623-641) polls
 * POLLOUT forever on EAGAIN, so a peer that stopped reading (zero window) would hold this thread for good. A
 * zsock_shutdown(SHUT_WR) does not make that send fail: Zephyr answers ENOTSUP (sockets_inet.c:320-345). The send goes
 * to ctx->real_sock (websocket.c:712): with it set to -1 the send fails at once with EBADF, and the real socket is
 * closed here instead of by websocket_unregister() (:1310-1334, which does nothing once real_sock is -1). The 4001
 * close frame the peer is owed was sent before, with a timeout.
 */
static void ws_close(int ws_fd)
{
	struct websocket_context *context = zvfs_get_fd_obj(ws_fd, NULL, 0);
	int real_fd;

	if (context == NULL) {
		return;
	}
	real_fd = context->real_sock;
	context->real_sock = -1;
	(void)zsock_close(ws_fd);
	if (real_fd >= 0) {
		(void)zsock_close(real_fd);
	}
}

/* a socket that never started, or whose teardown hangs: told why, then closed */
static void close_socket(int ws_fd)
{
	if (ws_fd == SLOT_NO_SOCKET) {
		return;
	}
	send_close_replaced(ws_fd, CLOSE_SEND_MS);
	ws_close(ws_fd);
}

/*
 * The sender may still be inside websocket_send_msg(): sock goes to -1 under the lock it sends under (bounded wait, the
 * sender holds it for at most SEND_MS), so no later send reaches a reused fd number.
 */
static void close_with_sender_in_flight(int ws_fd)
{
	const bool locked = k_mutex_lock(&stream_tx_lock, K_MSEC(SEND_MS + 500)) == 0;

	sock = -1;
	ws_close(ws_fd);
	if (locked) {
		k_mutex_unlock(&stream_tx_lock);
	}
}

/* the ring's run ends with the setting: the buffers are the sink's until then */
static int release_run_buffers(bool ringed)
{
	int waited_ms = 0;
	uint8_t index;

	while (atomic_get(&in_run) != 0 && waited_ms < RUN_WAIT_MS) {
		k_msleep(10);
		waited_ms += 10;
	}
	if (ringed && ring_detach() != 0) {
		return -EBUSY;
	}
	while (k_msgq_get(&ready_q, &index, K_NO_WAIT) == 0) {
		recycle(index);
	}
	if (atomic_get(&in_run) == 0) {
		flush();
	}
	return 0;
}

/*
 * A blocking send waits in the TCP stack for buffers up to CONFIG_NET_SOCKET_MAX_SEND_WAIT (10 s), longer than a stop
 * may wait. On a non-blocking socket websocket_send_msg() polls for the window instead, and only up to its timeout
 * (SEND_MS), so a client that stopped reading holds the sender for SEND_MS at most. Closing the real socket under a
 * sender in flight is not an option: its loop goes on with the old fd number, which a new connection may have.
 */
static void make_sends_bounded(int ws_fd)
{
	(void)zsock_fcntl(ws_fd, ZVFS_F_SETFL, zsock_fcntl(ws_fd, ZVFS_F_GETFL) | ZVFS_O_NONBLOCK);
}

/* the sender thread ended, or never ran */
static int join_sender(k_timeout_t timeout)
{
	int ret = send_started ? k_thread_join(&send_thread, timeout) : 0;

	if (ret == 0) {
		send_started = false;
	}
	return ret;
}

/* returns false when the sender does not end: the socket is closed and the slot must not take another client */
static bool serve_client(int ws_fd)
{
	bool discard = false;
	bool sender_gone = false;
	bool ringed = false;

	sock = ws_fd;
	atomic_set(&stop_req, 0);
	atomic_set(&stream_ctx_req, 1);
	/* the pool is reset by an attach: not while the producer is inside a run */
	if (atomic_get(&in_run) == 0 && ring_attach(ws_fd) == 0) {
		sender_gone = true; /* the ring's thread sends */
		ringed = true;
		LOG_INF("client connected, ring sender");
	} else {
		/* the previous sender was joined before the slot was released, so the thread struct is free */
		make_sends_bounded(ws_fd);
		send_started = true;
		(void)k_thread_create(&send_thread, send_stack, K_THREAD_STACK_SIZEOF(send_stack),
				sender_entry, NULL, NULL,
				NULL, K_PRIO_PREEMPT(4), 0, K_NO_WAIT);
		k_thread_name_set(&send_thread, "ws_send");
		LOG_INF("client connected");
	}
	/* a newer client ends this loop within RECV_MS: slot_evicted is polled between the receives */
	while (atomic_get(&stop_req) == 0 && atomic_get(&quit) == 0 && !slot_evicted(&slot)) {
		uint32_t type = 0U;
		uint64_t remaining = 0U;
		int received_bytes = websocket_recv_msg(ws_fd, ws_recv_buf, CTL_MAX, &type, &remaining, RECV_MS);

		if (received_bytes == -EAGAIN) {
			continue;
		}
		if (received_bytes < 0 || (type & WEBSOCKET_FLAG_CLOSE) != 0U) {
			break;
		}
		if (remaining != 0U) {
			/* longer than the buffer: dropped whole, up to and including its last fragment */
			discard = true;
			continue;
		}
		if (discard) {
			char out[64];

			discard = false;
			reply(ctl_err(out, sizeof(out), "message too long"), out);
		} else if ((type & WEBSOCKET_FLAG_TEXT) != 0U) {
			control((const char *)ws_recv_buf, (size_t)received_bytes);
		}
	}
	atomic_set(&stop_req, 1);
	(void)radio_set_on(false);
	/* the sender's send is bounded by SEND_MS; wait for it, never leave it running into the next connection */
	for (int tries = 0; tries < 5 && !sender_gone; tries++) {
		sender_gone = join_sender(K_MSEC(SENDER_JOIN_MS)) == 0;
	}
	if (!sender_gone) {
		LOG_ERR("sender thread does not end: no new client");
		close_with_sender_in_flight(ws_fd);
		return false;
	}
	if (release_run_buffers(ringed) != 0) {
		/* the ring's thread still sends on this socket: closing it would hand its fd number to the next one */
		LOG_ERR("ring sender does not end: no new client");
		return false;
	}
	/* the ring sender is detached and the sender joined: nothing else writes frames to the socket */
	if (slot_evicted(&slot)) {
		send_close_replaced(ws_fd, CLOSE_SEND_MS);
	}
	ws_close(ws_fd);
	sock = -1;
	LOG_INF("client gone, %u nodes dropped for lack of a buffer, %u dropped after packing, %u sends over 20 ms, longest %u ms", drops, stale, slow, slow_max);
	return true;
}

static void conn_entry(void *p1, void *p2, void *p3)
{
	int ws_fd = POINTER_TO_INT(p1);

	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	while (serve_client(ws_fd)) {
		if (atomic_get(&quit) != 0) {
			/* a client that arrived during the teardown never started: told why, then closed */
			close_socket(slot_hang(&slot));
			return;
		}
		if (!slot_next(&slot, &ws_fd)) {
			return;
		}
	}
	LOG_ERR("teardown hangs: no new client");
	teardown_hung = true;
	close_socket(slot_hang(&slot));
}

/* the address of the client at ws_fd, for the page of apps that asks who holds the stream */
static void note_peer(int ws_fd)
{
	struct websocket_context *context = zvfs_get_fd_obj(ws_fd, NULL, 0);
	struct net_sockaddr_storage addr;
	net_socklen_t addr_len = sizeof(addr);
	const void *addr_bytes;

	(void)snprintf(peer_text, sizeof(peer_text), "a client");
	if (context == NULL || context->real_sock < 0 ||
	    zsock_getpeername(context->real_sock, (struct net_sockaddr *)&addr, &addr_len) != 0) {
		return;
	}
	addr_bytes = addr.ss_family == NET_AF_INET6 ? (const void *)&((struct net_sockaddr_in6 *)&addr)->sin6_addr
					    : (const void *)&((struct net_sockaddr_in *)&addr)->sin_addr;
	(void)zsock_inet_ntop(addr.ss_family, addr_bytes, peer_text, sizeof(peer_text));
}

bool stream_in_use(char *who, size_t size)
{
	if (!slot_is_busy(&slot)) {
		return false;
	}
	(void)snprintf(who, size, "%s", peer_text);
	return true;
}

int stream_stop(void)
{
	int ret = 0;

	atomic_set(&quit, 1);
	if (conn_started) {
		ret = k_thread_join(&conn_thread, K_MSEC(STOP_JOIN_MS));
	}
	if (ret != 0) {
		LOG_ERR("connection thread does not end (%d)", ret);
		return ret;
	}
	/* a hung teardown ends the connection thread too, with the sender or the ring's thread still running */
	if (teardown_hung || join_sender(K_NO_WAIT) != 0) {
		LOG_ERR("a client's teardown does not end");
		return -EBUSY;
	}
	return 0;
}

int stream_accept(int ws_fd)
{
	int displaced_sock;

	if (atomic_get(&quit) != 0) {
		return -ESHUTDOWN;
	}
	note_peer(ws_fd);
	switch (slot_offer(&slot, ws_fd, &displaced_sock)) {
	case SLOT_REFUSED:
		return -EBUSY;
	case SLOT_PENDED:
		/* the live client is evicted; the connection thread starts this one after the teardown */
		close_socket(displaced_sock);
		return 0;
	default:
		break;
	}
	/* conn_entry returns right after slot_next found no pending client: the join is short */
	if (conn_started && k_thread_join(&conn_thread, K_SECONDS(2)) != 0) {
		close_socket(slot_hang(&slot));
		return -EBUSY;
	}
	conn_started = true;
	k_thread_create(&conn_thread, conn_stack, K_THREAD_STACK_SIZEOF(conn_stack), conn_entry, INT_TO_POINTER(ws_fd),
			NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT);
	k_thread_name_set(&conn_thread, "ws_conn");
	return 0;
}

static int stream_pool_init(void)
{
	slot_init(&slot);
	for (uint8_t i = 0U; i < NBUF; i++) {
		(void)k_msgq_put(&free_q, &i, K_NO_WAIT);
	}
	return 0;
}

SYS_INIT(stream_pool_init, APPLICATION, 90);
