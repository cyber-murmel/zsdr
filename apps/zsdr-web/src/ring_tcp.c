/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <string.h>

#include <zephyr/toolchain.h>

#include "ring_tcp.h"
#include "ws_isr.h"

/* the hot part (the ACK counters of struct rt_stats end at 112 for 32 bit pointers) stays in two cache lines */
BUILD_ASSERT(offsetof(struct rt, st.tx_new) <= 128);

/* ---- the slot pool ---- */

static uint16_t *free_stack(struct rs_pool *pool, unsigned int kind)
{
	return kind == RS_SPILL ? pool->free_spill : pool->free_[kind];
}

static void rs_free(struct rs_pool *pool, uint16_t id)
{
	struct rs_slot *slot = &pool->s[id];
	const unsigned int kind = slot->kind;

	assert(slot->state != RS_FREE); /* a double free */
	assert(pool->free_n[kind] < (kind == RS_SPILL ? RS_MAX_SPILL : RS_MAX_SLOTS));
	slot->state = RS_FREE;
	slot->tx_pending = 0;
	free_stack(pool, kind)[pool->free_n[kind]++] = id;
}

void rs_init(struct rs_pool *pool, struct rs_slot *slots, uint16_t slot_count, uint16_t nctl)
{
	rs_init_spill(pool, slots, slot_count, 0U, nctl);
}

static uint8_t kind_of_slot(uint16_t id, uint16_t slot_count, uint16_t nspill, uint16_t nctl)
{
	if (id >= (uint16_t)(slot_count - nctl)) {
		return RS_CTL;
	}
	return id >= (uint16_t)(slot_count - nctl - nspill) ? RS_SPILL : RS_DATA;
}

void rs_init_spill(struct rs_pool *pool, struct rs_slot *slots, uint16_t slot_count, uint16_t nspill, uint16_t nctl)
{
	assert(slot_count <= RS_MAX_SLOTS && nspill <= RS_MAX_SPILL && nctl + nspill <= slot_count);
	memset(pool, 0, sizeof(*pool));
	pool->s = slots;
	pool->n = slot_count;
	pool->nctl = nctl;
	memset(slots, 0, slot_count * sizeof(*slots));
	for (uint16_t i = 0; i < slot_count; i++) {
		slots[i].kind = kind_of_slot(i, slot_count, nspill, nctl);
		slots[i].state = RS_TAKEN; /* rs_free() below puts them on the stacks */
	}
	/* lowest id on top */
	for (int i = slot_count - 1; i >= 0; i--) {
		rs_free(pool, (uint16_t)i);
	}
}

void rs_set_gen(struct rs_pool *pool, uint32_t gen)
{
	pool->gen = gen;
	pool->have_prod = false;
}

int rs_take(struct rs_pool *pool)
{
	uint16_t id;

	if (pool->free_n[RS_DATA] != 0U) {
		id = pool->free_[RS_DATA][--pool->free_n[RS_DATA]];
	} else if (pool->rd_n != 0U) {
		id = pool->rd[pool->rd_head];
		pool->rd_head = (uint16_t)((pool->rd_head + 1U) % RS_MAX_SLOTS);
		pool->rd_n--;
		pool->dropped_oldest++;
	} else {
		return -1;
	}
	pool->s[id].state = RS_TAKEN;
	return id;
}

void rs_ready(struct rs_pool *pool, uint16_t id, uint16_t len, uint64_t sum, uint32_t gen, uint32_t prod_seq)
{
	rs_ready_node(pool, id, len, sum, gen, prod_seq, false);
}

void rs_ready_node(struct rs_pool *pool, uint16_t id, uint16_t len, uint64_t sum, uint32_t gen, uint32_t prod_seq,
		   bool more)
{
	struct rs_slot *slot = &pool->s[id];

	slot->more = more;
	slot->len = len;
	slot->sum = sum;
	slot->gen = gen;
	slot->prod_seq = prod_seq;
	slot->state = RS_READY;
	pool->rd[(pool->rd_head + pool->rd_n) % RS_MAX_SLOTS] = id;
	pool->rd_n++;
}

