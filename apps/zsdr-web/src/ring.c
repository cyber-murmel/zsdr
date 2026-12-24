/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The ring sender's glue (ring.h): the slots in PSRAM, the producer (radio thread), the thread that builds and sends
 * the segments and the hook of the TCP stack (tcp_ext_tx.h). The state machine is ring_tcp.c's, the headers
 * tcpframe.c's.
 *
 * Locks: the stack calls the ops with its connection lock held, and the ops take `lock` (a spinlock), never the
 * reverse. The thread calls net_tcp_ext_*() without `lock`. The transmit reference of a slot (rs_tx_begin()) is
 * taken by rt_poll() and dropped by the MAC's completion, so a slot is reused only when it is acknowledged and the
 * MAC is done with it.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/cache.h>
#include <zephyr/drivers/ethernet/eth_dwmac_fast.h>
#include <zephyr/kernel.h>
/* The USB network is the devicetree node cdc_ncm_eth0 (an overlay of the multiapp). A build without it (the
 * standalone app) has no ring sender on USB, whatever the option says: the option is a Kconfig symbol and the
 * multiapp's Kconfig reader cannot test a node. */
#if defined(CONFIG_ZSDR_WEB_RING_NCM) && !DT_NODE_EXISTS(DT_NODELABEL(cdc_ncm_eth0))
#undef CONFIG_ZSDR_WEB_RING_NCM
#endif
#include <zephyr/logging/log.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/tcp_ext_tx.h>
#include <zephyr/net/websocket.h>
#ifdef CONFIG_ZSDR_WEB_RING_NCM
#include <zephyr/usb/class/usbd_cdc_ncm_fast.h>
#endif
#include <zephyr/shell/shell.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/fdtable.h>
#include <zephyr/sys/slist.h>
#include <zephyr/sys/util.h>

#include <zsdr/zsdr_diag16.h>
#include <zsdr/zsdr_place.h>

#include "websocket_internal.h"

#include "ackparse.h"
#include "pack.h"
#include "radio.h"
#include "ring.h"
#include "ring_link.h"
#include "ring_tcp.h"
#include "stream.h"
#include "tcpframe.h"
#include "ws_isr.h"
#include "ws_psram.h"

LOG_MODULE_REGISTER(ring, LOG_LEVEL_INF);

#define NSLOT      256U
#ifdef CONFIG_ZSDR_WEB_STAGING
#define NCELL       CONFIG_ZSDR_WEB_STAGING_CELLS
#define NSPILL      (IS_ENABLED(CONFIG_ZSDR_WEB_SPILL) ? CONFIG_ZSDR_WEB_SPILL_SLOTS : 0U)
#define NDATA_PSRAM 0U
#else
#define NCELL       0U
#define NSPILL      0U
#define NDATA_PSRAM (NSLOT - NCTL)
#endif
#define CELL_STRIDE 1408U /* TCP_OFF + SEG_BYTES, rounded up to a cache line */
#define NCTL       4U
/* the pool's ids: the data slots (cells, or PSRAM slots without staging), the spill slots, the control slots */
#define NPOOL      (NCELL + NDATA_PSRAM + NSPILL + NCTL)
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
#define DRAIN_MS   RING_DRAIN_MS
#define POLL_MS    20U
#define NPEERS     8U
#define STOP_FRAMES_MS 1000 /* the MAC sends what its queue holds (CONFIG_DWMAC_NB_TX_DESCS frames) */
/* the ring thread, told to stop after the drain, ends within a poll round: longer is a hang, not a slow peer */
#define FORCE_JOIN_MS RING_FORCE_JOIN_MS
/* the stack's closed callback follows a detaching one at once; this is the bound for a stack that never calls */
#define CLOSED_WAIT_MS RING_CLOSED_WAIT_MS
/* the callback's return path after it set `closed`: a few instructions, which a preempted callback finishes in this */
#define CLOSED_SETTLE_MS RING_CLOSED_SETTLE_MS

BUILD_ASSERT(ZSDR_DIAG16_PAYLOAD == PER_NODE * PKT_SAMPLE, "a node is three packets");
BUILD_ASSERT(NPOOL <= RS_MAX_SLOTS, "the pool holds every slot");
BUILD_ASSERT(TCP_OFF + SEG_BYTES <= CELL_STRIDE, "a segment fits its cell");
BUILD_ASSERT(TCP_OFF + SEG_BYTES <= STRIDE, "a segment fits its slot");
BUILD_ASSERT(!IS_ENABLED(CONFIG_ZSDR_WEB_PIE) ||
	     ((TCP_OFF + 4U + VRT_DATA_HDR_BYTES) % 16U == 0U && PKT_SAMPLE % 16U == 0U && STRIDE % 16U == 0U),
	     "the PIE copy needs 16 byte aligned payloads in the slots");
BUILD_ASSERT(NHDR >= CONFIG_DWMAC_NB_TX_DESCS, "a header for every descriptor");
BUILD_ASSERT(TF_HDR6_LEN <= HDR_STRIDE, "a header fits");

/* PSRAM: the slots, the ring's retransmit copy. Internal RAM: their metadata, the
 * pool, the sender and the headers (the MAC reads those too); every access of them was a PSRAM access, 37 MB/s became
 * 42 at 40 MS/s requested */
WS_PSRAM_BUF(uint8_t, slot_buf, [NPOOL - NCELL][STRIDE], 64); /* slot id - NCELL */
static struct rs_slot slot_meta[NPOOL];
/* ZSDR_WEB_STAGING: the data slots are cells in internal RAM, the payload never visits PSRAM. Internal RAM is not
 * cached, so the pack needs no write-back, and the cell is the retransmit copy until the segment is acknowledged or spilled
 * (CONFIG_ZSDR_WEB_SPILL: spill_cells_for_node()). The window is the cells plus the spill slots; those and the control
 * slots are in slot_buf. */
static uint8_t cell_buf[NCELL][CELL_STRIDE] __aligned(64);
static struct rs_pool pool;
static struct rt rt __aligned(64); /* the first two lines are the ACK path's */
static uint8_t hdr_buf[NHDR][HDR_STRIDE] __aligned(64);

static struct k_spinlock lock;
static uint8_t hdr_free[NHDR];
static unsigned int hdr_n;
static struct tf_tmpl tmpl;
static struct net_tcp_ext ext;
static struct net_context *conn;
static const struct device *eth; /* the Ethernet MAC, NULL without its hook */
static const struct device *ncm;  /* the CDC-NCM function, NULL without its hooks */
static bool rt_ready; /* under lock */
static bool rt_inited; /* rt and pool were set up by an attach at least once */
static struct rt_ack pend_ack; /* the latest ack before rt_ready (under lock) */
static bool pend_valid;
static bool detached; /* the stack took the transmit side back (peer FIN, close): never advance snd_nxt (under lock) */
static bool ctl_blocked; /* ops->queue answered -EAGAIN (under lock) */
static atomic_t is_active, closed, stop, drain, outstanding;
/*
 * ring_hold(): no frame goes to the MAC while hold is not 0; submitting is set across the hand over to the MAC. hold counts the
 * holds in force: the library's edge window and the verify thread's snapshot are not ordered, and a verify thread that
 * lives on past the wait of ws_verify_settle() releases its hold while the next window's is in force (a flag would be cleared
 * by the first release).
 */
static atomic_t hold, submitting;
static int64_t drain_until;
static uint16_t ip_id;

static K_SEM_DEFINE(wake, 0, 1);
static K_THREAD_STACK_DEFINE(stack, STACK);
static struct k_thread thread;
static bool thread_started;
static bool thread_aborted;
static bool abort_lost_race; /* the abort found the extension already taken: the stack is closing the connection */
static atomic_t detach_busy; /* a thread is inside ring_detach() */

/* the producer's */
static struct ws_pack pack;
static bool pack_init;
static bool run_ready;
static uint32_t cur_gen, last_run_gen, prod_seq;
static uint32_t last_drop_ms; /* uptime of the last node dropped for want of a cell */
static bool have_last_run;
static uint64_t run_offset;

