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

#include <limits.h>
#include <stdbool.h>
#include <string.h>
#include <zephyr/init.h>
#include <zephyr/sys/util.h>
#include <zsdr/flrc_fec.h>
#ifdef FLRC_FEC_PIE
#include <zdsp/zdsp.h>

/* flrc_fec_pie.S */
void flrc_fec_pie_steps(int16_t *work, const uint8_t *sel, uint32_t steps, uint64_t *surv,
			const void *tab);
#endif

#define K_STATES   64U
#define G1         0x5BU /* 0b1011011 */
#define G2         0x79U /* 0b1111001 */
/* Metric of a state not yet reached: far above any path (2 per step, 1100 steps), and low enough
 * that adding a branch cost to it never wraps the 16 bits. */
#define METRIC_INF 0x4000U
/* The most steps whose metrics stay below the int16 limit (the vector adds saturate, the C twin
 * would wrap: below it they agree). */
#define MAX_STEPS ((0x7FFFU - METRIC_INF) / 2U)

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

	if (pos < 0 || (size_t)pos >= n_coded || coded[pos] > 1U) {
		return FLRC_FEC_ERASED;
	}
	return coded[pos];
}

/* What the receiver knows of one mother bit: 0, 1 or erased (2), the three classes of a pair. */
#define RX_CLASSES 3U

static unsigned int rx_class(unsigned int rx)
{
	return rx == FLRC_FEC_ERASED ? 2U : rx;
}

/*
 * The trellis kernel's layout (flrc_fec_pie.S; trellis_steps_model() is its C twin). The metrics
 * of the 64 states are kept as the 32 even-numbered (E) and the 32 odd-numbered (O) ones, eight
 * to a chunk: butterfly j joins E[j] and O[j] to the next states j and j + 32.
 */
#define LANES       8U
#define CHUNKS      (K_STATES / 2U / LANES)
#define WORK_HALVES 128U /* int16 of the work area: the metrics, then the scratch of the step */
#define PIE_CHECK_TRIALS 20U /* trials of flrc_fec_pie_check() */
#define CHUNK_STEPS 32U  /* trellis steps a call of the kernel (a stretch with interrupts off) */

/* Per received class pair (3 x 3) the branch costs of the 32 butterflies: straight (the branch
 * 2j -> j and 2j + 1 -> j + 32) and crossed, in chunks of eight. */
struct cost_tab {
	int16_t cost[RX_CLASSES * RX_CLASSES][CHUNKS][2][LANES];
	int16_t weight[LANES]; /* 1, 2, 4 .. 128: packs the compare lanes to a byte */
} __aligned(16);

static struct cost_tab cost_tab;

static int cost_tab_build(void)
{
	for (unsigned int sel = 0; sel < RX_CLASSES * RX_CLASSES; sel++) {
		for (unsigned int node = 0; node < K_STATES / 2U; node++) {
			unsigned int label = BRANCH_PAIR[2U * node];
			unsigned int rx_g1 = sel / RX_CLASSES, rx_g2 = sel % RX_CLASSES;
			int16_t *cell = cost_tab.cost[sel][node / LANES][0];

			for (unsigned int side = 0; side < 2U; side++) {
				unsigned int pair = label ^ (side != 0U ? 3U : 0U);

				cell[side * LANES + node % LANES] =
					(int16_t)((rx_g1 != 2U && rx_g1 != (pair >> 1) ? 1U : 0U) +
						  (rx_g2 != 2U && rx_g2 != (pair & 1U) ? 1U : 0U));
			}
		}
	}
	for (unsigned int lane = 0; lane < LANES; lane++) {
		cost_tab.weight[lane] = (int16_t)(1U << lane);
	}
	return 0;
}

/* The class pair of step t's two received mother bits. */
static uint8_t step_sel(const uint8_t *coded, size_t n_coded, size_t step, enum flrc_fec_rate rate)
{
	unsigned int rx_g1 = rx_class(rx_at(coded, n_coded, 2U * step, rate));
	unsigned int rx_g2 = rx_class(rx_at(coded, n_coded, 2U * step + 1U, rate));

	return (uint8_t)(rx_g1 * RX_CLASSES + rx_g2);
}

/* Index of state s's metric in the work area. */
static unsigned int work_index(unsigned int state)
{
	const unsigned int node = state >> 1;

	return (node / LANES) * 2U * LANES + (state & 1U) * LANES + node % LANES;
}