int rs_ctl_take(struct rs_pool *pool)
{
	uint16_t id;

	if (pool->free_n[RS_CTL] == 0U) {
		return -1;
	}
	id = pool->free_[RS_CTL][--pool->free_n[RS_CTL]];
	pool->s[id].state = RS_TAKEN;
	return id;
}

void rs_ctl_ready(struct rs_pool *pool, uint16_t id, uint16_t len, uint64_t sum)
{
	struct rs_slot *slot = &pool->s[id];

	slot->len = len;
	slot->sum = sum;
	slot->state = RS_READY;
	pool->ctl[(pool->ctl_head + pool->ctl_n) % RS_MAX_SLOTS] = id;
	pool->ctl_n++;
}

void rs_put_back(struct rs_pool *pool, uint16_t id)
{
	assert(pool->s[id].state == RS_TAKEN);
	rs_free(pool, id);
}

static bool gap(const struct rs_pool *pool, const struct rs_slot *slot)
{
	return pool->have_prod && (int32_t)(slot->prod_seq - pool->last_prod - 1U) != 0;
}

bool rs_peek(struct rs_pool *pool, struct rs_item *item)
{
	if (pool->ctl_n != 0U && !pool->node_open) {
		const uint16_t id = pool->ctl[pool->ctl_head];

		item->slot = id;
		item->len = pool->s[id].len;
		item->loss = false;
		return true;
	}
	while (pool->rd_n != 0U) {
		const uint16_t id = pool->rd[pool->rd_head];
		const struct rs_slot *slot = &pool->s[id];

		if (slot->gen != pool->gen && !pool->node_open) {
			pool->rd_head = (uint16_t)((pool->rd_head + 1U) % RS_MAX_SLOTS);
			pool->rd_n--;
			pool->stale++;
			rs_free(pool, id);
			continue;
		}
		item->slot = id;
		item->len = slot->len;
		item->loss = gap(pool, slot);
		return true;
	}
	return false;
}

void rs_pop(struct rs_pool *pool)
{
	uint16_t id;

	if (pool->ctl_n != 0U && !pool->node_open) {
		id = pool->ctl[pool->ctl_head];
		pool->ctl_head = (uint16_t)((pool->ctl_head + 1U) % RS_MAX_SLOTS);
		pool->ctl_n--;
	} else if (pool->rd_n != 0U) {
		struct rs_slot *slot;

		id = pool->rd[pool->rd_head];
		slot = &pool->s[id];
		if (gap(pool, slot)) {
			pool->losses++;
		}
		pool->have_prod = true;
		pool->last_prod = slot->prod_seq;
		pool->node_open = slot->more;
		pool->rd_head = (uint16_t)((pool->rd_head + 1U) % RS_MAX_SLOTS);
		pool->rd_n--;
	} else {
		return;
	}
	pool->s[id].state = RS_SENT;
}

void rs_acked(struct rs_pool *pool, uint16_t id)
{
	struct rs_slot *slot = &pool->s[id];

	if (slot->state != RS_SENT) {
		return;
	}
	if (slot->tx_pending == 0) {
		rs_free(pool, id);
	} else {
		slot->state = RS_ACKED;
	}
}

void rs_tx_begin(struct rs_pool *pool, uint16_t id)
{
	pool->s[id].tx_pending++;
}

void rs_tx_done(struct rs_pool *pool, uint16_t id)
{
	struct rs_slot *slot = &pool->s[id];

	if (slot->tx_pending > 0) {
		slot->tx_pending--;
	}
	if (slot->state == RS_ACKED && slot->tx_pending == 0) {
		rs_free(pool, id);
	}
}

void rs_drop_unsent(struct rs_pool *pool)
{
	pool->node_open = false;
	while (pool->ctl_n != 0U) {
		rs_free(pool, pool->ctl[pool->ctl_head]);
		pool->ctl_head = (uint16_t)((pool->ctl_head + 1U) % RS_MAX_SLOTS);
		pool->ctl_n--;
	}
	while (pool->rd_n != 0U) {
		rs_free(pool, pool->rd[pool->rd_head]);
		pool->rd_head = (uint16_t)((pool->rd_head + 1U) % RS_MAX_SLOTS);
		pool->rd_n--;
	}
}

