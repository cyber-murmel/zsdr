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
/* Metric of a state not yet reached: far above any path (2 per step, 1100 steps), and low enough
 * that adding a branch cost to it never wraps the 16 bits. */
#define METRIC_INF 0x4000U

/* Position of mother bit r (0 to 5) of a 3/4 period among the kept bits, or -1. */
static const int8_t PUNCT34_POS[6] = {0, 1, 2, -1, -1, 3};

/* Kept bits of a 3/4 period before mother position r. */
static const uint8_t KEPT34_BEFORE[6] = {0, 1, 2, 3, 3, 3};

static unsigned int parity7(unsigned int word)
{
	word ^= word >> 4;
	word ^= word >> 2;
	word ^= word >> 1;
	return word & 1U;
}

/* The two mother code bits (g1 in bit 1, g2 in bit 0) of register value reg. */
static unsigned int mother_pair(unsigned int reg)
{
	return (parity7(reg & G1) << 1) | parity7(reg & G2);
}

/*
 * The mother pair on the branch into state next_state from the predecessor with the dropped
 * oldest bit @c x, at [next_state * 2 + x] (the register is the new input in bit 6 over
 * (next_state & 31) << 1 | x). The same as mother_pair(), built for the decoder's inner loop.
 */
static const uint8_t BRANCH_PAIR[2U * K_STATES] = {
	0, 3, 2, 1, 0, 3, 2, 1, 3, 0, 1, 2, 3, 0, 1, 2,
	3, 0, 1, 2, 3, 0, 1, 2, 0, 3, 2, 1, 0, 3, 2, 1,
	1, 2, 3, 0, 1, 2, 3, 0, 2, 1, 0, 3, 2, 1, 0, 3,
	2, 1, 0, 3, 2, 1, 0, 3, 1, 2, 3, 0, 1, 2, 3, 0,
	3, 0, 1, 2, 3, 0, 1, 2, 0, 3, 2, 1, 0, 3, 2, 1,
	0, 3, 2, 1, 0, 3, 2, 1, 3, 0, 1, 2, 3, 0, 1, 2,
	2, 1, 0, 3, 2, 1, 0, 3, 1, 2, 3, 0, 1, 2, 3, 0,
	1, 2, 3, 0, 1, 2, 3, 0, 2, 1, 0, 3, 2, 1, 0, 3,
};

