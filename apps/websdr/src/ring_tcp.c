/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <string.h>

#include "ring_tcp.h"
#include "ws_isr.h"

/* ---- the slot pool ---- */

WS_ISR_FN static void rs_free(struct rs_pool *p, uint16_t id)
{
	struct rs_slot *s = &p->s[id];
	const unsigned int k = s->kind;

	assert(s->state != RS_FREE); /* a double free */
	assert(p->free_n[k] < RS_MAX_SLOTS);
	s->state = RS_FREE;
	s->tx_pending = 0;
	p->free_[k][p->free_n[k]++] = id;
}

void rs_init(struct rs_pool *p, struct rs_slot *slots, uint16_t n, uint16_t nctl)
{
	assert(n <= RS_MAX_SLOTS && nctl <= n);
	memset(p, 0, sizeof(*p));
	p->s = slots;
	p->n = n;
	p->nctl = nctl;
	memset(slots, 0, n * sizeof(*slots));
	for (uint16_t i = 0; i < n; i++) {
		slots[i].kind = i >= (uint16_t)(n - nctl) ? RS_CTL : RS_DATA;
		slots[i].state = RS_TAKEN; /* rs_free() below puts them on the stacks */
	}
	/* lowest id on top */
	for (int i = n - 1; i >= 0; i--) {
		rs_free(p, (uint16_t)i);
	}
}

void rs_set_gen(struct rs_pool *p, uint32_t gen)
{
	p->gen = gen;
	p->have_prod = false;
}

int rs_take(struct rs_pool *p)
{
	uint16_t id;

	if (p->free_n[RS_DATA] != 0U) {
		id = p->free_[RS_DATA][--p->free_n[RS_DATA]];
	} else if (p->rd_n != 0U) {
		id = p->rd[p->rd_head];
		p->rd_head = (uint16_t)((p->rd_head + 1U) % RS_MAX_SLOTS);
		p->rd_n--;
		p->dropped_oldest++;
	} else {
		return -1;
	}
	p->s[id].state = RS_TAKEN;
	return id;
}

void rs_ready(struct rs_pool *p, uint16_t id, uint16_t len, uint64_t sum, uint32_t gen, uint32_t prod_seq)
{
	struct rs_slot *s = &p->s[id];

	s->len = len;
	s->sum = sum;
	s->gen = gen;
	s->prod_seq = prod_seq;
	s->state = RS_READY;
	p->rd[(p->rd_head + p->rd_n) % RS_MAX_SLOTS] = id;
	p->rd_n++;
}

int rs_ctl_take(struct rs_pool *p)
{
	uint16_t id;

	if (p->free_n[RS_CTL] == 0U) {
		return -1;
	}
	id = p->free_[RS_CTL][--p->free_n[RS_CTL]];
	p->s[id].state = RS_TAKEN;
	return id;
}

void rs_ctl_ready(struct rs_pool *p, uint16_t id, uint16_t len, uint64_t sum)
{
	struct rs_slot *s = &p->s[id];

	s->len = len;
	s->sum = sum;
	s->state = RS_READY;
	p->ctl[(p->ctl_head + p->ctl_n) % RS_MAX_SLOTS] = id;
	p->ctl_n++;
}

void rs_put_back(struct rs_pool *p, uint16_t id)
{
	assert(p->s[id].state == RS_TAKEN);
	rs_free(p, id);
}

static bool gap(const struct rs_pool *p, const struct rs_slot *s)
{
	return p->have_prod && (int32_t)(s->prod_seq - p->last_prod - 1U) != 0;
}

bool rs_peek(struct rs_pool *p, struct rs_item *it)
{
	if (p->ctl_n != 0U) {
		const uint16_t id = p->ctl[p->ctl_head];

		it->slot = id;
		it->len = p->s[id].len;
		it->loss = false;
		return true;
	}
	while (p->rd_n != 0U) {
		const uint16_t id = p->rd[p->rd_head];
		const struct rs_slot *s = &p->s[id];

		if (s->gen != p->gen) {
			p->rd_head = (uint16_t)((p->rd_head + 1U) % RS_MAX_SLOTS);
			p->rd_n--;
			p->stale++;
			rs_free(p, id);
			continue;
		}
		it->slot = id;
		it->len = s->len;
		it->loss = gap(p, s);
		return true;
	}
	return false;
}

