/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * From the ring to the WebSocket. The sink (radio thread) packs the nodes into a pool of message buffers, eight VRT
 * packets each (pack.c); the sender thread writes the ready ones to the client, ahead of them a context packet when the
 * settings changed and once a second; the connection thread reads the client's control messages. One client at a time.
 *
 * The buffers are PSRAM (plain static arrays: 256 KB), the queues of their indices internal. Messages of an older
 * generation of the settings are dropped, not sent. When no buffer is free the node is dropped and the next packet
 * carries the loss bit.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/websocket.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#include <zsdr/zsdr_diag16.h>
#include <zsdr/zsdr_place.h>
#include <zsdr/zsdr_rx.h>

#include "ctl.h"
#include "pack.h"
#include "radio.h"
#include "stream.h"
#include "vrt_cmd.h"

LOG_MODULE_REGISTER(stream, LOG_LEVEL_INF);

#define NBUF          8U
#define STREAM_ID     1U
#define CTX_WORDS     80U
#define CTX_PERIOD_MS 1000
#define SEND_MS       5000
#define POLL_MS       20
#define RECV_MS       200
#define CTL_MAX       256U
#define SEND_STACK    3072
#define CONN_STACK    4096

BUILD_ASSERT(ZSDR_DIAG16_PAYLOAD == WS_PKT_PAYLOAD, "a node is a packet");

static uint8_t bufs[NBUF][WS_MSG_BYTES] ZSDR_PSRAM_NOINIT_ATTR __aligned(4);