unsigned int rs_free_count(const struct rs_pool *pool)
{
	return (unsigned int)pool->free_n[RS_DATA] + pool->free_n[RS_CTL] + pool->free_n[RS_SPILL];
}

/* The newest sent data slot (the last to be acknowledged) that no frame holds and the peer has not SACKed: the best
 * one to give up. The window is in send order, which is the producer's order, so the walk starts at its newest
 * segment and stops at the first fit: it runs under the lock the ACK interrupt takes, and a scan of every cell against
 * the whole window made the interrupt wait. Only the segments of the window are candidates: an acknowledged slot that
 * rt_reap() has not returned yet is never worth a copy. */
static int find_spill_candidate(const struct rs_pool *pool, const struct rt *window)
{
	for (unsigned int i = window->cnt; i-- != 0U;) {
		const struct rt_seg *seg = &window->seg[(window->head + i) % RT_MAX_INFLIGHT];
		const struct rs_slot *slot = &pool->s[seg->slot];

		if (slot->kind == RS_DATA && slot->state == RS_SENT && slot->tx_pending == 0 &&
		    (seg->flags & RTS_SACKED) == 0U) {
			return seg->slot;
		}
	}
	return -1;
}

bool rs_spill_helps(const struct rs_pool *pool, uint32_t since_drop_ms)
{
	return pool->rd_n < RS_OVERLOAD_UNSENT || since_drop_ms > RS_OVERLOAD_MS;
}

bool rs_spill_pick(struct rs_pool *pool, const struct rt *window, struct rs_spill *job)
{
	int from;

	if (pool->free_n[RS_SPILL] == 0U) {
		return false;
	}
	from = find_spill_candidate(pool, window);
	if (from < 0) {
		return false;
	}
	job->from = (uint16_t)from;
	job->to = pool->free_spill[--pool->free_n[RS_SPILL]];
	pool->s[job->to].state = RS_TAKEN;
	pool->s[from].tx_pending++; /* held while the caller copies */
	return true;
}

void rs_spill_commit(struct rs_pool *pool, const struct rs_spill *job)
{
	struct rs_slot *from = &pool->s[job->from];
	struct rs_slot *target = &pool->s[job->to];

	target->len = from->len;
	target->sum = from->sum;
	target->gen = from->gen;
	target->prod_seq = from->prod_seq;
	target->tx_pending = 0;
	target->state = RS_SENT;
	/* the sender now names `target`: `from` is done for as soon as the last frame that reads it completes (the hold
	 * of rs_spill_pick() and a retransmission queued meanwhile), the state of an acknowledged slot says just that
	 * */
	from->state = RS_ACKED;
	pool->spilled++;
	rs_tx_done(pool, job->from);
}

void rs_spill_cancel(struct rs_pool *pool, const struct rs_spill *job)
{
	rs_free(pool, job->to);
	pool->spill_cancelled++;
	rs_tx_done(pool, job->from);
}

static bool ops_peek(void *user, struct rs_item *item)
{
	return rs_peek(user, item);
}

static void ops_pop(void *user)
{
	rs_pop(user);
}

static void ops_release(void *user, uint16_t slot)
{
	rs_acked(user, slot);
}

static void ops_tx_begin(void *user, uint16_t slot)
{
	rs_tx_begin(user, slot);
}

const struct rt_ops rs_rt_ops = {
	.peek = ops_peek, .pop = ops_pop, .release = ops_release, .tx_begin = ops_tx_begin};

/* ---- the sender ---- */

WS_ISR_FN(sdiff) static inline int32_t sdiff(uint32_t newer, uint32_t older)
{
	return (int32_t)(newer - older);
}

WS_ISR_FN(seg_at) static struct rt_seg *seg_at(struct rt *sender, unsigned int i)
{
	return &sender->seg[(sender->head + i) % RT_MAX_INFLIGHT];
}