void rs_pop(struct rs_pool *p)
{
	uint16_t id;

	if (p->ctl_n != 0U) {
		id = p->ctl[p->ctl_head];
		p->ctl_head = (uint16_t)((p->ctl_head + 1U) % RS_MAX_SLOTS);
		p->ctl_n--;
	} else if (p->rd_n != 0U) {
		struct rs_slot *s;

		id = p->rd[p->rd_head];
		s = &p->s[id];
		if (gap(p, s)) {
			p->losses++;
		}
		p->have_prod = true;
		p->last_prod = s->prod_seq;
		p->rd_head = (uint16_t)((p->rd_head + 1U) % RS_MAX_SLOTS);
		p->rd_n--;
	} else {
		return;
	}
	p->s[id].state = RS_SENT;
}

WS_ISR_FN void rs_acked(struct rs_pool *p, uint16_t id)
{
	struct rs_slot *s = &p->s[id];

	if (s->state != RS_SENT) {
		return;
	}
	if (s->tx_pending == 0) {
		rs_free(p, id);
	} else {
		s->state = RS_ACKED;
	}
}

void rs_tx_begin(struct rs_pool *p, uint16_t id)
{
	p->s[id].tx_pending++;
}

void rs_tx_done(struct rs_pool *p, uint16_t id)
{
	struct rs_slot *s = &p->s[id];

	if (s->tx_pending > 0) {
		s->tx_pending--;
	}
	if (s->state == RS_ACKED && s->tx_pending == 0) {
		rs_free(p, id);
	}
}

void rs_drop_unsent(struct rs_pool *p)
{
	while (p->ctl_n != 0U) {
		rs_free(p, p->ctl[p->ctl_head]);
		p->ctl_head = (uint16_t)((p->ctl_head + 1U) % RS_MAX_SLOTS);
		p->ctl_n--;
	}
	while (p->rd_n != 0U) {
		rs_free(p, p->rd[p->rd_head]);
		p->rd_head = (uint16_t)((p->rd_head + 1U) % RS_MAX_SLOTS);
		p->rd_n--;
	}
}

unsigned int rs_free_count(const struct rs_pool *p)
{
	return (unsigned int)p->free_n[RS_DATA] + p->free_n[RS_CTL];
}

static bool ops_peek(void *u, struct rs_item *it)
{
	return rs_peek(u, it);
}

static void ops_pop(void *u)
{
	rs_pop(u);
}

WS_ISR_FN static void ops_release(void *u, uint16_t slot)
{
	rs_acked(u, slot);
}

static void ops_tx_begin(void *u, uint16_t slot)
{
	rs_tx_begin(u, slot);
}

const struct rt_ops rs_rt_ops = {
	.peek = ops_peek, .pop = ops_pop, .release = ops_release, .tx_begin = ops_tx_begin};

/* ---- the sender ---- */

WS_ISR_FN static inline int32_t sdiff(uint32_t a, uint32_t b)
{
	return (int32_t)(a - b);
}

WS_ISR_FN static struct rt_seg *seg_at(struct rt *r, unsigned int i)
{
	return &r->seg[(r->head + i) % RT_MAX_INFLIGHT];
}

void rt_init(struct rt *r, const struct rt_ops *ops, void *user, uint32_t nxt, uint16_t peer_win, uint32_t rcv_nxt,
	     bool sack_perm, uint32_t now_ms)
{
	memset(r, 0, sizeof(*r));
	r->ops = ops;
	r->user = user;
	r->una = nxt;
	r->nxt = nxt;
	r->wnd = peer_win;
	r->wl1 = rcv_nxt - 1U; /* the window of the SYN ACK is the oldest one */
	r->wl2 = nxt;
	r->rcv_nxt = rcv_nxt;
	r->sack_perm = sack_perm;
	r->rto = RT_RTO_INIT_MS;
	r->stall_start = now_ms;
}

void rt_set_rcv(struct rt *r, uint32_t rcv_nxt, uint16_t rcv_wnd)
{
	r->rcv_nxt = rcv_nxt;
	r->rcv_wnd = rcv_wnd;
}