struct stats {
	uint32_t node_drops, node_stale, desc_waits, short_sends, ctl_full, ctxs, frames;
};
static struct stats st;
static struct rt_drop drop_inj = {.state = 0x2545f491U}; /* `ring drop <permille>`: the shell writes the rate */
static uint32_t dropped_frames;

/*
 * The ISR ACK path: the receive hook (MAC interrupt, CPU0) claims the pure in sequence ACKs of the attached connection
 * and feeds rt_ack_in() itself; everything else goes to the stack as before. The stack's receive sequence number is
 * ext.rcv_nxt (published at the end of tcp_in(), tcp_ext_tx.h): only seq == rcv_nxt is claimed, so a segment of the
 * peer that the stack has not processed yet (data, a FIN) moves rcv_nxt past the ACKs behind it, which then fall back
 * to the stack, in the order the peer sent them. Data are never claimed.
 */
struct isr_stats {
	uint32_t claimed;
	uint32_t rej_tuple; /* not the connection's: every other frame of the interface */
	uint32_t rej_flags; /* the connection's but data, FIN, RST, PSH, other options... */
	uint32_t rej_seq;   /* a plain ACK whose seq is not the stack's rcv_nxt */
	uint32_t rej_csum;  /* the connection's, TCP checksum wrong (the stack drops it as before) */
	uint32_t rej_state; /* parsed fine, but the ring is not ready or detached */
	uint32_t cyc_max, cyc_n;
	uint64_t cyc_sum;
};
/* The self measurement (cyc_*) times one claimed ACK in ISR_TIME_EVERY; a power of 2: the test is a mask. */
#define ISR_TIME_EVERY 8U
BUILD_ASSERT(BATCH == RING_NCM_MAX_BATCH, "a burst goes to either link in one call");
BUILD_ASSERT((ISR_TIME_EVERY & (ISR_TIME_EVERY - 1U)) == 0U, "ISR_TIME_EVERY must be a power of 2");
static struct isr_stats isr_st; /* interrupt and USB hook write (lost updates are benign), the shell reads */
static struct ap_conn apc;      /* written before isr_armed is set */
static atomic_t isr_armed;
static bool isr_on = IS_ENABLED(CONFIG_ZSDR_WEB_RING_ISR_ACK);
/* The interrupt's clock: ms of k_uptime_get_32() from one read of the cycle counter (a read of the timer costs
 * 1 us, k_uptime_get_32() 1.6 us). The sender's loop sets the pair (under lock) at least every POLL_MS. */
static uint32_t clk_cyc, clk_ms;
static bool isr_woke; /* a claimed ACK since the batch's wake (interrupt only) */
/* the receive buffers of the claimed ACKs, linked by net_buf.node (under lock): the sender thread returns them, the
 * interrupt makes no call into the flash (net_buf is linked there) */
static sys_slist_t rx_spent = SYS_SLIST_STATIC_INIT(&rx_spent);

/* a staging cell: internal RAM, which no cache covers (the other slots are in PSRAM) */
static inline bool slot_is_cell(uint16_t id)
{
	return IS_ENABLED(CONFIG_ZSDR_WEB_STAGING) && id < NCELL;
}

static inline uint8_t *seg_of(uint16_t id)
{
	if (slot_is_cell(id)) {
		return &cell_buf[id][TCP_OFF];
	}
	return &slot_buf[id - NCELL][TCP_OFF];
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

/* flatten: as for isr_ack() below, the spinlock's atomics must not become calls into the flash. */
WS_ISR_FN(peer_learn) __attribute__((flatten))
static void peer_learn(const uint8_t *address, bool is_v6, const uint8_t *mac)
{
	const size_t address_bytes = is_v6 ? 16U : 4U;
	k_spinlock_key_t key = k_spin_lock(&peer_lock);
	struct peer *peer = NULL;

	for (unsigned int i = 0; i < NPEERS; i++) {
		if (peers[i].valid && peers[i].v6 == is_v6 && memcmp(peers[i].ip, address, address_bytes) == 0) {
			peer = &peers[i];
			break;
		}
	}
	if (peer == NULL) {
		peer = &peers[peer_next];
		peer_next = (peer_next + 1U) % NPEERS;
		memset(peer->ip, 0, sizeof(peer->ip));
		memcpy(peer->ip, address, address_bytes);
		peer->v6 = is_v6;
		peer->valid = true;
	}
	memcpy(peer->mac, mac, 6);
	k_spin_unlock(&peer_lock, key);
}

static bool peer_find(const uint8_t *address, bool is_v6, uint8_t *mac)
{
	const size_t address_bytes = is_v6 ? 16U : 4U;
	k_spinlock_key_t key = k_spin_lock(&peer_lock);
	bool found = false;

	for (unsigned int i = 0; i < NPEERS; i++) {
		if (peers[i].valid && peers[i].v6 == is_v6 && memcmp(peers[i].ip, address, address_bytes) == 0) {
			memcpy(mac, peers[i].mac, 6);
			found = true;
			break;
		}
	}
	k_spin_unlock(&peer_lock, key);
	return found;
}

#if defined(CONFIG_ZSDR_WEB_RING_ISR_ACK)
/* The claim of a pure in sequence ACK of the attached connection, for the MAC's interrupt (isr_ack(), `own`: the
 * receive buffer goes to rx_spent) and for the USB network's receive hook (ncm_rx_hook(), no buffer of ours). */
static ALWAYS_INLINE bool ack_claim(const struct dwmac_rx_frame *frame, const bool own)
{
	struct rt_ack peer_ack;
	k_spinlock_key_t key;
	const uint32_t start_cycles = k_cycle_get_32();
	int32_t since;
	enum rt_ack_res res;

	/* apc is read only here: the interrupt (CPU0) and the USB hook thread both come through, rcv_nxt is an argument */
	switch (ap_parse(frame->data, frame->len, &apc, (uint32_t)atomic_get(&ext.rcv_nxt), &peer_ack)) {
	case AP_ACK:
		break;
	case AP_FLAGS:
		isr_st.rej_flags++;
		return false;
	case AP_SEQ:
		isr_st.rej_seq++;
		return false;
	case AP_BADSUM:
		isr_st.rej_csum++;
		return false;
	default:
		isr_st.rej_tuple++;
		return false;
	}
	key = k_spin_lock(&lock);
	if (!rt_ready || detached) {
		k_spin_unlock(&lock, key);
		isr_st.rej_state++;
		return false;
	}
	/* start_cycles was read before the lock: a refresh of the pair on another CPU can put clk_cyc after it */
	since = (int32_t)(start_cycles - clk_cyc);
	res = rt_ack_in(&rt, &peer_ack, clk_ms + k_cyc_to_ms_floor32(since > 0 ? (uint32_t)since : 0U));
	if (res == RT_ACK_IGNORED) {
		/* old, from the future or not an ACK: the stack sees it as before */
		k_spin_unlock(&lock, key);
		isr_st.rej_state++;
		return false;
	}
	atomic_set(&ext.snd_una, (atomic_val_t)rt.una);
	if (own) {
		sys_slist_append(&rx_spent, &frame->buf->node);
	}
	k_spin_unlock(&lock, key);
	/* the wake flag is the interrupt's alone (rx_batch() clears it): the USB hook gives the semaphore itself. The
	 * counters are diagnostics: an update lost when the two contexts meet is benign (they can only run together
	 * when both links carry the connection's ACKs, which one connection does not do). */
	if (own) {
		isr_woke = true;
	}
	isr_st.claimed++;
	/* only one ACK in ISR_TIME_EVERY is timed: a read of the timer costs 1 us, a sixth of an ACK */
	if ((isr_st.claimed & (ISR_TIME_EVERY - 1U)) == 0U) {
		const uint32_t cycles = k_cycle_get_32() - start_cycles;

		isr_st.cyc_sum += cycles;
		isr_st.cyc_n++;
		if (cycles > isr_st.cyc_max) {
			isr_st.cyc_max = cycles;
		}
	}
	return true;
}

/* A pure in sequence ACK of the attached connection: into the sender, the frame is ours. Interrupt context, CPU0.
 * flatten: the atomic and spinlock helpers of the headers are not always inlined, and an out of line one is a call
 * into the flash (an instruction cache miss in the interrupt). */
WS_ISR_FN(isr_ack) __attribute__((flatten)) static bool isr_ack(const struct dwmac_rx_frame *frame)
{
	return ack_claim(frame, true);
}

/* once per interrupt that claimed ACKs: one wake of the sender. flatten: the semaphore wrapper of the headers is
 * cloned out of line into the flash, an instruction cache miss in the interrupt. */
WS_ISR_FN(rx_batch) __attribute__((flatten))
static void rx_batch(const struct device *dev, unsigned int claimed, void *user)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(claimed);
	ARG_UNUSED(user);
	if (isr_woke) {
		isr_woke = false;
		k_sem_give(&wake);
	}
}
#define RX_BATCH rx_batch
#else
#define RX_BATCH NULL
#endif

