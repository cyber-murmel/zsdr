/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The ring sender's TCP state machine and its slot pool: pure C, no Zephyr, no locks. The caller serialises all
 * calls on one object (the ring spinlock) and brings the time (now_ms, a wrapping 32 bit millisecond clock), the
 * slots and the transmission:
 *
 *   rt_ack_in()  an ACK arrived (ISR fast path or the stack's hook, in any order)
 *   rt_poll()    what to send now: new data, a retransmission or a window probe; the caller stamps the headers
 *                (tcpframe.h), sends the frame and calls rs_tx_begin()/rs_tx_done() around the MAC
 *   rt_wait_ms() how long the sender may sleep
 *
 * The caller of rt_poll() does NOT call rs_tx_begin() for NEW and RETX (rt_poll did, through rt_ops.tx_begin); it
 * calls rs_tx_done() once per such frame when the MAC is done with it (or when the frame was not queued).
 *
 * struct rs_pool (about 1.5 KB) and struct rt (about 0.6 KB) and the slot metadata sit in internal RAM in the glue,
 * the payload slots in PSRAM or (WEBSDR_STAGING) in cells of internal RAM.
 *
 * All sequence compares are (int32_t)(a - b).
 */
#ifndef WEBSDR_RING_TCP_H_
#define WEBSDR_RING_TCP_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct rt;

/* ---- the slot pool ---- */

/* The staging build holds cells + spill slots + control slots (at most 44 + 192 + 4), the PSRAM build 252 data slots +
 * 4 control. RS_MAX_SLOTS fits a slot id in a byte (struct rt_seg). RS_MAX_DATA: the data slots (cells), the length of
 * their free stack and ready FIFO; RS_MAX_CTL: the same for control slots. RS_MAX_SPILL: the spill slots the pool can
 * hold (the unit test of a build without the config sets it). */
#ifdef CONFIG_WEBSDR_STAGING
#define RS_MAX_SLOTS 240U
#ifndef RS_MAX_DATA /* the unit test of the shipped pool sets it */
#define RS_MAX_DATA  CONFIG_WEBSDR_STAGING_CELLS
#endif
#ifdef CONFIG_WEBSDR_SPILL
#define RS_MAX_SPILL CONFIG_WEBSDR_SPILL_SLOTS
#else
#define RS_MAX_SPILL 0U
#endif
#else
#define RS_MAX_SLOTS 256U
#define RS_MAX_DATA  RS_MAX_SLOTS
#ifndef RS_MAX_SPILL
#define RS_MAX_SPILL 0U
#endif
#endif
#define RS_MAX_CTL 8U


enum rs_state {
	RS_FREE,
	RS_TAKEN, /* the producer fills it */
	RS_READY, /* filled, not sent yet */
	RS_SENT,  /* sent at least once, not acknowledged */
	RS_ACKED, /* acknowledged, the MAC still reads it */
};

enum rs_kind {
	RS_DATA,
	RS_CTL, /* a context packet or a reply of the control path */
	RS_SPILL, /* a PSRAM slot only for the copy of a sent segment (rs_spill_pick()), never given to the producer */
	RS_KINDS,
};

/* 16 bytes: the slots of the spill pool are many. The sum is the ones complement sum of at most 64 KB, it fits 32 bits. */
struct rs_slot {
	uint32_t sum;
	uint32_t gen;
	uint32_t prod_seq;
	uint16_t len;
	uint8_t tx_pending; /* frames of this slot the MAC holds */
	uint8_t kind : 2;
	uint8_t state : 3;
	uint8_t more : 1; /* data slot: a further segment of the same node (one WebSocket message) follows */
};

struct rs_item {
	uint16_t slot;
	uint16_t len;
	bool loss; /* samples were dropped before this one: tf_mark_loss() it before the first transmission */
};

struct rs_pool {
	struct rs_slot *s;
	uint16_t n;    /* all slots, the last nctl are for control */
	uint16_t nctl; /* control slots */
	uint16_t free_n[RS_KINDS];
	uint8_t free_data[RS_MAX_DATA]; /* stacks of free ids of the data, control and spill kinds */
	uint8_t free_ctl[RS_MAX_CTL];
	uint8_t free_spill[RS_MAX_SPILL];
	uint16_t rd_head, rd_n;  /* FIFO of ready data slots */
	uint8_t rd[RS_MAX_DATA];
	uint16_t ctl_head, ctl_n; /* FIFO of ready control slots */
	uint8_t ctl[RS_MAX_CTL];
	uint32_t gen;      /* the generation the producer's slots must have */
	bool node_open;    /* a segment with `more` went out, the node's last has not: nothing else may be sent between */
	bool have_prod;    /* last_prod is valid */
	uint32_t last_prod; /* prod_seq of the last data slot handed out */
	/* counters */
	uint32_t dropped_oldest; /* unsent slots given up to a producer that found none free */
	uint32_t stale;          /* unsent slots recycled for their generation */
	uint32_t losses;         /* loss indications handed out */
	uint32_t spilled;        /* sent segments moved from a cell to a spill slot */
	uint32_t spill_cancelled; /* a spill whose segment was acknowledged while it was copied */
};

/** A segment that moves from `from` (a data slot the MAC no longer reads) to `to` (a spill slot). */
struct rs_spill {
	uint16_t from, to;
};

void rs_init(struct rs_pool *pool, struct rs_slot *slots, uint16_t slot_count, uint16_t nctl);

/** As rs_init(), the `nspill` slots before the control slots are spill slots (ids: data, spill, control). */
void rs_init_spill(struct rs_pool *pool, struct rs_slot *slots, uint16_t slot_count, uint16_t nspill, uint16_t nctl);

/** A new run (a setting changed): slots of other generations are recycled unsent; no loss is shown across it. */
void rs_set_gen(struct rs_pool *pool, uint32_t gen);

/** A data slot for the producer: a free one, else the oldest unsent (counted), else -1 (all in flight). The unsent
 * case may cut a node: the app never reaches it (ring_node() takes a node's slots only when enough are free). */
int rs_take(struct rs_pool *pool);

/** The producer filled the slot: `len` payload bytes, their sum, the generation and a count of its packets. */
void rs_ready(struct rs_pool *pool, uint16_t id, uint16_t len, uint32_t sum, uint32_t gen, uint32_t prod_seq);

/** As rs_ready() for a segment of a node: `more` is set on all but the node's last. The node goes out whole and
 * uninterrupted (rs_peek() serves no control slot and drops no stale slot between its segments). */
void rs_ready_node(struct rs_pool *pool, uint16_t id, uint16_t len, uint32_t sum, uint32_t gen, uint32_t prod_seq,
		   bool more);

/** The first byte of the WebSocket frame header of segment `k` of a node of `n` segments, sent as one message
 * fragmented by RFC 6455: binary (FIN=0), continuations (FIN=0), the last continuation (FIN=1). */
static inline uint8_t rs_ws_byte0(unsigned int k, unsigned int n)
{
	return (uint8_t)((k == 0U ? 0x02U : 0x00U) | (k + 1U == n ? 0x80U : 0x00U));
}

/** A control slot, or -1. */
int rs_ctl_take(struct rs_pool *pool);
void rs_ctl_ready(struct rs_pool *pool, uint16_t id, uint16_t len, uint32_t sum);

/** A taken slot that is not used after all. */
void rs_put_back(struct rs_pool *pool, uint16_t id);

/** The next slot to send (control before data, stale generations are recycled on the way), or false. While a node is
 * open only its next data slot is served, stale or not: all slots of a node share one generation, so a stale head
 * means a stale node, which is dropped whole. */
bool rs_peek(struct rs_pool *pool, struct rs_item *item);

/** The item rs_peek() showed goes on the wire: it is in flight now. */
void rs_pop(struct rs_pool *pool);

/** The slot is acknowledged: free it once the MAC is done with it. */
void rs_acked(struct rs_pool *pool, uint16_t id);

/** A frame of the slot goes to the MAC / the MAC is done with one. */
void rs_tx_begin(struct rs_pool *pool, uint16_t id);
void rs_tx_done(struct rs_pool *pool, uint16_t id);

/** Free all unsent slots; sent ones follow as they are acknowledged or by rs_acked(). */
void rs_drop_unsent(struct rs_pool *pool);

/**
 * Starts moving the newest sent data slot, that the MAC no longer reads and no ACK covers yet, to a free spill slot:
 * true with `job` set, false when there is none or no spill slot is free. The caller copies the segment to the spill
 * slot (the data slot is held meanwhile) and calls rs_spill_commit() or rs_spill_cancel(). A segment the peer SACKed
 * in `window` is not picked: its cumulative ACK is due.
 */
bool rs_spill_pick(struct rs_pool *pool, const struct rt *window, struct rs_spill *job);

/** The segment is in the spill slot: it takes over the identity (length, sum, generation, sequence) of the data slot,
 * which is freed as soon as the MAC is done with it. */
void rs_spill_commit(struct rs_pool *pool, const struct rs_spill *job);

/** The copy is not needed (the segment was acknowledged meanwhile): the spill slot is free again. */
void rs_spill_cancel(struct rs_pool *pool, const struct rs_spill *job);

unsigned int rs_free_count(const struct rs_pool *pool);

/** The window segment in `slot` is SACKed (false when it is not in the window). */
bool rt_slot_sacked(const struct rt *sender, uint16_t slot);

/* ---- the sender ---- */

#define RT_MAX_INFLIGHT 192U /* 2.4 ms of a 40 MS/s stream (80 MB/s) */
#define RT_RTO_MIN_MS   100U
#define RT_RTO_MAX_MS   2000U
#define RT_RTO_INIT_MS  200U
#define RT_PERSIST_MAX_MS 60000U
#define RT_MAX_RTOS     8U
#define RT_STALL_MS     10000U

/** The ACK of the peer as the stack's hook shows it (struct net_tcp_ext_ack of tcp_ext_tx.h, the same fields). */
struct rt_ack {
	uint32_t seq, ack;
	uint16_t win, len;
	uint8_t flags, nsack;
	uint32_t sack[4][2]; /* [left, right) of each block */
};

#define RT_FIN 0x01U
#define RT_SYN 0x02U
#define RT_RST 0x04U

/** Where the data come from and where acknowledged slots go (the pool in the real thing). */
struct rt_ops {
	bool (*peek)(void *user, struct rs_item *it);
	void (*pop)(void *user);
	void (*release)(void *user, uint16_t slot);
	/** rt_poll() takes the transmit reference of a slot before it returns NEW or RETX (rs_tx_begin()): a release
	 * by rt_ack_in() or rt_flush() after that frees the slot only when the caller's rs_tx_done() ran. */
	void (*tx_begin)(void *user, uint16_t slot);
};

/** The pool as the source of a sender: user is the struct rs_pool. */
extern const struct rt_ops rs_rt_ops;

/* a segment's flags */
#define RTS_SACKED 0x01U
#define RTS_RETX   0x02U /* retransmitted since the last loss mark */
#define RTS_LOST   0x04U /* to retransmit */

struct rt_seg {
	uint32_t seq;
	uint16_t len;
	uint8_t slot; /* a pool slot id (RS_MAX_SLOTS <= 256) */
	uint8_t flags;
};

/* The counters the ACK path bumps come first: they share a cache line with the sender's hot state (struct rt). */
struct rt_stats {
	uint32_t acks, dupacks, old_acks, high_acks, window_updates;
	uint32_t tx_new, tx_retx, tx_probe;
	uint32_t retx_fast, retx_sack, retx_rto, retx_partial;
	uint32_t bad_sack, rtos, aborts;
};

/*
 * The fields the interrupt's ACK path reads and writes come first (they end at offset 108: two cache lines of the PSRAM
 * when the struct is 64 byte aligned), the segment ring after them: an in sequence ACK touches those two lines and the line
 * of the oldest segment.
 */
struct rt {
	const struct rt_ops *ops;
	void *user;
	uint32_t una, nxt;
	uint32_t wnd;
	uint32_t wl1, wl2;
	uint32_t rcv_nxt;
	uint16_t head, cnt; /* in flight: seg[head .. head + cnt) */
	uint16_t done;      /* acknowledged, not released to the pool yet: the `done` segments before head (rt_reap()) */
	uint16_t rcv_wnd;
	uint32_t dupacks;
	uint32_t recover;
	uint32_t srtt, rttvar, rto;
	uint32_t time_end, time_start; /* the ACK that covers time_end is a sample */
	uint32_t rto_at;
	uint32_t stall_start;
	uint32_t rto_count;
	bool sack_perm;
	bool in_recovery;
	bool have_rtt;
	bool timing;
	bool rto_armed;
	bool persist_armed;
	bool aborted;
	struct rt_stats st;
	uint32_t persist_at, persist_ms;
	struct rt_seg seg[RT_MAX_INFLIGHT];
};

enum rt_tx_kind {
	RT_TX_NONE,
	RT_TX_NEW,   /* first transmission of the slot */
	RT_TX_RETX,  /* the slot again, same seq */
	RT_TX_PROBE, /* a header only (no payload), seq = una - 1 */
	RT_TX_ABORT, /* give up: net_tcp_ext_abort() */
};

struct rt_tx {
	enum rt_tx_kind kind;
	uint32_t seq;
	uint16_t slot;
	uint16_t len;
	bool loss; /* RT_TX_NEW: mark the loss bit first */
};

/** The connection after the handshake: nothing unacknowledged, `nxt` the next sequence number to send. */
void rt_init(struct rt *sender, const struct rt_ops *ops, void *user, uint32_t nxt, uint16_t peer_win,
	     uint32_t rcv_nxt, bool sack_perm, uint32_t now_ms);

/** Our own receive side (the stack's atomics), for the ACK and window fields of what we send. */
void rt_set_rcv(struct rt *sender, uint32_t rcv_nxt, uint16_t rcv_wnd);

enum rt_ack_res {
	RT_ACK_IGNORED, /* old, from the future or not an ACK */
	RT_ACK_DUP,
	RT_ACK_ADVANCED,
	RT_ACK_WINDOW, /* the window only */
	RT_ACK_NONE,   /* in sequence, nothing new */
};

enum rt_ack_res rt_ack_in(struct rt *sender, const struct rt_ack *peer_ack, uint32_t now_ms);

/** The next frame to send, or RT_TX_NONE. Retransmissions come before new data. */
void rt_poll(struct rt *sender, uint32_t now_ms, struct rt_tx *out);

/** Milliseconds until rt_poll() has something to do for a timer (0: now, UINT32_MAX: nothing armed). */
uint32_t rt_wait_ms(const struct rt *sender, uint32_t now_ms);

/** The window segment that sits in slot `from` goes on in slot `to` (a spilled copy): true when it is in flight and was
 * changed. Not in the window (acknowledged already): false, nothing changes. */
bool rt_retarget(struct rt *sender, uint16_t from, uint16_t to);

/** Gives the slots of the acknowledged segments back to the pool. rt_ack_in() only counts them (it runs in the
 * interrupt, and the pool lives in PSRAM); rt_poll() and rt_flush() call this first. */
void rt_reap(struct rt *sender);

/** The peer is gone or the ring detaches: release all in flight slots (they count as acknowledged). */
void rt_flush(struct rt *sender);

static inline uint32_t rt_inflight_bytes(const struct rt *sender)
{
	return sender->nxt - sender->una;
}

/** Fault injection: drops a fraction of the outgoing frames (xorshift32, so a run repeats). 0 permille is off. */
struct rt_drop {
	uint32_t state;
	uint32_t permille;
};

void rt_drop_set(struct rt_drop *drop, uint32_t permille);

/** True when the next frame is to be dropped; a load and a compare when off. */
static inline bool rt_drop_hit(struct rt_drop *drop)
{
	uint32_t bits;

	if (drop->permille == 0U) {
		return false;
	}
	bits = drop->state;
	bits ^= bits << 13;
	bits ^= bits >> 17;
	bits ^= bits << 5;
	drop->state = bits;
	return (uint32_t)(((uint64_t)bits * 1000U) >> 32) < drop->permille;
}

#endif