/* ms from start to now; the interrupt's clock can be 1 ms behind the thread's, so a negative span is 0 */
WS_ISR_FN static uint32_t elapsed_ms(uint32_t now_ms, uint32_t start_ms)
{
	const int32_t d = (int32_t)(now_ms - start_ms);

	return d > 0 ? (uint32_t)d : 0U;
}

WS_ISR_FN static void rtt_sample(struct rt *r, uint32_t rtt)
{
	uint32_t var;

	if (!r->have_rtt) {
		r->srtt = rtt;
		r->rttvar = rtt / 2U;
		r->have_rtt = true;
	} else {
		const uint32_t d = r->srtt > rtt ? r->srtt - rtt : rtt - r->srtt;

		r->rttvar = (3U * r->rttvar + d) / 4U;
		r->srtt = (7U * r->srtt + rtt) / 8U;
	}
	var = 4U * r->rttvar;
	r->rto = r->srtt + (var > 1U ? var : 1U);
	if (r->rto < RT_RTO_MIN_MS) {
		r->rto = RT_RTO_MIN_MS;
	}
	if (r->rto > RT_RTO_MAX_MS) {
		r->rto = RT_RTO_MAX_MS;
	}
}

/* the first segment not SACKed and not retransmitted yet (-1: none) */
WS_ISR_FN static int first_hole(struct rt *r)
{
	for (unsigned int i = 0; i < r->cnt; i++) {
		if ((seg_at(r, i)->flags & (RTS_SACKED | RTS_RETX)) == 0U) {
			return (int)i;
		}
	}
	return -1;
}

WS_ISR_FN static void enter_recovery(struct rt *r)
{
	if (!r->in_recovery) {
		r->in_recovery = true;
		r->recover = r->nxt;
	}
}

WS_ISR_FN static void sack_in(struct rt *r, const struct rt_ack *a)
{
	for (unsigned int b = 0; b < a->nsack && b < 4U; b++) {
		const uint32_t l = a->sack[b][0], e = a->sack[b][1];

		/* above the ACK, up to what was sent, not empty: else a D-SACK or garbage */
		if (sdiff(l, a->ack) <= 0 || sdiff(e, l) <= 0 || sdiff(e, r->nxt) > 0) {
			r->st.bad_sack++;
			continue;
		}
		for (unsigned int i = 0; i < r->cnt; i++) {
			struct rt_seg *g = seg_at(r, i);

			if (sdiff(g->seq, l) >= 0 && sdiff(g->seq + g->len, e) <= 0) {
				g->flags |= RTS_SACKED;
				g->flags &= (uint8_t)~RTS_LOST;
			}
		}
	}
}

/* RFC 6675 IsLost: three SACKed segments above an unSACKed one */
WS_ISR_FN static void sack_lost(struct rt *r)
{
	unsigned int above = 0;

	for (int i = (int)r->cnt - 1; i >= 0; i--) {
		struct rt_seg *g = seg_at(r, (unsigned int)i);

		if ((g->flags & RTS_SACKED) != 0U) {
			above++;
		} else if (above >= 3U && (g->flags & (RTS_RETX | RTS_LOST)) == 0U) {
			g->flags |= RTS_LOST;
			r->st.retx_sack++;
			enter_recovery(r);
		}
	}
}

WS_ISR_FN static void mark_hole(struct rt *r, uint32_t *counter)
{
	const int h = first_hole(r);

	if (h >= 0) {
		seg_at(r, (unsigned int)h)->flags |= RTS_LOST;
		(*counter)++;
	}
}