/* learns the peer's MAC from a frame to port 80; the frame is never claimed */
static ALWAYS_INLINE bool peer_learn_frame(const uint8_t *bytes, uint16_t len)
{
	const uint8_t *ip_header, *tcp;
	uint16_t type;

	if (len < TF_HDR4_LEN) {
		return false;
	}
	type = (uint16_t)((bytes[12] << 8) | bytes[13]);
	ip_header = bytes + TF_ETH_LEN;
	if (type == 0x0800U) {
		const unsigned int ihl = (ip_header[0] & 0xfU) * 4U;

		if ((ip_header[0] >> 4) != 4U || ip_header[9] != 6U || len < TF_ETH_LEN + ihl + TF_TCP_LEN) {
			return false;
		}
		tcp = ip_header + ihl;
		if (((tcp[2] << 8) | tcp[3]) == 80) {
			peer_learn(ip_header + 12, false, bytes + 6);
		}
	} else if (type == 0x86ddU && len >= TF_HDR6_LEN) {
		if (ip_header[6] != 6U) {
			return false;
		}
		tcp = ip_header + TF_IP6_LEN;
		if (((tcp[2] << 8) | tcp[3]) == 80) {
			peer_learn(ip_header + 8, true, bytes + 6);
		}
	}
	return false;
}

/* The frames to port 80 (the page and the stream): the source MAC of the peer or of the router in front of it. Claims
 * the pure ACKs of the attached connection (isr_ack()), nothing else. */
WS_ISR_FN(rx_hook) static bool rx_hook(const struct device *dev, const struct dwmac_rx_frame *frame, void *user)
{
	const uint8_t *bytes = frame->data;

	ARG_UNUSED(dev);
	ARG_UNUSED(user);
#if defined(CONFIG_ZSDR_WEB_RING_ISR_ACK)
	if (isr_on && __atomic_load_n(&isr_armed, __ATOMIC_SEQ_CST) != 0 && isr_ack(frame)) {
		return true;
	}
#endif
	return peer_learn_frame(bytes, frame->len);
}

#ifdef CONFIG_ZSDR_WEB_RING_NCM
/* The USB network's receive hook, in the USB thread: the pure ACKs of the attached connection go straight to the sender
 * (the ACK does not wait for the stack's receive queue), the rest only teaches the peers' MACs. */
static bool ncm_rx_hook(const struct device *dev, const uint8_t *frame, uint16_t len, void *user)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(user);
#if defined(CONFIG_ZSDR_WEB_RING_ISR_ACK)
	const struct dwmac_rx_frame claim = {.data = frame, .len = len};

	if (isr_on && __atomic_load_n(&isr_armed, __ATOMIC_SEQ_CST) != 0 && ack_claim(&claim, false)) {
		k_sem_give(&wake);
		return true;
	}
#endif
	return peer_learn_frame(frame, len);
}

/* an IN transfer is done: room in the NTBs */
static void ncm_tx_ready(const struct device *dev, void *user)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(user);
	k_sem_give(&wake);
}
#endif

static int ring_init(void)
{
	const struct device *mac = DEVICE_DT_GET(DT_NODELABEL(eth));

	if (device_is_ready(mac) && dwmac_rx_hook_set(mac, rx_hook, RX_BATCH, NULL) == 0) {
		eth = mac;
	} else {
		LOG_WRN("rx hook not set: no ring sender on the Ethernet");
	}
#ifdef CONFIG_ZSDR_WEB_RING_NCM
	{
		const struct device *usb = DEVICE_DT_GET(DT_NODELABEL(cdc_ncm_eth0));

		if (device_is_ready(usb) && usbd_cdc_ncm_fast_set(usb, ncm_rx_hook, ncm_tx_ready, NULL) == 0) {
			ncm = usb;
		} else {
			LOG_WRN("hooks not set: no ring sender on the USB network");
		}
	}
#endif
	return 0;
}

SYS_INIT(ring_init, APPLICATION, 91);

/* ---- the headers' pool ---- */

static void hdr_put(uint8_t id)
{
	hdr_free[hdr_n++] = id;
}

/* ---- the control slots ---- */

/* The bytes of `first` then `second`, whole, for the control path. Under the caller's care of the order. */
static int ctl_put(const void *first, size_t first_bytes, const void *second, size_t second_bytes)
{
	const size_t total = first_bytes + second_bytes;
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
	memcpy(seg, first, first_bytes);
	if (second_bytes != 0U) {
		memcpy(seg + first_bytes, second, second_bytes);
	}
	sys_cache_data_flush_range(seg, total);
	key = k_spin_lock(&lock);
	rs_ctl_ready(&pool, (uint16_t)id, (uint16_t)total, cs_sum(seg, total));
	k_spin_unlock(&lock, key);
	k_sem_give(&wake);
	return (int)total;
}

/* ---- the stack's hook ---- */

static void ops_ack(void *user, const struct net_tcp_ext_ack *ext_ack)
{
	struct rt_ack ack;
	k_spinlock_key_t key;

	ARG_UNUSED(user);
	ack.seq = ext_ack->seq;
	ack.ack = ext_ack->ack;
	ack.win = ext_ack->win;
	ack.len = ext_ack->len;
	ack.flags = ext_ack->flags & (RT_FIN | RT_SYN | RT_RST); /* the same bits as the TCP header */
	ack.nsack = ext_ack->nsack;
	memcpy(ack.sack, ext_ack->sack, sizeof(ack.sack));
	key = k_spin_lock(&lock);
	if (rt_ready && !detached) {
		(void)rt_ack_in(&rt, &ack, k_uptime_get_32());
		atomic_set(&ext.snd_una, (atomic_val_t)rt.una);
	} else if (!rt_ready) {
		/* between the attach and rt_init: the latest one is applied when rt is ready */
		pend_ack = ack;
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
	k_sem_give(&wake);
	/* last: ring_detach() waits for this flag before the module may be freed, only the return follows it */
	atomic_set(&closed, 1);
}

static const struct net_tcp_ext_ops ops = {
	.ack = ops_ack,
	.detaching = ops_detaching,
	.queue = ops_queue,
	.closed = ops_closed,
};

/* ---- the sender thread ---- */

/* a sent frame's slot and header are free again (under lock); arg is the frame's */
static ALWAYS_INLINE void tx_release_locked(const void *arg)
{
	const uint32_t packed = (uint32_t)(uintptr_t)arg;
	const uint16_t slot = (uint16_t)(packed & 0xffffU);

	if (slot != NO_SLOT) {
		rs_tx_done(&pool, slot);
	}
	hdr_put((uint8_t)(packed >> 16));
}

/* after the release of count frames; blocked is ctl_blocked as read under the lock */
static ALWAYS_INLINE void tx_released(unsigned int count, bool blocked)
{
	atomic_sub(&outstanding, (atomic_val_t)count);
	if (blocked || atomic_get(&drain) != 0) {
		k_sem_give(&wake);
	}
}

static void tx_done(void *arg)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	const bool blocked = ctl_blocked;

	tx_release_locked(arg);
	k_spin_unlock(&lock, key);
	tx_released(1U, blocked);
}