/* The C twin of flrc_fec_pie_steps(): the same arithmetic on the same layout. */
static void trellis_steps_model(int16_t *work, const uint8_t *sel, uint32_t steps, uint64_t *surv)
{
	for (uint32_t step = 0; step < steps; step++) {
		int16_t half[2][K_STATES / 2U];
		uint32_t bits[2] = {0, 0};

		for (unsigned int node = 0; node < K_STATES / 2U; node++) {
			const unsigned int chunk = node / LANES, lane = node % LANES;
			const int16_t *cost = cost_tab.cost[sel[step]][chunk][0];
			const int from_even = work[chunk * 2U * LANES + lane];
			const int from_odd = work[chunk * 2U * LANES + LANES + lane];
			const int straight = cost[lane], crossed = cost[LANES + lane];
			const int low_even = from_even + straight, low_odd = from_odd + crossed;
			const int high_even = from_even + crossed, high_odd = from_odd + straight;

			half[0][node] = (int16_t)(low_odd < low_even ? low_odd : low_even);
			half[1][node] = (int16_t)(high_odd < high_even ? high_odd : high_even);
			bits[0] |= (uint32_t)(low_odd < low_even) << node;
			bits[1] |= (uint32_t)(high_odd < high_even) << node;
		}
		surv[step] = ((uint64_t)bits[1] << 32) | bits[0];
		for (unsigned int node = 0; node < K_STATES / 2U; node++) { /* ee.vunzip.16 */
			const unsigned int chunk = node / LANES, lane = node % LANES;
			const int16_t *src = half[chunk / 2U] + (chunk % 2U) * 2U * LANES;

			work[chunk * 2U * LANES + lane] = src[2U * lane];
			work[chunk * 2U * LANES + LANES + lane] = src[2U * lane + 1U];
		}
	}
}

#ifdef FLRC_FEC_PIE
/* False after a failed selftest (flrc_fec_pie_check()): the C twin takes over. */
static volatile bool pie_usable = true;

static void trellis_steps_pie(int16_t *work, const uint8_t *sel, uint32_t steps, uint64_t *surv)
{
	unsigned int key = zdsp_vec_begin();

	flrc_fec_pie_steps(work, sel, steps, surv, &cost_tab);
	zdsp_vec_end(key);
}
#endif

static void trellis_steps(int16_t *work, const uint8_t *sel, uint32_t steps, uint64_t *surv)
{
#ifdef FLRC_FEC_PIE
	if (pie_usable) {
		trellis_steps_pie(work, sel, steps, surv);
		return;
	}
#endif
	trellis_steps_model(work, sel, steps, surv);
}

/* The Viterbi pass over @p steps inputs; ends in state 0 (the tail) or, when @p open, in the best
 * state. */
static unsigned int decode_steps(const uint8_t *coded, size_t n_coded, size_t steps, size_t n_out,
				 enum flrc_fec_rate rate, uint64_t *scratch, uint8_t *info,
				 bool open)
{
	int16_t work[WORK_HALVES] __aligned(16);
	unsigned int state = 0, metric;

	if (steps > MAX_STEPS) {
		return UINT_MAX;
	}

	for (unsigned int idx = 0; idx < K_STATES; idx++) {
		work[work_index(idx)] = idx == 0U ? 0 : (int16_t)METRIC_INF;
	}
	for (size_t first = 0; first < steps; first += CHUNK_STEPS) {
		uint8_t sel[CHUNK_STEPS];
		const uint32_t count = (uint32_t)MIN(steps - first, (size_t)CHUNK_STEPS);

		for (uint32_t i = 0; i < count; i++) {
			sel[i] = step_sel(coded, n_coded, first + i, rate);
		}
		trellis_steps(work, sel, count, scratch + first);
	}
	for (unsigned int idx = 0; open && idx < K_STATES; idx++) {
		state = work[work_index(idx)] < work[work_index(state)] ? idx : state;
	}
	metric = (unsigned int)work[work_index(state)];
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

#ifdef FLRC_FEC_PIE
unsigned int flrc_fec_pie_selftest(unsigned int trials)
{
	int16_t work[2][WORK_HALVES] __aligned(16);
	uint64_t surv[2][CHUNK_STEPS];
	uint8_t sel[CHUNK_STEPS];
	uint32_t seed = 12345U;
	unsigned int bad = 0;

	for (unsigned int trial = 0; trial < trials; trial++) {
		for (unsigned int idx = 0; idx < K_STATES; idx++) {
			seed = seed * 1664525U + 1013904223U;
			work[0][work_index(idx)] = (int16_t)((seed >> 16) % 1500U);
			work[1][work_index(idx)] = work[0][work_index(idx)];
		}
		for (unsigned int i = 0; i < CHUNK_STEPS; i++) {
			seed = seed * 1664525U + 1013904223U;
			sel[i] = (uint8_t)((seed >> 16) % (RX_CLASSES * RX_CLASSES));
		}
		trellis_steps_model(work[0], sel, CHUNK_STEPS, surv[0]);
		trellis_steps_pie(work[1], sel, CHUNK_STEPS, surv[1]);
		bad += (memcmp(surv[0], surv[1], sizeof(surv[0])) != 0 ||
			memcmp(work[0], work[1], sizeof(int16_t) * K_STATES) != 0) ? 1U : 0U;
	}
	return bad;
}

unsigned int flrc_fec_pie_check(void)
{
	const unsigned int bad = flrc_fec_pie_selftest(PIE_CHECK_TRIALS);

	pie_usable = bad == 0U;
	return bad;
}

bool flrc_fec_pie_active(void)
{
	return pie_usable;
}
#endif


/* Before any thread runs: nothing builds the table lazily, so no thread can race on it. */
SYS_INIT(cost_tab_build, POST_KERNEL, 0);