long flrc_fec_pos(size_t mother_idx, enum flrc_fec_rate rate)
{
	int8_t kept;

	if (rate == FLRC_FEC_1_2) {
		return (long)mother_idx;
	}
	kept = PUNCT34_POS[mother_idx % 6U];
	return kept < 0 ? -1L : (long)((mother_idx / 6U) * 4U + (size_t)kept);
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
static unsigned int reg_at(const uint8_t *bits, size_t n_info, size_t step)
{
	unsigned int reg = 0;

	for (unsigned int age = 0; age < 7U; age++) {
		if (age <= step && step - age < n_info && bits[step - age] != 0U) {
			reg |= 1U << (6U - age);
		}
	}
	return reg;
}

size_t flrc_fec_encode(uint8_t *bits, size_t n_info, size_t cap, enum flrc_fec_rate rate)
{
	size_t n = flrc_fec_coded_bits(n_info, rate);

	if (n > cap) {
		return 0;
	}
	/* Backwards: the coded bits of input t land at or behind position t, and the inputs still
	 * to read are all before t. */
	for (size_t step = n_info + FLRC_FEC_TAIL; step-- > 0;) {
		unsigned int pair = mother_pair(reg_at(bits, n_info, step));
		long pos_g1 = flrc_fec_pos(2U * step, rate);
		long pos_g2 = flrc_fec_pos(2U * step + 1U, rate);

		if (pos_g2 >= 0) {
			bits[pos_g2] = (uint8_t)(pair & 1U);
		}
		if (pos_g1 >= 0) {
			bits[pos_g1] = (uint8_t)(pair >> 1);
		}
	}
	return n;
}

/* Received bit of mother position m: 0, 1 or erased. */
static unsigned int rx_at(const uint8_t *coded, size_t n_coded, size_t mother_idx,
			  enum flrc_fec_rate rate)
{
	long pos = flrc_fec_pos(mother_idx, rate);

	return (pos < 0 || (size_t)pos >= n_coded || coded[pos] > 1U) ? FLRC_FEC_ERASED : coded[pos];
}

/* Cost of each of the four mother pairs against what step t received. */
static void branch_costs(const uint8_t *coded, size_t n_coded, size_t step, enum flrc_fec_rate rate,
			 unsigned int cost[4])
{
	unsigned int rx_g1 = rx_at(coded, n_coded, 2U * step, rate);
	unsigned int rx_g2 = rx_at(coded, n_coded, 2U * step + 1U, rate);

	for (unsigned int pair = 0; pair < 4U; pair++) {
		cost[pair] = (rx_g1 != FLRC_FEC_ERASED && rx_g1 != (pair >> 1) ? 1U : 0U) +
			     (rx_g2 != FLRC_FEC_ERASED && rx_g2 != (pair & 1U) ? 1U : 0U);
	}
}

/*
 * One trellis step: new metrics from old, the survivor word of the step.
 *
 * Butterfly j joins the predecessors 2j and 2j + 1 to the next states j and j + 32. Both
 * generators tap the newest and the oldest register bit, so the four branches of a butterfly cost
 * cost[label] and cost[label ^ 3] crosswise, with the label of the branch 2j -> j.
 */
static uint64_t trellis_step(const uint16_t *old, uint16_t *next, const unsigned int cost[4])
{
	uint32_t surv_low = 0, surv_high = 0;

	for (unsigned int node = 0; node < K_STATES / 2U; node++) {
		const unsigned int label = BRANCH_PAIR[2U * node];
		const unsigned int straight = cost[label], crossed = cost[label ^ 3U];
		const unsigned int from_even = old[2U * node], from_odd = old[2U * node + 1U];
		const unsigned int low_even = from_even + straight, low_odd = from_odd + crossed;
		const unsigned int high_even = from_even + crossed, high_odd = from_odd + straight;

		next[node] = (uint16_t)(low_odd < low_even ? low_odd : low_even);
		next[node + 32U] = (uint16_t)(high_odd < high_even ? high_odd : high_even);
		surv_low |= (uint32_t)(low_odd < low_even) << node;
		surv_high |= (uint32_t)(high_odd < high_even) << node;
	}
	return ((uint64_t)surv_high << 32) | surv_low;
}

/* The Viterbi pass over @p steps inputs; ends in state 0 (the tail) or, when @p open, in the best
 * state. */
static unsigned int decode_steps(const uint8_t *coded, size_t n_coded, size_t steps, size_t n_out,
				 enum flrc_fec_rate rate, uint64_t *scratch, uint8_t *info,
				 bool open)
{
	uint16_t metrics_a[K_STATES], metrics_b[K_STATES];
	uint16_t *cur = metrics_a, *nxt = metrics_b, *swap;
	unsigned int state = 0, metric;

	for (unsigned int idx = 0; idx < K_STATES; idx++) {
		cur[idx] = idx == 0U ? 0U : METRIC_INF;
	}
	for (size_t step = 0; step < steps; step++) {
		unsigned int cost[4];

		branch_costs(coded, n_coded, step, rate, cost);
		scratch[step] = trellis_step(cur, nxt, cost);
		swap = cur;
		cur = nxt;
		nxt = swap;
	}
	for (unsigned int idx = 0; open && idx < K_STATES; idx++) {
		state = cur[idx] < cur[state] ? idx : state;
	}
	metric = cur[state];
	for (size_t step = steps; step-- > 0;) {
		unsigned int oldest = (unsigned int)((scratch[step] >> state) & 1U);

		if (step < n_out) {
			info[step] = (uint8_t)(state >> 5);
		}
		state = ((state & 31U) << 1) | oldest;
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