/* tx_done() of a whole batch under one lock; a batch the link took nothing of (0 or an error) frees nothing, so it
 * takes no lock and wakes nobody */
static ALWAYS_INLINE void tx_done_batch(const struct dwmac_tx_frame *frames, int count)
{
	k_spinlock_key_t key;
	bool blocked;

	if (count <= 0) {
		return;
	}
	key = k_spin_lock(&lock);
	blocked = ctl_blocked;
	for (int i = 0; i < count; i++) {
		tx_release_locked(frames[i].arg);
	}
	k_spin_unlock(&lock, key);
	tx_released((unsigned int)count, blocked);
}

/* The USB link's CPU copy reads the frame's segment through this core's cache. Who filled a PSRAM slot (a thread that
 * sends control bytes, or the spill copy) wrote it back, perhaps on the other core: this core may hold old lines. */
static ALWAYS_INLINE void segment_before_copy(const struct dwmac_tx_frame *frame, uint16_t slot)
{
	if (frame->b2 != NULL && !slot_is_cell(slot)) {
		const uintptr_t start = ROUND_DOWN((uintptr_t)frame->b2, 64U);

		sys_cache_data_invd_range((void *)start, ROUND_UP((uintptr_t)frame->b2 + frame->l2, 64U) - start);
	}
}

/* one frame of the batch: the header stamped, the descriptor of the MAC filled in */
static ALWAYS_INLINE void build_frame(struct dwmac_tx_frame *frame, const struct rt_tx *plan, uint8_t hid)
{
	uint8_t *header = hdr_buf[hid];
	uint16_t slot = NO_SLOT;
	uint64_t sum = 0U;
	uint16_t paylen = 0U;
	uint8_t flags = TF_ACK;
	uint32_t win = (uint32_t)atomic_get(&ext.rcv_wnd);

	if (plan->kind == RT_TX_NEW || plan->kind == RT_TX_RETX) {
		struct rs_slot *meta = &slot_meta[plan->slot];

		slot = plan->slot;
		paylen = plan->len;
		if (plan->kind == RT_TX_NEW && plan->loss && meta->kind == RS_DATA) {
			/* this core never read the slot's last line since its producer wrote it, but be sure */
			const uintptr_t end = (uintptr_t)seg_of(slot) + paylen;
			const uintptr_t first = ROUND_DOWN(end - 1U, 64U) - 64U;

			sys_cache_data_invd_range((void *)first, ROUND_UP(end, 64U) - first);
			if (tf_mark_loss(seg_of(slot), paylen, &meta->sum)) {
				/* the loss bit was set in the cache just now: write the trailer back here, the driver's
				 * second write back is skipped (b2_flushed), and this frame may be dropped and sent
				 * again without passing the driver's flush
				 */
				uintptr_t dirty;
				size_t dirty_bytes;

				tf_trailer_lines((uintptr_t)seg_of(slot), paylen, 64U, &dirty, &dirty_bytes);
				sys_cache_data_flush_range((void *)dirty, dirty_bytes);
			}
		}
		sum = meta->sum;
		flags |= TF_PSH;
	}
	(void)tf_stamp(&tmpl, header, plan->seq, (uint32_t)atomic_get(&ext.rcv_nxt), (uint16_t)MIN(win, 65535U),
		       flags, paylen,
		       sum, ip_id++);
	frame->b1 = header;
	frame->l1 = tmpl.len;
	frame->b2 = slot == NO_SLOT ? NULL : seg_of(slot);
	frame->l2 = paylen;
	frame->b2_flushed = true; /* ring_node, the control writer and the loss mark above wrote the segment back */
	frame->done = tx_done;
	frame->arg = (void *)(uintptr_t)(((uint32_t)hid << 16) | slot);
	frame->stamp = NULL;
}

/* fault injection (`ring drop`): frames the MAC never gets are released as a sent one is; returns what is left */
static unsigned int drop_filter(struct dwmac_tx_frame *frames, unsigned int frame_count)
{
	unsigned int kept = 0U;

	if (drop_inj.permille == 0U) {
		return frame_count;
	}
	for (unsigned int i = 0; i < frame_count; i++) {
		if (rt_drop_hit(&drop_inj)) {
			dropped_frames++;
			tx_done(frames[i].arg);
		} else {
			frames[kept++] = frames[i];
		}
	}
	return kept;
}

/* what the sender thread remembers of the context packets it queued */
struct ctx_progress {
	bool valid;      /* a context went out on this connection */
	uint8_t epoch;   /* the settings generation of the last context */
	int64_t last_ms; /* uptime of the last context */
	uint8_t count;   /* the context packet counter */
};

/* A context packet or nothing, ordered behind the control path's replies (stream.c control()). */
static ALWAYS_INLINE void context_tick(struct radio_state *state, struct ctx_progress *ctx)
{
	static uint32_t words[STREAM_CTX_WORDS];
	static uint8_t frame[4 + STREAM_CTX_WORDS * 4U];
	size_t header_bytes;
	const int64_t now_ms = k_uptime_get();
	bool changed;
	int word_count;

	changed = !ctx->valid || (uint8_t)state->gen != ctx->epoch;
	if (!(changed || atomic_get(&stream_ctx_req) != 0 || now_ms - ctx->last_ms >= STREAM_CTX_PERIOD_MS)) {
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&lock);
	const bool room = pool.free_n[RS_CTL] != 0U;

	k_spin_unlock(&lock, key);
	if (!room) {
		return;
	}
	word_count = stream_context(state, changed, &ctx->count, words, STREAM_CTX_WORDS);
	if (word_count < 0) {
		return;
	}
	/* RFC 6455: the shortest length encoding */
	frame[0] = 0x82U;
	if (word_count * 4 < 126) {
		frame[1] = (uint8_t)(word_count * 4);
		header_bytes = 2U;
	} else {
		frame[1] = 126U;
		frame[2] = (uint8_t)((word_count * 4) >> 8);
		frame[3] = (uint8_t)(word_count * 4);
		header_bytes = 4U;
	}
	memcpy(frame + header_bytes, words, (size_t)word_count * 4U);
	if (ctl_put(frame, header_bytes + (size_t)word_count * 4U, NULL, 0) < 0) {
		return;
	}
	(void)atomic_set(&stream_ctx_req, 0);
	ctx->valid = true;
	ctx->epoch = (uint8_t)state->gen;
	ctx->last_ms = now_ms;
	st.ctxs++;
}

/* the settings and the context under the lock that the control path's replies take. Never waited for: control()
 * holds it across a reply whose send may block on this thread (the control slots are freed here). Busy means a
 * change and its ack are under way: the generation of the pool and the context wait for the next round, the data
 * of the old generation goes on, so no data of new settings overtakes the ack. */
static ALWAYS_INLINE void refresh_settings(struct ctx_progress *ctx, bool *draining)
{
	struct radio_state state;
	k_spinlock_key_t key;

	if (k_mutex_lock(&stream_tx_lock, K_NO_WAIT) != 0) {
		return;
	}
	radio_get(&state);
	key = k_spin_lock(&lock);
	/* checked again under the lock: ring_detach() sets drain before it changes the generation */
	*draining = atomic_get(&drain) != 0;
	if (!*draining && pool.gen != state.gen) {
		rs_set_gen(&pool, state.gen);
	}
	k_spin_unlock(&lock, key);
	if (!*draining) {
		context_tick(&state, ctx);
	}
	k_mutex_unlock(&stream_tx_lock);
}

/* the frames the MAC had no descriptor for */
static ALWAYS_INLINE void release_frames_if_detached(struct dwmac_tx_frame *frames, unsigned int *frame_count)
{
	k_spinlock_key_t key;
	bool gone;

	if (*frame_count == 0U) {
		return;
	}
	key = k_spin_lock(&lock);
	gone = detached;
	k_spin_unlock(&lock, key);
	if (!gone) {
		return;
	}
	/* the stack has the transmit side back: these never go out; release them as a sent frame is */
	atomic_add(&outstanding, (atomic_val_t)*frame_count);
	tx_done_batch(frames, (int)*frame_count);
	*frame_count = 0U;
}