WS_ISR_FN enum rt_ack_res rt_ack_in(struct rt *r, const struct rt_ack *a, uint32_t now_ms)
{
	bool dup, wupd = false;
	enum rt_ack_res res = RT_ACK_NONE;

	r->st.acks++;
	if ((a->flags & (RT_SYN | RT_RST)) != 0U) {
		return RT_ACK_IGNORED;
	}
	if (sdiff(a->ack, r->nxt) > 0) {
		r->st.high_acks++;
		return RT_ACK_IGNORED;
	}
	if (sdiff(a->ack, r->una) < 0) {
		r->st.old_acks++;
		return RT_ACK_IGNORED;
	}
	dup = a->len == 0U && (a->flags & RT_FIN) == 0U && a->ack == r->una && a->win == r->wnd && r->nxt != r->una;

	/* RFC 793: the window of the newest segment (WL1, WL2) */
	if (sdiff(a->seq, r->wl1) > 0 || (a->seq == r->wl1 && sdiff(a->ack, r->wl2) >= 0)) {
		wupd = a->win != r->wnd;
		r->wnd = a->win;
		r->wl1 = a->seq;
		r->wl2 = a->ack;
		if (wupd) {
			r->st.window_updates++;
			res = RT_ACK_WINDOW;
		}
	}

	if (sdiff(a->ack, r->una) > 0) {
		while (r->cnt != 0U && sdiff(seg_at(r, 0)->seq + seg_at(r, 0)->len, a->ack) <= 0) {
			r->ops->release(r->user, seg_at(r, 0)->slot);
			r->head = (uint16_t)((r->head + 1U) % RT_MAX_INFLIGHT);
			r->cnt--;
		}
		if (r->timing && sdiff(a->ack, r->time_end) >= 0) {
			rtt_sample(r, elapsed_ms(now_ms, r->time_start));
			r->timing = false;
		}
		r->una = a->ack;
		r->dupacks = 0;
		r->rto_count = 0;
		r->stall_start = now_ms;
		r->rto_armed = r->cnt != 0U;
		r->rto_at = now_ms + r->rto;
		r->persist_armed = false;
		if (r->in_recovery) {
			if (sdiff(a->ack, r->recover) >= 0) {
				r->in_recovery = false;
			} else if (!r->sack_perm) {
				/* NewReno: the next hole is the head; with SACK sack_lost() decides, never beyond recover */
				struct rt_seg *h = seg_at(r, 0);

				if (r->cnt != 0U && (h->flags & (RTS_RETX | RTS_SACKED)) == 0U) {
					h->flags |= RTS_LOST;
					r->st.retx_partial++;
				}
			}
		}
		res = RT_ACK_ADVANCED;
	} else if (dup) {
		r->st.dupacks++;
		r->dupacks++;
		if (r->dupacks == 3U && !r->in_recovery) {
			enter_recovery(r);
			mark_hole(r, &r->st.retx_fast);
		}
		res = RT_ACK_DUP;
	}

	if (r->sack_perm && a->nsack != 0U && r->cnt != 0U) {
		sack_in(r, a);
		sack_lost(r);
	}
	return res;
}