struct meta {
	size_t len;
	uint32_t gen;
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

static atomic_t busy;
static atomic_t stop_req;
static atomic_t ctx_req;
static int sock = -1;
static K_MUTEX_DEFINE(tx_lock);

static K_THREAD_STACK_DEFINE(send_stack, SEND_STACK);
static struct k_thread send_thread;
static K_THREAD_STACK_DEFINE(conn_stack, CONN_STACK);
static struct k_thread conn_thread;
static uint8_t ws_recv_buf[CTL_MAX + 64];

static bool take(void)
{
	uint8_t idx;

	if (k_msgq_get(&free_q, &idx, K_NO_WAIT) != 0) {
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
	(void)k_msgq_put(&ready_q, &idx, K_NO_WAIT);
}

void stream_run_start(const struct radio_state *state, uint64_t index)
{
	if (atomic_get(&busy) == 0) {
		return;
	}
	if (!pack_ready) {
		ws_pack_init(&pack, STREAM_ID);
		pack_ready = true;
	}
	flush();
	/* the same settings again (the ring restarted): samples went missing */
	ws_pack_run(&pack, state->rate_hz, index, have_last_run && last_run_gen == state->gen);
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

	if (atomic_get(&busy) == 0 || atomic_get(&in_run) == 0) {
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
		ret = ws_pack_add(&pack, bufs[cur], &cur_len, payload, ZSDR_DIAG16_PAYLOAD, index);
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
	flush();
	atomic_set(&in_run, 0);
}

static int send_msg(const void *data, size_t len, enum websocket_opcode op)
{
	int ret;

	k_mutex_lock(&tx_lock, K_FOREVER);
	ret = websocket_send_msg(sock, data, len, op, false, true, SEND_MS);
	k_mutex_unlock(&tx_lock);
	return ret;
}

static void recycle(uint8_t idx)
{
	(void)k_msgq_put(&free_q, &idx, K_NO_WAIT);
}

static int send_context(const struct radio_state *st, bool changed, uint8_t *count)
{
	static uint32_t words[CTX_WORDS];
	struct vrt_clock clk;
	int n;

	vrt_clock_seek(&clk, st->rate_hz, radio_boot_index(st->rate_hz));
	n = vrt_cmd_context(words, CTX_WORDS, STREAM_ID, st->rate_hz, st->freq_hz, st->gain, (uint8_t)st->gen,
			    clk.sec, vrt_clock_ps(&clk), changed, *count & 0xfU);
	if (n < 0) {
		LOG_ERR("context: %d", n);
		return n;
	}
	*count = (*count + 1U) & 0xfU;
	return send_msg(words, (size_t)n * 4U, WEBSOCKET_OPCODE_DATA_BINARY);
}

static void sender_entry(void *p1, void *p2, void *p3)
{
	uint8_t count = 0U;
	uint8_t last_epoch = 0U;
	bool ctx_valid = false;
	int64_t last_ctx = 0;

	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	while (atomic_get(&stop_req) == 0) {
		struct radio_state st;
		uint8_t idx = 0U;
		bool have = k_msgq_get(&ready_q, &idx, K_MSEC(POLL_MS)) == 0;
		int64_t now = k_uptime_get();
		bool changed;
		int ret;

		/* data of settings that are gone is not sent */
		if (have && meta[idx].gen != radio_gen()) {
			recycle(idx);
			continue;
		}
		radio_get(&st);
		changed = !ctx_valid || (uint8_t)st.gen != last_epoch;
		if (changed || atomic_cas(&ctx_req, 1, 0) || now - last_ctx >= CTX_PERIOD_MS) {
			ret = send_context(&st, changed, &count);
			if (ret < 0) {
				if (have) {
					recycle(idx);
				}
				break;
			}
			ctx_valid = true;
			last_epoch = (uint8_t)st.gen;
			last_ctx = now;
		}
		if (have) {
			ret = send_msg(bufs[idx], meta[idx].len, WEBSOCKET_OPCODE_DATA_BINARY);
			recycle(idx);
			if (ret < 0) {
				break;
			}
		}
	}
	/* a send failed or the connection is over: the receiver notices through the socket, or has asked */
	atomic_set(&stop_req, 1);
}

static void reply(int n, char *buf)
{
	if (n > 0) {
		(void)send_msg(buf, (size_t)n, WEBSOCKET_OPCODE_DATA_TEXT);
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
	reply(ctl_ack(out, sizeof(out), (uint8_t)gen), out);
	/* the context follows the ack */
	atomic_set(&ctx_req, 1);
}

static void conn_entry(void *p1, void *p2, void *p3)
{
	int s = POINTER_TO_INT(p1);
	int waited = 0;
	uint8_t idx;

	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	sock = s;
	atomic_set(&stop_req, 0);
	atomic_set(&ctx_req, 1);
	k_thread_create(&send_thread, send_stack, K_THREAD_STACK_SIZEOF(send_stack), sender_entry, NULL, NULL, NULL,
			K_PRIO_PREEMPT(4), 0, K_NO_WAIT);
	k_thread_name_set(&send_thread, "ws_send");
	LOG_INF("client connected");
	while (atomic_get(&stop_req) == 0) {
		uint32_t type = 0U;
		uint64_t remaining = 0U;
		int n = websocket_recv_msg(s, ws_recv_buf, CTL_MAX, &type, &remaining, RECV_MS);

		if (n == -EAGAIN) {
			continue;
		}
		if (n < 0 || (type & WEBSOCKET_FLAG_CLOSE) != 0U) {
			break;
		}
		if ((type & WEBSOCKET_FLAG_TEXT) != 0U && remaining == 0U) {
			control((const char *)ws_recv_buf, (size_t)n);
		}
	}
	atomic_set(&stop_req, 1);
	(void)radio_set_on(false);
	(void)k_thread_join(&send_thread, K_SECONDS(SEND_MS / 1000 + 2));
	/* the ring's run ends with the setting: the buffers are the sink's until then */
	while (atomic_get(&in_run) != 0 && waited < 2000) {
		k_msleep(10);
		waited += 10;
	}
	while (k_msgq_get(&ready_q, &idx, K_NO_WAIT) == 0) {
		recycle(idx);
	}
	if (atomic_get(&in_run) == 0) {
		flush();
	}
	(void)websocket_unregister(s);
	sock = -1;
	LOG_INF("client gone");
	atomic_set(&busy, 0);
}

int stream_accept(int s)
{
	if (!atomic_cas(&busy, 0, 1)) {
		return -EBUSY;
	}
	k_thread_create(&conn_thread, conn_stack, K_THREAD_STACK_SIZEOF(conn_stack), conn_entry, INT_TO_POINTER(s),
			NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT);
	k_thread_name_set(&conn_thread, "ws_conn");
	return 0;
}

static int stream_pool_init(void)
{
	for (uint8_t i = 0U; i < NBUF; i++) {
		(void)k_msgq_put(&free_q, &i, K_NO_WAIT);
	}
	return 0;
}

SYS_INIT(stream_pool_init, APPLICATION, 90);