/*
 * The link's calls, with the kind as a constant of the loop that uses them (ring_run()): each sender loop has only its
 * own link's calls in it.
 */
static ALWAYS_INLINE int link_send(const enum ring_link_kind kind, struct dwmac_tx_frame *frames, unsigned int count)
{
#ifdef CONFIG_ZSDR_WEB_RING_NCM
	if (kind == RING_LINK_NCM) {
		const int taken = ring_ncm_send(ncm, frames, count);

		tx_done_batch(frames, taken);
		return taken;
	}
#endif
	return dwmac_send_frames(eth, frames, count);
}

static ALWAYS_INLINE unsigned int link_tx_free(const enum ring_link_kind kind)
{
#ifdef CONFIG_ZSDR_WEB_RING_NCM
	if (kind == RING_LINK_NCM) {
		return usbd_cdc_ncm_tx_free(ncm);
	}
#endif
	return dwmac_tx_free(eth);
}

/* hands the frames to the link, keeps the ones it took no room for; returns how many went out */
static ALWAYS_INLINE int send_frames(const enum ring_link_kind kind, struct dwmac_tx_frame *frames,
				     unsigned int *frame_count)
{
	int sent;

	/* set submitting, then look at hold: ring_hold() sets hold, then looks at submitting, so one of the two sees the other */
	atomic_set(&submitting, 1);
	if (atomic_get(&hold) != 0) {
		atomic_clear(&submitting);
		return 0;
	}
	atomic_add(&outstanding, (atomic_val_t)*frame_count);
	*frame_count = drop_filter(frames, *frame_count);
	sent = *frame_count != 0U ? link_send(kind, frames, *frame_count) : 0;
	if (sent < (int)*frame_count) {
		atomic_sub(&outstanding, (atomic_val_t)(*frame_count - (unsigned int)sent));
		memmove(frames, frames + sent, (*frame_count - (unsigned int)sent) * sizeof(frames[0]));
		st.short_sends++;
	}
	*frame_count -= (unsigned int)sent;
	st.frames += (unsigned int)sent;
	atomic_clear(&submitting);
	return sent;
}

/* the sender gave up on the peer (rt.aborted): log, abort the connection, stop the thread */
static void abort_dead_peer(void)
{
	if (rt.abort_zero_window) {
		LOG_WRN("peer gone: its window stayed shut for %u s with data waiting, abort", RT_ZERO_WINDOW_MS / 1000U);
	} else {
		LOG_WRN("peer gone: abort");
	}
	thread_aborted = true;
	abort_lost_race = net_tcp_ext_abort(conn, -ETIMEDOUT) == -ENOENT;
	atomic_set(&stop, 1);
}

/* The give-up limits, evaluated under the lock; the connection is aborted when the peer is gone. */
static bool peer_gone(void)
{
	const uint32_t now_ms = k_uptime_get_32();
	k_spinlock_key_t key = k_spin_lock(&lock);
	const bool gone = !detached && rt_give_up(&rt, now_ms);

	k_spin_unlock(&lock, key);
	if (gone) {
		abort_dead_peer();
	}
	return gone;
}

/* No progress in the link (the USB bus is suspended, the PC sleeps): rt_poll() is not reached, so the give-up limits
 * are evaluated here, or a dead stream would never end. They need an RTO armed, or the persist timer while the window
 * is shut. So two kinds of stream stay until the bus resumes: one with nothing in flight and nothing probed, and one
 * whose window reopened just before the suspend (its thread wakes every 1 ms until then). A round that sent something
 * made progress: it costs the branch of rt_no_progress(), reads no clock and takes no lock (peer_gone() does both).
 * True: the peer is gone and the connection is aborted. */
static ALWAYS_INLINE bool peer_gone_without_progress(unsigned int room, unsigned int frames_left, bool sent)
{
	return rt_no_progress(room, frames_left, sent) && peer_gone();
}

/* New frames, while the link has room (the MAC's descriptors, the frames of the USB link's NTB) and we have headers; a
 * dead peer aborts the connection. The link's room and the clock are read once: the burst is far shorter than a tick
 * of the timers; the room is an upper bound, the stack's own frames (DHCP, ND, HTTP) can take places before the send.
 * The clock comes second, as the USB link's room can wait for the lock of a send.
 * `sent`: the link took frames earlier in this round, which is progress also when it is full now.
 * True: nothing more to send until an event that gives `wake` (data, an ACK, a finished IN transfer). */
static ALWAYS_INLINE bool build_burst(const enum ring_link_kind kind, struct dwmac_tx_frame *frames,
				      unsigned int *frame_count, bool sent)
{
	const unsigned int room = link_tx_free(kind);
	const uint32_t now_ms = k_uptime_get_32();

	if (peer_gone_without_progress(room, 0U, sent)) {
		return false;
	}
	for (unsigned int burst = 0U; burst < BATCH; burst++) {
		k_spinlock_key_t key;
		struct rt_tx plan;
		uint8_t hid;

		if (room <= burst) {
			st.desc_waits++;
			/* the MAC's descriptors come back without a wake */
			return kind == RING_LINK_NCM && room == 0U;
		}
		key = k_spin_lock(&lock);
		if (hdr_n == 0U || detached) {
			k_spin_unlock(&lock, key);
			break;
		}
		rt_set_rcv(&rt, (uint32_t)atomic_get(&ext.rcv_nxt), (uint16_t)atomic_get(&ext.rcv_wnd));
		rt_poll(&rt, now_ms, &plan);
		/* published before the frame can reach the link */
		atomic_set(&ext.snd_nxt, (atomic_val_t)rt.nxt);
		hid = plan.kind == RT_TX_NONE || plan.kind == RT_TX_ABORT ? 0U : hdr_free[--hdr_n];
		k_spin_unlock(&lock, key);
		if (plan.kind == RT_TX_NONE) {
			return true;
		}
		if (plan.kind == RT_TX_ABORT) {
			abort_dead_peer();
			break;
		}
		build_frame(&frames[*frame_count], &plan, hid);
		if (kind == RING_LINK_NCM) {
			segment_before_copy(&frames[*frame_count], plan.slot);
		}
		(*frame_count)++;
	}
	return false;
}

/* room in the control slots again: the blocked send may go on (without our lock, the stack's comes first). Returns the
 * wait the timers allow, in ms; idle is set when nothing is unacknowledged and no control bytes wait. */
static ALWAYS_INLINE uint32_t close_round(unsigned int frame_count, bool *idle)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	const bool ctl_unblocked = ctl_blocked && pool.free_n[RS_CTL] != 0U;
	uint32_t wait_ms;

	if (ctl_unblocked) {
		ctl_blocked = false;
	}
	/*
	 * the slots of the ACKs that came since the last rt_poll(): back to the pool also when no frame could be built
	 */
	rt_reap(&rt);
	*idle = rt.cnt == 0U && rt.done == 0U && pool.ctl_n == 0U && frame_count == 0U && atomic_get(&outstanding) == 0;
	clk_cyc = k_cycle_get_32();
	clk_ms = k_uptime_get_32();
	wait_ms = rt_wait_ms(&rt, clk_ms);
	k_spin_unlock(&lock, key);
	if (ctl_unblocked) {
		net_tcp_ext_tx_ready(conn);
	}
	return wait_ms;
}

/* returns the receive buffers the interrupt claimed with the ACKs (any thread; the list is the interrupt's, so under
 * the lock) */
static void rx_spent_release(void)
{
	sys_slist_t mine;
	sys_snode_t *node;
	k_spinlock_key_t key = k_spin_lock(&lock);

	mine = rx_spent;
	sys_slist_init(&rx_spent);
	k_spin_unlock(&lock, key);
	while ((node = sys_slist_get(&mine)) != NULL) {
		struct net_buf *buf = CONTAINER_OF(node, struct net_buf, node);

		net_buf_unref(buf);
	}
}