void rt_poll(struct rt *r, uint32_t now_ms, struct rt_tx *tx)
{
	struct rs_item it;

	tx->kind = RT_TX_NONE;
	tx->loss = false;
	tx->len = 0;
	tx->slot = 0;
	tx->seq = r->nxt;
	if (r->aborted) {
		return;
	}

	/* the retransmission timer */
	if (r->cnt != 0U && r->rto_armed && sdiff(now_ms, r->rto_at) >= 0) {
		struct rt_seg *h = seg_at(r, 0);

		if (r->rto_count >= RT_MAX_RTOS || elapsed_ms(now_ms, r->stall_start) >= RT_STALL_MS) {
			r->aborted = true;
			r->st.aborts++;
			tx->kind = RT_TX_ABORT;
			return;
		}
		r->rto_count++;
		r->st.rtos++;
		r->st.retx_rto++;
		r->rto *= 2U;
		if (r->rto > RT_RTO_MAX_MS) {
			r->rto = RT_RTO_MAX_MS;
		}
		r->rto_at = now_ms + r->rto;
		r->timing = false; /* Karn */
		r->dupacks = 0;
		for (unsigned int i = 0; i < r->cnt; i++) {
			/* the SACK state is forgotten too: the peer may have discarded what it SACKed (RFC 6675) */
			seg_at(r, i)->flags &= (uint8_t) ~(RTS_RETX | RTS_LOST | RTS_SACKED);
		}
		h->flags |= RTS_RETX;
		r->in_recovery = true;
		r->recover = r->nxt; /* RFC 6582: the highest sent so far */
		r->st.tx_retx++;
		r->ops->tx_begin(r->user, h->slot);
		tx->kind = RT_TX_RETX;
		tx->seq = h->seq;
		tx->slot = h->slot;
		tx->len = h->len;
		return;
	}

	/* a lost segment, the oldest first, once */
	for (unsigned int i = 0; i < r->cnt; i++) {
		struct rt_seg *g = seg_at(r, i);

		if ((g->flags & RTS_LOST) != 0U && (g->flags & RTS_SACKED) == 0U) {
			g->flags = (uint8_t)((g->flags & ~RTS_LOST) | RTS_RETX);
			r->timing = false;
			r->st.tx_retx++;
			r->ops->tx_begin(r->user, g->slot);
			tx->kind = RT_TX_RETX;
			tx->seq = g->seq;
			tx->slot = g->slot;
			tx->len = g->len;
			return;
		}
	}

	if (r->cnt < RT_MAX_INFLIGHT && r->ops->peek(r->user, &it)) {
		const uint32_t end = r->nxt + it.len;

		if (sdiff(end, r->una + r->wnd) <= 0) {
			struct rt_seg *g = &r->seg[(r->head + r->cnt) % RT_MAX_INFLIGHT];

			g->seq = r->nxt;
			g->len = it.len;
			g->slot = it.slot;
			g->flags = 0;
			if (r->cnt == 0U) {
				r->stall_start = now_ms;
			}
			r->cnt++;
			r->nxt = end;
			r->ops->pop(r->user);
			if (!r->timing) {
				r->timing = true;
				r->time_end = end;
				r->time_start = now_ms;
			}
			if (!r->rto_armed) {
				r->rto_armed = true;
				r->rto_at = now_ms + r->rto;
			}
			r->persist_armed = false;
			r->st.tx_new++;
			r->ops->tx_begin(r->user, it.slot);
			tx->kind = RT_TX_NEW;
			tx->seq = g->seq;
			tx->slot = it.slot;
			tx->len = it.len;
			tx->loss = it.loss;
			return;
		}
		if (r->cnt == 0U) {
			/* the window is shut and nothing is in flight to bring a window update: probe */
			if (!r->persist_armed) {
				r->persist_armed = true;
				r->persist_ms = r->rto;
				r->persist_at = now_ms + r->persist_ms;
			} else if (sdiff(now_ms, r->persist_at) >= 0) {
				r->persist_ms *= 2U;
				if (r->persist_ms > RT_PERSIST_MAX_MS) {
					r->persist_ms = RT_PERSIST_MAX_MS;
				}
				r->persist_at = now_ms + r->persist_ms;
				r->st.tx_probe++;
				tx->kind = RT_TX_PROBE;
				tx->seq = r->una - 1U;
				return;
			}
		}
	} else {
		r->persist_armed = false;
	}
}

uint32_t rt_wait_ms(const struct rt *r, uint32_t now_ms)
{
	uint32_t w = UINT32_MAX;

	if (r->aborted) {
		return w;
	}
	for (unsigned int i = 0; i < r->cnt; i++) {
		const struct rt_seg *g = &r->seg[(r->head + i) % RT_MAX_INFLIGHT];

		if ((g->flags & (RTS_LOST | RTS_SACKED)) == RTS_LOST) {
			return 0;
		}
	}
	if (r->cnt != 0U && r->rto_armed) {
		const int32_t d = sdiff(r->rto_at, now_ms);

		w = d > 0 ? (uint32_t)d : 0U;
	}
	if (r->persist_armed) {
		const int32_t d = sdiff(r->persist_at, now_ms);
		const uint32_t u = d > 0 ? (uint32_t)d : 0U;

		if (u < w) {
			w = u;
		}
	}
	return w;
}

void rt_flush(struct rt *r)
{
	while (r->cnt != 0U) {
		r->ops->release(r->user, seg_at(r, 0)->slot);
		r->head = (uint16_t)((r->head + 1U) % RT_MAX_INFLIGHT);
		r->cnt--;
	}
	r->una = r->nxt;
	r->rto_armed = false;
	r->persist_armed = false;
	r->in_recovery = false;
	r->timing = false;
}

void rt_drop_set(struct rt_drop *d, uint32_t permille)
{
	d->state = 0x2545f491U;
	d->permille = permille > 1000U ? 1000U : permille;
}