void rt_init(struct rt *sender, const struct rt_ops *ops, void *user, uint32_t nxt, uint16_t peer_win, uint32_t rcv_nxt,
	     bool sack_perm, uint32_t now_ms)
{
	memset(sender, 0, sizeof(*sender));
	sender->ops = ops;
	sender->user = user;
	sender->una = nxt;
	sender->nxt = nxt;
	sender->wnd = peer_win;
	sender->wl1 = rcv_nxt - 1U; /* the window of the SYN ACK is the oldest one */
	sender->wl2 = nxt;
	sender->rcv_nxt = rcv_nxt;
	sender->sack_perm = sack_perm;
	sender->rto = RT_RTO_INIT_MS;
	sender->stall_start = now_ms;
}

void rt_set_rcv(struct rt *sender, uint32_t rcv_nxt, uint16_t rcv_wnd)
{
	sender->rcv_nxt = rcv_nxt;
	sender->rcv_wnd = rcv_wnd;
}

/* ms from start to now; the interrupt's clock can be 1 ms behind the thread's, so a negative span is 0 */
WS_ISR_FN(elapsed_ms) static uint32_t elapsed_ms(uint32_t now_ms, uint32_t start_ms)
{
	const int32_t span_ms = (int32_t)(now_ms - start_ms);

	return span_ms > 0 ? (uint32_t)span_ms : 0U;
}

WS_ISR_FN(rtt_sample) static void rtt_sample(struct rt *sender, uint32_t rtt_ms)
{
	uint32_t variation_ms;

	if (!sender->have_rtt) {
		sender->srtt = rtt_ms;
		sender->rttvar = rtt_ms / 2U;
		sender->have_rtt = true;
	} else {
		const uint32_t deviation_ms = sender->srtt > rtt_ms ? sender->srtt - rtt_ms : rtt_ms - sender->srtt;

		sender->rttvar = (3U * sender->rttvar + deviation_ms) / 4U;
		sender->srtt = (7U * sender->srtt + rtt_ms) / 8U;
	}
	variation_ms = 4U * sender->rttvar;
	sender->rto = sender->srtt + (variation_ms > 1U ? variation_ms : 1U);
	if (sender->rto < RT_RTO_MIN_MS) {
		sender->rto = RT_RTO_MIN_MS;
	}
	if (sender->rto > RT_RTO_MAX_MS) {
		sender->rto = RT_RTO_MAX_MS;
	}
}

/* to be sent again by rt_poll() */
WS_ISR_FN(mark_lost) static ALWAYS_INLINE void mark_lost(struct rt *sender, struct rt_seg *seg)
{
	seg->flags |= RTS_LOST;
	sender->may_have_lost = true;
}

/* the first segment not SACKed and not retransmitted yet (-1: none) */
WS_ISR_FN(first_hole) static int first_hole(struct rt *sender)
{
	for (unsigned int i = 0; i < sender->cnt; i++) {
		if ((seg_at(sender, i)->flags & (RTS_SACKED | RTS_RETX)) == 0U) {
			return (int)i;
		}
	}
	return -1;
}

WS_ISR_FN(enter_recovery) static void enter_recovery(struct rt *sender)
{
	if (!sender->in_recovery) {
		sender->in_recovery = true;
		sender->recover = sender->nxt;
	}
}

WS_ISR_FN(sack_in) static void sack_in(struct rt *sender, const struct rt_ack *peer_ack)
{
	for (unsigned int block = 0; block < peer_ack->nsack && block < 4U; block++) {
		const uint32_t left = peer_ack->sack[block][0], end = peer_ack->sack[block][1];

		/* above the ACK, up to what was sent, not empty: else a D-SACK or garbage */
		if (sdiff(left, peer_ack->ack) <= 0 || sdiff(end, left) <= 0 || sdiff(end, sender->nxt) > 0) {
			sender->st.bad_sack++;
			continue;
		}
		for (unsigned int i = 0; i < sender->cnt; i++) {
			struct rt_seg *seg = seg_at(sender, i);

			if (sdiff(seg->seq, left) >= 0 && sdiff(seg->seq + seg->len, end) <= 0) {
				seg->flags |= RTS_SACKED;
				seg->flags &= (uint8_t)~RTS_LOST;
			}
		}
	}
}