/* the sender loop of one link; the thread entries below give it the kind as a constant */
static ALWAYS_INLINE void ring_run(const enum ring_link_kind kind)
{
	static struct dwmac_tx_frame frames[BATCH]; /* one sender thread at a time */
	unsigned int frame_count = 0U;
	struct ctx_progress ctx = {0};

	while (atomic_get(&stop) == 0 && atomic_get(&closed) == 0) {
		bool draining = atomic_get(&drain) != 0;
		bool did = false;
		bool starved = false;
		bool idle;
		uint32_t wait_ms;

		if (draining && k_uptime_get() >= drain_until) {
			break;
		}
		rx_spent_release();
		refresh_settings(&ctx, &draining);
		release_frames_if_detached(frames, &frame_count);
		if (frame_count != 0U) {
			did = send_frames(kind, frames, &frame_count) > 0;
		}
		while (frame_count == 0U) {
			starved = build_burst(kind, frames, &frame_count, did);
			if (frame_count == 0U) {
				break;
			}
			did = send_frames(kind, frames, &frame_count) > 0 || did;
			if (starved) {
				break;
			}
		}
		/* the room was checked in build_burst(); with frames left only "nothing sent" counts */
		if (peer_gone_without_progress(1U, frame_count, did)) {
			break;
		}
		wait_ms = close_round(frame_count, &idle);
		if (draining && idle) {
			break;
		}
		if (!did || (starved && frame_count == 0U)) {
			/*
			 * at least 1 ms: wait is 0 while something is due that this round could not send (no descriptor
			 * or header)
			 */
			const uint32_t sleep_ms = frame_count != 0U ? 1U : MIN(wait_ms, POLL_MS);

			(void)k_sem_take(&wake, K_MSEC(MAX(sleep_ms, 1U)));
		}
	}
}

WS_SEND_FN(ring_entry) static void ring_entry(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	ring_run(RING_LINK_DWMAC);
}

#ifdef CONFIG_ZSDR_WEB_RING_NCM
WS_SEND_FN(ring_entry_ncm) static void ring_entry_ncm(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	ring_run(RING_LINK_NCM);
}
#endif

/* ---- attach and detach ---- */

int ring_hold(bool engage, void *user)
{
	ARG_UNUSED(user);
	if (!engage) {
		if (atomic_dec(&hold) == 1) {
			k_sem_give(&wake);
		}
		return 0;
	}
	/* count first, then look at submitting; send_frames() sets submitting, then looks at hold: one sees the other */
	atomic_inc(&hold);
	for (unsigned int microseconds = 0U; microseconds < RING_HOLD_MAX_MS * 1000U; microseconds += 50U) {
		if (atomic_get(&submitting) == 0 && atomic_get(&outstanding) == 0) {
			return 0;
		}
		k_usleep(50);
	}
	/* not held: the caller does not release it (the library never calls ring_hold(false) after a failure) */
	if (atomic_dec(&hold) == 1) {
		k_sem_give(&wake);
	}
	return -EBUSY;
}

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
	struct websocket_context *ws_context = zvfs_get_fd_obj(ws_sock, NULL, 0);

	if (ws_context == NULL || ws_context->real_sock < 0) {
		return NULL;
	}
	return zvfs_get_fd_obj(ws_context->real_sock, NULL, 0);
}

