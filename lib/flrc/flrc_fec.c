/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The convolutional code of FLRC coding rates 1/2 and 3/4: encoder and hard decision Viterbi
 * decoder (the C model). See include/zsdr/flrc_fec.h.
 *
 * The register holds the newest input at bit 6 and the six before it below, so the next state is
 * the register shifted right; the generators are the octal 133 and 171 read with the newest input
 * first.
 */

#include <stdbool.h>
#include <zsdr/flrc_fec.h>

#define K_STATES   64U
#define G1         0x5BU /* 0b1011011 */
#define G2         0x79U /* 0b1111001 */
#define METRIC_INF 0xFFFFU

/* Position of mother bit r (0 to 5) of a 3/4 period among the kept bits, or -1. */
static const int8_t PUNCT34_POS[6] = {0, 1, 2, -1, -1, 3};

/* Kept bits of a 3/4 period before mother position r. */
static const uint8_t KEPT34_BEFORE[6] = {0, 1, 2, 3, 3, 3};

static unsigned int parity7(unsigned int x)
{
	x ^= x >> 4;
	x ^= x >> 2;
	x ^= x >> 1;
	return x & 1U;
}

/* The two mother code bits (g1 in bit 1, g2 in bit 0) of register value r. */
static unsigned int mother_pair(unsigned int r)
{
	return (parity7(r & G1) << 1) | parity7(r & G2);
}

long flrc_fec_pos(size_t m, enum flrc_fec_rate rate)
{
	int8_t p;

	if (rate == FLRC_FEC_1_2) {
		return (long)m;
	}
	p = PUNCT34_POS[m % 6U];
	return p < 0 ? -1L : (long)((m / 6U) * 4U + (size_t)p);
}

size_t flrc_fec_coded_bits(size_t n_info, enum flrc_fec_rate rate)
{
	size_t mother = 2U * (n_info + FLRC_FEC_TAIL);

	if (rate == FLRC_FEC_1_2) {
		return mother;
	}
	return (mother / 6U) * 4U + KEPT34_BEFORE[mother % 6U];
}

/* The register after input t of the data bits (zero beyond them), from bits[t - 6 .. t]. */
static unsigned int reg_at(const uint8_t *bits, size_t n_info, size_t t)
{
	unsigned int r = 0;

	for (unsigned int k = 0; k < 7U; k++) {
		if (k <= t && t - k < n_info && bits[t - k] != 0U) {
			r |= 1U << (6U - k);
		}
	}
	return r;
}

size_t flrc_fec_encode(uint8_t *bits, size_t n_info, size_t cap, enum flrc_fec_rate rate)
{
	size_t n = flrc_fec_coded_bits(n_info, rate);

	if (n > cap) {
		return 0;
	}
	/* Backwards: the coded bits of input t land at or behind position t, and the inputs still
	 * to read are all before t. */
	for (size_t t = n_info + FLRC_FEC_TAIL; t-- > 0;) {
		unsigned int pair = mother_pair(reg_at(bits, n_info, t));
		long p1 = flrc_fec_pos(2U * t, rate), p2 = flrc_fec_pos(2U * t + 1U, rate);

		if (p2 >= 0) {
			bits[p2] = (uint8_t)(pair & 1U);
		}
		if (p1 >= 0) {
			bits[p1] = (uint8_t)(pair >> 1);
		}
	}
	return n;
}

/* Received bit of mother position m: 0, 1 or erased. */
static unsigned int rx_at(const uint8_t *coded, size_t n_coded, size_t m, enum flrc_fec_rate rate)
{
	long p = flrc_fec_pos(m, rate);

	return (p < 0 || (size_t)p >= n_coded || coded[p] > 1U) ? FLRC_FEC_ERASED : coded[p];
}

/* Cost of each of the four mother pairs against what step t received. */
static void branch_costs(const uint8_t *coded, size_t n_coded, size_t t, enum flrc_fec_rate rate,
			 unsigned int cost[4])
{
	unsigned int a = rx_at(coded, n_coded, 2U * t, rate);
	unsigned int b = rx_at(coded, n_coded, 2U * t + 1U, rate);

	for (unsigned int p = 0; p < 4U; p++) {
		cost[p] = (a != FLRC_FEC_ERASED && a != (p >> 1) ? 1U : 0U) +
			  (b != FLRC_FEC_ERASED && b != (p & 1U) ? 1U : 0U);
	}
}

/* One trellis step: new metrics from old, the survivor word of the step. */
static uint64_t trellis_step(const uint16_t *old, uint16_t *next, const unsigned int cost[4])
{
	uint64_t surv = 0;

	for (unsigned int ns = 0; ns < K_STATES; ns++) {
		unsigned int b = ns >> 5, best = METRIC_INF, pick = 0;

		for (unsigned int x = 0; x < 2U; x++) {
			unsigned int st = ((ns & 31U) << 1) | x;
			unsigned int m = old[st] + cost[mother_pair((b << 6) | st)];

			if (m < best) {
				best = m;
				pick = x;
			}
		}
		next[ns] = (uint16_t)best;
		surv |= (uint64_t)pick << ns;
	}
	return surv;
}

/* The Viterbi pass over @p steps inputs; ends in state 0 (the tail) or, when @p open, in the best
 * state. */
static unsigned int decode_steps(const uint8_t *coded, size_t n_coded, size_t steps, size_t n_out,
				 enum flrc_fec_rate rate, uint64_t *scratch, uint8_t *info,
				 bool open)
{
	uint16_t m0[K_STATES], m1[K_STATES];
	uint16_t *cur = m0, *nxt = m1, *tmp;
	unsigned int state = 0, metric;

	for (unsigned int s = 0; s < K_STATES; s++) {
		cur[s] = s == 0U ? 0U : METRIC_INF;
	}
	for (size_t t = 0; t < steps; t++) {
		unsigned int cost[4];

		branch_costs(coded, n_coded, t, rate, cost);
		scratch[t] = trellis_step(cur, nxt, cost);
		tmp = cur;
		cur = nxt;
		nxt = tmp;
	}
	for (unsigned int s = 0; open && s < K_STATES; s++) {
		state = cur[s] < cur[state] ? s : state;
	}
	metric = cur[state];
	for (size_t t = steps; t-- > 0;) {
		unsigned int x = (unsigned int)((scratch[t] >> state) & 1U);

		if (t < n_out) {
			info[t] = (uint8_t)(state >> 5);
		}
		state = ((state & 31U) << 1) | x;
	}
	return metric;
}

unsigned int flrc_fec_decode(const uint8_t *coded, size_t n_coded, size_t n_info,
			     enum flrc_fec_rate rate, uint64_t *scratch, uint8_t *info)
{
	return decode_steps(coded, n_coded, n_info + FLRC_FEC_TAIL, n_info, rate, scratch, info,
			    false);
}

unsigned int flrc_fec_decode_open(const uint8_t *coded, size_t n_coded, size_t steps, size_t n_info,
				  enum flrc_fec_rate rate, uint64_t *scratch, uint8_t *info)
{
	return decode_steps(coded, n_coded, steps, n_info, rate, scratch, info, true);
}