/* RFC 6675 IsLost: three SACKed segments above an unSACKed one */
WS_ISR_FN(sack_lost) static void sack_lost(struct rt *sender)
{
	unsigned int above = 0;

	for (int i = (int)sender->cnt - 1; i >= 0; i--) {
		struct rt_seg *seg = seg_at(sender, (unsigned int)i);

		if ((seg->flags & RTS_SACKED) != 0U) {
			above++;
		} else if (above >= 3U && (seg->flags & (RTS_RETX | RTS_LOST)) == 0U) {
			mark_lost(sender, seg);
			sender->st.retx_sack++;
			enter_recovery(sender);
		}
	}
}

WS_ISR_FN(mark_hole) static void mark_hole(struct rt *sender, uint32_t *counter)
{
	const int hole = first_hole(sender);

	if (hole >= 0) {
		mark_lost(sender, seg_at(sender, (unsigned int)hole));
		(*counter)++;
	}
}

/* The segments the ACK covers leave the window. Their slots go back to the pool later, in rt_reap(): the pool and the
 * slot table live in PSRAM, and a cache miss per slot is most of the time of an ACK in the interrupt. */
WS_ISR_FN(release_acked_segments)
static ALWAYS_INLINE void release_acked_segments(struct rt *sender, uint32_t acked_seq)
{
	while (sender->cnt != 0U &&
	       sdiff(seg_at(sender, 0)->seq + seg_at(sender, 0)->len, acked_seq) <= 0) {
		sender->head = (uint16_t)((sender->head + 1U) % RT_MAX_INFLIGHT);
		sender->cnt--;
		sender->done++;
	}
}

bool rt_retarget(struct rt *sender, uint16_t from, uint16_t target)
{
	for (unsigned int i = 0; i < sender->cnt; i++) {
		struct rt_seg *seg = seg_at(sender, i);

		if (seg->slot == from) {
			seg->slot = target;
			return true;
		}
	}
	return false;
}

WS_SEND_FN(rt_reap) void rt_reap(struct rt *sender)
{
	while (sender->done != 0U) {
		const unsigned int oldest = (sender->head + RT_MAX_INFLIGHT - sender->done) % RT_MAX_INFLIGHT;

		sender->ops->release(sender->user, sender->seg[oldest].slot);
		sender->done--;
	}
}

/* leaves recovery at the recover point; before it a NewReno sender marks the next hole, the head */
WS_ISR_FN(advance_recovery) static ALWAYS_INLINE void advance_recovery(struct rt *sender, uint32_t acked_seq)
{
	struct rt_seg *head;

	if (!sender->in_recovery) {
		return;
	}
	if (sdiff(acked_seq, sender->recover) >= 0) {
		sender->in_recovery = false;
		return;
	}
	if (sender->sack_perm) {
		return; /* sack_lost() decides, never beyond recover */
	}
	head = seg_at(sender, 0);
	if (sender->cnt != 0U && (head->flags & (RTS_RETX | RTS_SACKED)) == 0U) {
		mark_lost(sender, head);
		sender->st.retx_partial++;
	}
}

/* the ACK moves una: the covered segments are released, the RTT sampled, the timers restarted */
WS_ISR_FN(advance_una) static ALWAYS_INLINE void advance_una(struct rt *sender, const struct rt_ack *peer_ack,
									uint32_t now_ms)
{
	release_acked_segments(sender, peer_ack->ack);
	if (sender->timing && sdiff(peer_ack->ack, sender->time_end) >= 0) {
		rtt_sample(sender, elapsed_ms(now_ms, sender->time_start));
		sender->timing = false;
	}
	sender->una = peer_ack->ack;
	sender->dupacks = 0;
	sender->rto_count = 0;
	sender->stall_start = now_ms;
	sender->rto_armed = sender->cnt != 0U;
	sender->rto_at = now_ms + sender->rto;
	sender->persist_armed = false;
	advance_recovery(sender, peer_ack->ack);
}