/* the connection is free to take and has a net_context; sets conn */
static int find_attachable_connection(int ws_sock)
{
	if (eth == NULL && ncm == NULL) {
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
	return 0;
}

static void reset_attach_state(void)
{
	rx_spent_release();
	rs_init_spill(&pool, slot_meta, NPOOL, NSPILL, NCTL);
	rs_set_gen(&pool, radio_gen());
	hdr_n = 0U;
	for (unsigned int i = 0; i < NHDR; i++) {
		hdr_put((uint8_t)i);
	}
	atomic_clear(&isr_armed);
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
	abort_lost_race = false;
	memset(&ext, 0, sizeof(ext));
	ext.ops = &ops;
}

/* the 101 response may be unacknowledged still: -EBUSY for a moment */
static int attach_to_stack(struct net_tcp_ext_info *info)
{
	int ret = -EBUSY;

	for (int i = 0; i < 100; i++) {
		ret = net_tcp_ext_attach(conn, &ext, info);
		if (ret != -EBUSY) {
			break;
		}
		k_msleep(10);
	}
	return ret;
}

struct tcp_endpoints {
	const uint8_t *src_ip, *dst_ip;
	uint16_t sport, dport;
};

static struct tcp_endpoints read_endpoints(const struct net_tcp_ext_info *info, bool is_v6)
{
	struct tcp_endpoints endpoints;

	if (is_v6) {
		const struct net_sockaddr_in6 *local = (const struct net_sockaddr_in6 *)&info->local;
		const struct net_sockaddr_in6 *remote = (const struct net_sockaddr_in6 *)&info->remote;

		endpoints.src_ip = local->sin6_addr.s6_addr;
		endpoints.dst_ip = remote->sin6_addr.s6_addr;
		endpoints.sport = net_ntohs(local->sin6_port);
		endpoints.dport = net_ntohs(remote->sin6_port);
	} else {
		const struct net_sockaddr_in *local = (const struct net_sockaddr_in *)&info->local;
		const struct net_sockaddr_in *remote = (const struct net_sockaddr_in *)&info->remote;

		endpoints.src_ip = local->sin_addr.s4_addr;
		endpoints.dst_ip = remote->sin_addr.s4_addr;
		endpoints.sport = net_ntohs(local->sin_port);
		endpoints.dport = net_ntohs(remote->sin_port);
	}
	return endpoints;
}

/* the sender and the ISR ACK path go live under the lock; an ACK that came before rt was ready is applied */
static void arm_sender(const struct net_tcp_ext_info *info, const struct tcp_endpoints *endpoints, bool is_v6)
{
	k_spinlock_key_t key = k_spin_lock(&lock);

	rt_init(&rt, &rs_rt_ops, &pool, (uint32_t)atomic_get(&ext.snd_nxt), info->peer_win,
		(uint32_t)atomic_get(&ext.rcv_nxt), info->sack_perm, k_uptime_get_32());
	clk_cyc = k_cycle_get_32();
	clk_ms = k_uptime_get_32();
	rt_ready = true;
	rt_inited = true;
	apc = (struct ap_conn){.v6 = is_v6, .local_port = endpoints->sport, .remote_port = endpoints->dport};
	memcpy(apc.local_ip, endpoints->src_ip, is_v6 ? 16U : 4U);
	memcpy(apc.remote_ip, endpoints->dst_ip, is_v6 ? 16U : 4U);
	ap_conn_seal(&apc);
	memset(&isr_st, 0, sizeof(isr_st));
	atomic_set(&isr_armed, 1);
	if (pend_valid) {
		pend_valid = false;
		if (!detached) {
			(void)rt_ack_in(&rt, &pend_ack, k_uptime_get_32());
			atomic_set(&ext.snd_una, (atomic_val_t)rt.una);
		}
	}
	k_spin_unlock(&lock, key);
}

static void start_sender_thread(const enum ring_link_kind kind)
{
	k_thread_entry_t entry = ring_entry;

#ifdef CONFIG_ZSDR_WEB_RING_NCM
	if (kind == RING_LINK_NCM) {
		entry = ring_entry_ncm;
	}
#endif
	atomic_set(&is_active, 1);
	thread_started = true;
	k_thread_create(&thread, stack, K_THREAD_STACK_SIZEOF(stack), entry, NULL, NULL, NULL,
			K_PRIO_PREEMPT(PRIO), 0,
			K_FOREVER);
	k_thread_name_set(&thread, "ws_ring");
	int cpu = 0;

	if (IS_ENABLED(CONFIG_ZSDR_WEB_RING_NCM_CPU1) && kind == RING_LINK_NCM) {
		cpu = 1;
	}
	(void)k_thread_cpu_pin(&thread, cpu);
	k_thread_start(&thread);
}

int ring_attach(int ws_sock)
{
	struct net_tcp_ext_info info;
	struct tcp_endpoints endpoints;
	uint8_t peer_mac[6];
	struct net_linkaddr *lladdr;
	bool is_v6;
	enum ring_link_kind kind;
	int ret = find_attachable_connection(ws_sock);

	if (ret != 0) {
		return ret;
	}
	reset_attach_state();
	ret = attach_to_stack(&info);
	if (ret != 0) {
		LOG_INF("no ring sender: attach %d", ret);
		return ret;
	}
	is_v6 = info.remote.ss_family == NET_AF_INET6;
	endpoints = read_endpoints(&info, is_v6);
	kind = ring_link_pick(net_if_get_device(info.iface), eth, ncm);
	lladdr = net_if_get_link_addr(info.iface);
	if (info.mss < MSS_MIN || lladdr == NULL || lladdr->len != 6U ||
	    !peer_find(endpoints.dst_ip, is_v6, peer_mac) ||
	    kind == RING_LINK_NONE) {
		LOG_INF("no ring sender: mss %u, peer mac %s", info.mss, lladdr == NULL ? "?" : "unknown");
		/* nothing was sent: hand the connection back as it was */
		(void)net_tcp_ext_detach(conn, info.peer_win);
		return -ENOTSUP;
	}
	tf_tmpl_init(&tmpl, peer_mac, lladdr->addr, is_v6, endpoints.src_ip, endpoints.dst_ip, endpoints.sport,
		     endpoints.dport);
	ip_id = (uint16_t)(k_cycle_get_32() & 0xffffU);
	memset(&st, 0, sizeof(st));
	dropped_frames = 0U; /* the drop rate stays: `ring drop` is set before a client connects */
	arm_sender(&info, &endpoints, is_v6);
	start_sender_thread(kind);
	LOG_INF("ring sender: %s, mss %u, peer window %u, sack %d, %s", kind == RING_LINK_NCM ? "USB" : "Ethernet",
		info.mss, info.peer_win, info.sack_perm, is_v6 ? "IPv6" : "IPv4");
	return 0;
}

static void print_stats(void)
{
	LOG_INF(
		"ring: frames %u new %u retx %u (fast %u sack %u rto %u partial %u) probe %u acks %u dup %u old %u high %u "
		"rtos %u | slots stale %u dropped_oldest %u losses %u | spill %u cancelled %u | node drops %u stale %u | desc waits %u short %u ctl full %u ctx %u",
		st.frames, rt.st.tx_new, rt.st.tx_retx, rt.st.retx_fast, rt.st.retx_sack, rt.st.retx_rto,
		rt.st.retx_partial, rt.st.tx_probe, rt.st.acks, rt.st.dupacks, rt.st.old_acks, rt.st.high_acks,
		rt.st.rtos, pool.stale, pool.dropped_oldest, pool.losses, pool.spilled, pool.spill_cancelled,
		st.node_drops, st.node_stale, st.desc_waits, st.short_sends, st.ctl_full, st.ctxs);
}

/*
 * The stack calls detaching() and closed() of a connection that closes by itself (peer FIN, reset) outside its own
 * lock, after it took the extension away from the connection: net_tcp_ext_detach() cannot reach it any more
 * (-ENOENT) and the stack has no barrier that waits for a callback in flight. The callback sets `closed` as its last
 * step, so this waits for the flag, bounded, and then for the return path of the callback.
 * -EBUSY when the flag does not come: the callback may still run, so the module must not be freed.
 */
static int wait_stack_callbacks(bool stack_closing)
{
	int waited_ms = 0;

	if (!stack_closing) {
		return 0;
	}
	while (atomic_get(&closed) == 0 && waited_ms < CLOSED_WAIT_MS) {
		k_msleep(1);
		waited_ms++;
	}
	if (atomic_get(&closed) == 0) {
		return -EBUSY;
	}
	k_msleep(CLOSED_SETTLE_MS);
	return 0;
}

/* The end of ring_detach(): the session ends, unless the stack's callback may still run (then a retry waits again). */
static int detach_finish(int callbacks_ret)
{
	print_stats();
	if (callbacks_ret != 0) {
		LOG_ERR("ring: the stack's closed callback did not come");
		thread_started = true; /* a retry goes through the join (the thread is gone) and waits again */
		atomic_clear(&detach_busy);
		return callbacks_ret;
	}
	atomic_set(&is_active, 0);
	atomic_clear(&detach_busy);
	return 0;
}

/*
 * 0 when the connection is handed back or gone, -EBUSY when the ring thread does not end: a second thread must not
 * run this at the same time, the first one has not finished (nor may the caller free the module).
 */
int ring_detach(void)
{
	bool by_stack;
	bool closing = false;
	int callbacks_ret;
	uint16_t wnd;

	if (atomic_get(&is_active) == 0 || !thread_started) {
		return 0;
	}
	if (!atomic_cas(&detach_busy, 0, 1)) {
		return -EBUSY;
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
	if (k_thread_join(&thread, K_MSEC(RING_DRAIN_JOIN_MS)) != 0) {
		atomic_set(&stop, 1);
		k_sem_give(&wake);
		if (k_thread_join(&thread, K_MSEC(FORCE_JOIN_MS)) != 0) {
			LOG_ERR("ring: the sender thread does not end");
			atomic_clear(&detach_busy);
			return -EBUSY;
		}
	}
	thread_started = false;
	by_stack = atomic_get(&closed) != 0 || thread_aborted;
	{
		k_spinlock_key_t key = k_spin_lock(&lock);

		closing = detached || atomic_get(&closed) != 0 || abort_lost_race;
		by_stack = by_stack || detached;
		k_spin_unlock(&lock, key);
	}
	{
		/* the stack needs the ACKs from here on: the interrupt lets them pass before the ext is detached */
		k_spinlock_key_t key = k_spin_lock(&lock);

		atomic_clear(&isr_armed);
		rt_ready = false;
		wnd = (uint16_t)MIN(rt.wnd, 65535U);
		k_spin_unlock(&lock, key);
	}
	rx_spent_release(); /* the interrupt claims no more from here on (rt_ready is off): the last ones */
	if (!by_stack) {
		/*
		 * una == nxt: the stack goes on at snd_nxt (the FIN of the close); else the peer is not keeping up:
		 * reset
		 */
		const int detach_ret = net_tcp_ext_detach(conn, wnd);

		/* -ENOENT: the stack took the extension away first, its closed callback may be in flight */
		closing = closing || detach_ret == -ENOENT;
		if (detach_ret != 0 && !closing) {
			/* -ENOENT again: the stack took it between the two calls, the closed callback is in flight */
			closing = net_tcp_ext_abort(conn, -ECONNABORTED) == -ENOENT;
		}
	}
	callbacks_ret = wait_stack_callbacks(closing);
	/* a peer that did not acknowledge everything (reset): its segments count as acknowledged, the slots go back */
	if (rt_inited) {
		const k_spinlock_key_t key = k_spin_lock(&lock);

		rt_flush(&rt);
		k_spin_unlock(&lock, key);
	}
	return detach_finish(callbacks_ret);
}

/*
 * The hook of the MAC's receive interrupt and the completions of the frames in the MAC's queue are code of this
 * module: both must be gone before it is freed. dwmac_rx_hook_set(NULL) waits for an interrupt that runs the hook.
 */
int ring_stop(void)
{
	int waited_ms = 0;

	if (ring_detach() != 0 || atomic_get(&is_active) != 0) {
		return -EBUSY;
	}
	if (eth != NULL) {
		(void)dwmac_rx_hook_set(eth, NULL, NULL, NULL);
		eth = NULL;
	}
#ifdef CONFIG_ZSDR_WEB_RING_NCM
	if (ncm != NULL) {
		(void)usbd_cdc_ncm_fast_set(ncm, NULL, NULL, NULL);
		ncm = NULL;
	}
#endif
	atomic_clear(&isr_armed);
	rx_spent_release();
	while (atomic_get(&outstanding) != 0 && waited_ms < STOP_FRAMES_MS) {
		k_msleep(5);
		waited_ms += 5;
	}
	if (atomic_get(&outstanding) != 0) {
		LOG_ERR("ring: %d frames still in the MAC's queue", (int)atomic_get(&outstanding));
		return -EBUSY;
	}
	return 0;
}

/* ---- the producer ---- */

void ring_run_start(const struct radio_state *state, uint64_t boot_index, uint64_t ring_index)
{
	if (!pack_init) {
		ws_pack_init(&pack, 1U);
		pack_init = true;
	}
	run_offset = boot_index - ring_index;
	ws_pack_run(&pack, state->rate_sps, boot_index, have_last_run && last_run_gen == state->gen);
	last_run_gen = state->gen;
	have_last_run = true;
	cur_gen = state->gen;
	run_ready = true;
}

void ring_run_end(void)
{
	run_ready = false;
}

/* The cells of acknowledged segments go back to the pool here too, not only in the ring thread's close_round(): at 40
 * MS/s the radio core otherwise drops a node, or copies a cell to PSRAM, while freed cells wait for the other core. */
static void reap_acked_cells(void)
{
	k_spinlock_key_t key = k_spin_lock(&lock);

	if (rt_ready) {
		rt_reap(&rt);
	}
	k_spin_unlock(&lock, key);
}

/*
 * Under ACK pressure the cells run out: a sent segment that no ACK covers yet moves to a PSRAM spill slot, which frees
 * its cell (the pack stays in internal RAM, the copy is paid only now). The copy runs outside the lock with the cell
 * held; the sender's window then names the spill slot. The write back makes the copy readable for a retransmission
 * by the MAC (frame->b2_flushed). Runs on the radio core. In an overload (the link is slower than the radio) the
 * copies are left out (rs_spill_helps()): they only take CPU time from the sender, and the next node waits as well.
 * The USB sender runs on CPU0 by default; with ZSDR_WEB_RING_NCM_CPU1 it shares the radio core's CPU1.
 */
static void spill_cells_for_node(void)
{
	const uint32_t since_drop_ms = k_uptime_get_32() - last_drop_ms;

	for (;;) {
		struct rs_spill job;
		k_spinlock_key_t key = k_spin_lock(&lock);
		/* only on an attached connection: a reset (find_attachable_connection()) never meets a held cell */
		const bool picked = rt_ready && pool.free_n[RS_DATA] < PER_NODE &&
				    rs_spill_helps(&pool, since_drop_ms) && rs_spill_pick(&pool, &rt, &job);

		if (picked) {
			atomic_inc(&outstanding); /* the hold counts like a frame of the MAC: attach waits for it */
		}
		k_spin_unlock(&lock, key);
		if (!picked) {
			return;
		}
		memcpy(seg_of(job.to), seg_of(job.from), slot_meta[job.from].len);
		sys_cache_data_flush_range(seg_of(job.to), slot_meta[job.from].len);
		key = k_spin_lock(&lock);
		if (rt_retarget(&rt, job.from, job.to)) {
			rs_spill_commit(&pool, &job);
		} else {
			rs_spill_cancel(&pool, &job);
		}
		k_spin_unlock(&lock, key);
		atomic_dec(&outstanding);
	}
}

void ring_node(const uint8_t *payload, uint64_t index, bool (*valid)(void *arg), void *arg)
{
	const uint64_t step = PKT_SAMPLE / vrt_bytes_per_sample(pack.rate);
	uint16_t id[PER_NODE];
	uint64_t sum[PER_NODE];
	struct ws_pack save;
	k_spinlock_key_t key;
	unsigned int k;

	if (!run_ready) {
		return;
	}
	if (pool.free_n[RS_DATA] < PER_NODE) { /* unlocked peek: the helpers decide under the lock */
		reap_acked_cells();
		if (NSPILL != 0U) {
			spill_cells_for_node();
		}
	}
	key = k_spin_lock(&lock);
	if (pool.free_n[RS_DATA] < PER_NODE) {
		/*
		 * the link is slower than the radio: the node is dropped before it is packed (the next packet carries
		 * the loss bit)
		 */
		k_spin_unlock(&lock, key);
		st.node_drops++;
		if (NSPILL != 0U) {
			last_drop_ms = k_uptime_get_32();
		}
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
		/* a node is one WebSocket message of PER_NODE fragments, each with its own 0x7e + length header */
		const uint8_t wsh[4] = {rs_ws_byte0(k, PER_NODE), 0x7eU, PKT_BYTES >> 8, PKT_BYTES & 0xffU};
		size_t len = sizeof(wsh);
		uint64_t psum = 0U;

		memcpy(seg, wsh, sizeof(wsh));
		if (ws_pack_add_sum(&pack, seg, &len, payload + k * PKT_SAMPLE, PKT_SAMPLE,
				    index + run_offset + k * step,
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
		sum[k] = psum + (((uint32_t)wsh[0] << 8) | wsh[1]) + PKT_BYTES; /* the header's words */
		if (!IS_ENABLED(CONFIG_ZSDR_WEB_STAGING)) {
			sys_cache_data_flush_range(seg, SEG_BYTES);
		}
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
		rs_ready_node(&pool, id[k], SEG_BYTES, sum[k], cur_gen, ++prod_seq, k + 1U < PER_NODE);
	}
	k_spin_unlock(&lock, key);
	k_sem_give(&wake);
}

/* ---- shell ---- */

static void print_isr(const struct shell *sh)
{
	const uint32_t cycles_per_sec = sys_clock_hw_cycles_per_sec();
	struct isr_stats isr_copy;
	k_spinlock_key_t key = k_spin_lock(&lock);
	uint32_t avg;

	isr_copy = isr_st;
	k_spin_unlock(&lock, key);
	avg = isr_copy.cyc_n != 0U ? (uint32_t)(isr_copy.cyc_sum / isr_copy.cyc_n) : 0U;

	shell_print(sh, "isr ack %s%s: claimed %u, rejected tuple %u flags %u seq %u csum %u state %u",
		    isr_on ? "on" : "off",
		    IS_ENABLED(CONFIG_ZSDR_WEB_RING_ISR_ACK) ? "" : " (not built)",
		    isr_copy.claimed, isr_copy.rej_tuple, isr_copy.rej_flags,
		    isr_copy.rej_seq, isr_copy.rej_csum, isr_copy.rej_state);
	shell_print(sh, "isr ack time per timed ACK (1 in %u): max %u cycles (%u ns), avg %u cycles (%u ns), %u Hz",
		    ISR_TIME_EVERY, isr_copy.cyc_max,
		    (uint32_t)((uint64_t)isr_copy.cyc_max * 1000000000ULL / cycles_per_sec), avg,
		    (uint32_t)((uint64_t)avg * 1000000000ULL / cycles_per_sec), cycles_per_sec);
}

static int cmd_ring(const struct shell *sh, size_t argc, char **argv)
{
	if (argc >= 2 && strcmp(argv[1], "israck") == 0) {
		if (argc >= 3) {
			isr_on = strcmp(argv[2], "on") == 0;
			rx_spent_release();
		}
		print_isr(sh);
		return 0;
	}
	if (argc >= 2 && strcmp(argv[1], "drop") == 0) {
		if (argc >= 3) {
			rt_drop_set(&drop_inj, (uint32_t)strtoul(argv[2], NULL, 10));
		}
		shell_print(sh, "ring drop %u permille, dropped %u", drop_inj.permille, dropped_frames);
		return 0;
	}
	if (!rt_inited) {
		shell_print(sh, "ring not attached");
		return 0;
	}
	shell_print(sh, "ring %s, free cells %u, free spill slots %u, inflight %u B, headers free %u, MAC frames %d",
		    ring_active() ? "on" : "off", (unsigned int)pool.free_n[RS_DATA],
		    (unsigned int)pool.free_n[RS_SPILL],
		    (unsigned int)rt_inflight_bytes(&rt), hdr_n, (int)atomic_get(&outstanding));
	shell_print(sh, "pie %s, %u packets copied with it", ws_pack_pie_active() ? "on (self-check passed)" : "off",
		    ws_pack_pie_packets());
	print_isr(sh);
	if (ring_active()) {
		print_stats();
	}
	return 0;
}

SHELL_CMD_REGISTER(ring, NULL, "ring sender counters; ring israck [on|off]; ring drop [permille]", cmd_ring);