WS_ISR_FN(rt_ack_in) enum rt_ack_res rt_ack_in(struct rt *sender, const struct rt_ack *peer_ack, uint32_t now_ms)
{
	bool dup, window_changed = false;
	enum rt_ack_res res = RT_ACK_NONE;

	sender->st.acks++;
	if ((peer_ack->flags & (RT_SYN | RT_RST)) != 0U) {
		return RT_ACK_IGNORED;
	}
	if (sdiff(peer_ack->ack, sender->nxt) > 0) {
		sender->st.high_acks++;
		return RT_ACK_IGNORED;
	}
	if (sdiff(peer_ack->ack, sender->una) < 0) {
		sender->st.old_acks++;
		return RT_ACK_IGNORED;
	}
	dup = peer_ack->len == 0U && (peer_ack->flags & RT_FIN) == 0U && peer_ack->ack == sender->una &&
	      peer_ack->win == sender->wnd && sender->nxt != sender->una;

	/* RFC 793: the window of the newest segment (WL1, WL2) */
	if (sdiff(peer_ack->seq, sender->wl1) > 0 ||
	    (peer_ack->seq == sender->wl1 && sdiff(peer_ack->ack, sender->wl2) >= 0)) {
		window_changed = peer_ack->win != sender->wnd;
		sender->wnd = peer_ack->win;
		sender->wl1 = peer_ack->seq;
		sender->wl2 = peer_ack->ack;
		if (window_changed) {
			sender->st.window_updates++;
			res = RT_ACK_WINDOW;
		}
	}

	if (sdiff(peer_ack->ack, sender->una) > 0) {
		advance_una(sender, peer_ack, now_ms);
		res = RT_ACK_ADVANCED;
	} else if (dup) {
		sender->st.dupacks++;
		sender->dupacks++;
		if (sender->dupacks == 3U && !sender->in_recovery) {
			enter_recovery(sender);
			mark_hole(sender, &sender->st.retx_fast);
		}
		res = RT_ACK_DUP;
	}

	if (sender->sack_perm && peer_ack->nsack != 0U && sender->cnt != 0U) {
		sack_in(sender, peer_ack);
		sack_lost(sender);
	}
	return res;
}

/* the RTO rule's limits: too many RTOs, or no progress for RT_STALL_MS */
static ALWAYS_INLINE bool rto_limit_reached(const struct rt *sender, uint32_t now_ms)
{
	return sender->rto_count >= RT_MAX_RTOS || elapsed_ms(now_ms, sender->stall_start) >= RT_STALL_MS;
}

/* the RTO fired: give up, or back off and retransmit the head with the SACK state forgotten (true: out is set) */
static ALWAYS_INLINE bool poll_timeout(struct rt *sender, uint32_t now_ms, struct rt_tx *out)
{
	struct rt_seg *head;

	if (sender->cnt == 0U || !sender->rto_armed || sdiff(now_ms, sender->rto_at) < 0) {
		return false;
	}
	head = seg_at(sender, 0);
	if (rto_limit_reached(sender, now_ms)) {
		sender->aborted = true;
		sender->st.aborts++;
		out->kind = RT_TX_ABORT;
		return true;
	}
	sender->rto_count++;
	sender->st.rtos++;
	sender->st.retx_rto++;
	sender->rto *= 2U;
	if (sender->rto > RT_RTO_MAX_MS) {
		sender->rto = RT_RTO_MAX_MS;
	}
	sender->rto_at = now_ms + sender->rto;
	sender->timing = false; /* Karn */
	sender->dupacks = 0;
	for (unsigned int i = 0; i < sender->cnt; i++) {
		/* the SACK state is forgotten too: the peer may have discarded what it SACKed (RFC 6675) */
		seg_at(sender, i)->flags &= (uint8_t) ~(RTS_RETX | RTS_LOST | RTS_SACKED);
	}
	head->flags |= RTS_RETX;
	sender->in_recovery = true;
	sender->recover = sender->nxt; /* RFC 6582: the highest sent so far */
	sender->st.tx_retx++;
	sender->ops->tx_begin(sender->user, head->slot);
	out->kind = RT_TX_RETX;
	out->seq = head->seq;
	out->slot = head->slot;
	out->len = head->len;
	return true;
}

/* a lost segment, the oldest first, once (true: out is set) */
static ALWAYS_INLINE bool poll_lost_segment(struct rt *sender, struct rt_tx *out)
{
	if (!sender->may_have_lost) {
		return false;
	}
	for (unsigned int i = 0; i < sender->cnt; i++) {
		struct rt_seg *seg = seg_at(sender, i);

		if ((seg->flags & RTS_LOST) == 0U || (seg->flags & RTS_SACKED) != 0U) {
			continue;
		}
		seg->flags = (uint8_t)((seg->flags & ~RTS_LOST) | RTS_RETX);
		sender->timing = false;
		sender->st.tx_retx++;
		sender->ops->tx_begin(sender->user, seg->slot);
		out->kind = RT_TX_RETX;
		out->seq = seg->seq;
		out->slot = seg->slot;
		out->len = seg->len;
		return true;
	}
	sender->may_have_lost = false;
	return false;
}

/* the item enters the window as a new segment ending at end_seq */
static ALWAYS_INLINE void poll_send_new(struct rt *sender, const struct rs_item *item, uint32_t end_seq,
				      uint32_t now_ms, struct rt_tx *out)
{
	struct rt_seg *seg = &sender->seg[(sender->head + sender->cnt) % RT_MAX_INFLIGHT];

	seg->seq = sender->nxt;
	seg->len = item->len;
	seg->slot = item->slot;
	seg->flags = 0;
	if (sender->cnt == 0U) {
		sender->stall_start = now_ms;
	}
	sender->cnt++;
	sender->nxt = end_seq;
	sender->ops->pop(sender->user);
	if (!sender->timing) {
		sender->timing = true;
		sender->time_end = end_seq;
		sender->time_start = now_ms;
	}
	if (!sender->rto_armed) {
		sender->rto_armed = true;
		sender->rto_at = now_ms + sender->rto;
	}
	sender->persist_armed = false;
	sender->st.tx_new++;
	sender->ops->tx_begin(sender->user, item->slot);
	out->kind = RT_TX_NEW;
	out->seq = seg->seq;
	out->slot = item->slot;
	out->len = item->len;
	out->loss = item->loss;
}

/* the window is shut and nothing is in flight to bring a window update: arm the persist timer, then probe */
static ALWAYS_INLINE void poll_persist(struct rt *sender, uint32_t now_ms, struct rt_tx *out)
{
	if (!sender->persist_armed) {
		sender->persist_armed = true;
		sender->persist_since = now_ms;
		sender->persist_ms = sender->rto;
		sender->persist_at = now_ms + sender->persist_ms;
		return;
	}
	/*
	 * A peer that answers the probes but keeps the window shut (a frozen or stopped reader: its kernel still
	 * acknowledges) is no RTO case. The same 10 s as the RTO rule: a reader paused for a few seconds is kept (its
	 * window reopens and ends the wait), a stalled WiFi link is judged the same way as without a window.
	 */
	if (elapsed_ms(now_ms, sender->persist_since) >= RT_ZERO_WINDOW_MS) {
		sender->aborted = true;
		sender->abort_zero_window = true;
		sender->st.aborts++;
		out->kind = RT_TX_ABORT;
		return;
	}
	if (sdiff(now_ms, sender->persist_at) < 0) {
		return;
	}
	sender->persist_ms *= 2U;
	if (sender->persist_ms > RT_PERSIST_MAX_MS) {
		sender->persist_ms = RT_PERSIST_MAX_MS;
	}
	sender->persist_at = now_ms + sender->persist_ms;
	sender->st.tx_probe++;
	out->kind = RT_TX_PROBE;
	out->seq = sender->una - 1U;
}

/* Does the next item fit into the window? `queued` tells whether there is one: nothing to send is not a shut window.
 * An item larger than the window counts as shut. Forced inline: rt_poll() is hot. */
static inline __attribute__((always_inline)) bool next_item_fits(struct rt *sender, struct rs_item *item,
								  uint32_t *end_seq, bool *queued)
{
	*queued = sender->ops->peek(sender->user, item);
	if (!*queued) {
		return false;
	}
	*end_seq = sender->nxt + item->len;
	return sdiff(*end_seq, sender->una + sender->wnd) <= 0;
}

/* The window is shut for the stream: data waits, and the next item does not fit (a window update that reopened it
 * leaves persist_armed set until rt_poll() runs, so the flag alone does not tell). */
static bool window_shut(struct rt *sender)
{
	struct rs_item item;
	uint32_t end_seq;
	bool queued;

	return sender->persist_armed && sender->cnt < RT_MAX_INFLIGHT && !next_item_fits(sender, &item, &end_seq, &queued) &&
	       queued;
}

bool rt_give_up(struct rt *sender, uint32_t now_ms)
{
	bool give_up = false;

	if (sender->aborted) {
		return false;
	}
	if (sender->cnt != 0U && sender->rto_armed && sdiff(now_ms, sender->rto_at) >= 0 &&
	    rto_limit_reached(sender, now_ms)) {
		give_up = true;
	} else if (sender->persist_armed && elapsed_ms(now_ms, sender->persist_since) >= RT_ZERO_WINDOW_MS &&
		   window_shut(sender)) {
		sender->abort_zero_window = true;
		give_up = true;
	}
	if (give_up) {
		sender->aborted = true;
		sender->st.aborts++;
	}
	return give_up;
}

WS_SEND_FN(rt_poll) void rt_poll(struct rt *sender, uint32_t now_ms, struct rt_tx *out)
{
	struct rs_item item;
	uint32_t end_seq;
	bool queued;
	bool fits;

	out->kind = RT_TX_NONE;
	out->loss = false;
	out->len = 0;
	out->slot = 0;
	out->seq = sender->nxt;
	rt_reap(sender);
	if (sender->aborted) {
		return;
	}
	if (poll_timeout(sender, now_ms, out) || poll_lost_segment(sender, out)) {
		return;
	}
	if (sender->cnt >= RT_MAX_INFLIGHT) {
		sender->persist_armed = false;
		return;
	}
	fits = next_item_fits(sender, &item, &end_seq, &queued);
	if (!queued) {
		sender->persist_armed = false;
		return;
	}
	if (fits) {
		poll_send_new(sender, &item, end_seq, now_ms, out);
		return;
	}
	if (sender->cnt == 0U) {
		poll_persist(sender, now_ms, out);
	}
}

uint32_t rt_wait_ms(const struct rt *sender, uint32_t now_ms)
{
	uint32_t wait_ms = UINT32_MAX;

	if (sender->aborted) {
		return wait_ms;
	}
	for (unsigned int i = 0; sender->may_have_lost && i < sender->cnt; i++) {
		const struct rt_seg *seg = &sender->seg[(sender->head + i) % RT_MAX_INFLIGHT];

		if ((seg->flags & (RTS_LOST | RTS_SACKED)) == RTS_LOST) {
			return 0;
		}
	}
	if (sender->cnt != 0U && sender->rto_armed) {
		const int32_t delta_ms = sdiff(sender->rto_at, now_ms);

		wait_ms = delta_ms > 0 ? (uint32_t)delta_ms : 0U;
	}
	if (sender->persist_armed) {
		/* the next probe, or the end of RT_ZERO_WINDOW_MS when that comes first (a probe at 6.2 s, the next at 12.6 s) */
		const int32_t probe_ms = sdiff(sender->persist_at, now_ms);
		const int32_t abort_ms = sdiff(sender->persist_since + RT_ZERO_WINDOW_MS, now_ms);
		const int32_t delta_ms = probe_ms < abort_ms ? probe_ms : abort_ms;
		const uint32_t persist_wait_ms = delta_ms > 0 ? (uint32_t)delta_ms : 0U;

		if (persist_wait_ms < wait_ms) {
			wait_ms = persist_wait_ms;
		}
	}
	return wait_ms;
}

void rt_flush(struct rt *sender)
{
	rt_reap(sender);
	while (sender->cnt != 0U) {
		sender->ops->release(sender->user, seg_at(sender, 0)->slot);
		sender->head = (uint16_t)((sender->head + 1U) % RT_MAX_INFLIGHT);
		sender->cnt--;
	}
	sender->una = sender->nxt;
	sender->rto_armed = false;
	sender->persist_armed = false;
	sender->in_recovery = false;
	sender->timing = false;
}

void rt_drop_set(struct rt_drop *drop, uint32_t permille)
{
	drop->state = 0x2545f491U;
	drop->permille = permille > 1000U ? 1000U : permille;
}
