/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of lib/dsp/cic (include/zdsp/cic.h) on native_sim: the CIC core gives what the callers' own
 * code gave before they shared it, bit for bit (golden.h, recorded from commit d80656b9, inputs.h):
 * the diagnostic bus's diag_cic_run (real header, in chunks that cut the decimation grid) and the
 * receiver's decimator. The receiver's loop is static in lib/zsdr/src/zsdr_rx.c, which needs the
 * radio: rx_decimate() below repeats its thin code (unpacking, scale, clamp, settle drop) around the
 * core; that the file's own code matches it is checked by the disassembly diff and on the board.
 */

#include <string.h>

#include <zephyr/ztest.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/util.h>

#include <zdsp/cic.h>

#include "zsdr_diag_dsp.h"

#include "inputs.h"
#include "golden.h"

#define RX_CIC_STAGES 3U
#define DIAG_BOXES_PER_RATE 12U
#define RX_OUTPUTS 40U

struct iq16 {
	int16_t i, q;
};

static uint32_t words[4U * (DIAG_BOXES_PER_RATE * DIAG_CIC_R_MAX + 7U)];
static int32_t diag_out[2U * (DIAG_BOXES_PER_RATE * DIAG_CIC_R_MAX + 7U)];
static struct iq16 rx_out[200];

/* The size of the k-th chunk of boxes: odd sizes and the decimation's neighbours, to cut its grid. */
static uint32_t chunk_boxes(size_t k, uint32_t rate)
{
	switch (k % 7U) {
	case 0: return 1U;
	case 1: return 3U;
	case 2: return 50U;
	case 3: return rate - 1U;
	case 4: return rate;
	case 5: return rate + 1U;
	default: return 7U;
	}
}

ZTEST(zdsp_cic, test_diag_matches_the_old_diag_cic_run)
{
	for (size_t rec = 0; rec < ARRAY_SIZE(diag_recs); rec++) {
		const struct diag_rec *golden = &diag_recs[rec];
		const size_t boxes = DIAG_BOXES_PER_RATE * golden->rate + 7U;
		struct diag_cic cic;
		size_t pairs = 0, done = 0, chunk = 0;
		uint32_t crc = 0;

		cic_fill_words(words, 4U * boxes, golden->pattern, 0);
		diag_cic_init(&cic, golden->rate);
		while (done < boxes) {
			const size_t take = MIN(chunk_boxes(chunk++, golden->rate), boxes - done);
			const size_t got = diag_cic_run(&cic, &words[4U * done], DIAG_BOX * take, diag_out);

			crc = crc32_ieee_update(crc, (const uint8_t *)diag_out, 8U * got);
			pairs += got;
			done += take;
		}
		zassert_equal(pairs, golden->pairs, "record %u rate %u pairs %u", rec, golden->rate, pairs);
		zassert_equal(crc, golden->crc, "record %u rate %u pattern %d crc 0x%08x", rec, golden->rate,
			      golden->pattern, crc);
	}
}

/* The thin code of zsdr_rx.c's cic() around the core. */
static size_t rx_decimate(const uint32_t *input, size_t count, unsigned int decimation, struct iq16 *out,
			  size_t max_out)
{
	struct zdsp_cic3 chan_i = {0}, chan_q = {0};
	int64_t scale64 = ((int64_t)64 << 32) / ((int64_t)decimation * decimation * decimation);
	unsigned int pre = 0;
	size_t out_count = 0, outs = count / decimation;

	while (scale64 > INT32_MAX) {
		scale64 >>= 1;
		pre++;
	}
	const int32_t scale = (int32_t)scale64;

	for (size_t k = 0; k < outs; k++) {
		const uint32_t *block = &input[k * decimation];

		for (unsigned int j = 0; j < decimation; j++) {
			zdsp_cic3_integrate(&chan_i, (int32_t)(block[j] << 12) >> 22);
			zdsp_cic3_integrate(&chan_q, (int32_t)(block[j] << 22) >> 22);
		}
		int32_t diff_i = zdsp_cic3_comb(&chan_i), diff_q = zdsp_cic3_comb(&chan_q);

		if (k >= RX_CIC_STAGES && out_count < max_out) {
			int32_t scaled_i = (int32_t)(((int64_t)(int32_t)((uint32_t)diff_i << pre) * scale) >> 32);
			int32_t scaled_q = (int32_t)(((int64_t)(int32_t)((uint32_t)diff_q << pre) * scale) >> 32);

			out[out_count].i = (int16_t)CLAMP(scaled_i, INT16_MIN, INT16_MAX);
			out[out_count].q = (int16_t)CLAMP(scaled_q, INT16_MIN, INT16_MAX);
			out_count++;
		}
	}
	return out_count;
}

ZTEST(zdsp_cic, test_rx_matches_the_old_decimator)
{
	for (size_t rec = 0; rec < ARRAY_SIZE(rx_recs); rec++) {
		const struct rx_rec *golden = &rx_recs[rec];
		const size_t count = (size_t)golden->decimation * RX_OUTPUTS;
		size_t outputs;

		cic_fill_words(words, count, golden->pattern, 1);
		memset(rx_out, 0, sizeof(rx_out));
		outputs = rx_decimate(words, count, golden->decimation, rx_out, golden->max_out);
		zassert_equal(outputs, golden->outputs, "record %u decimation %u", rec, golden->decimation);
		zassert_equal(crc32_ieee((const uint8_t *)rx_out, sizeof(struct iq16) * outputs), golden->crc,
			      "record %u decimation %u pattern %d", rec, golden->decimation, golden->pattern);
	}
}

ZTEST_SUITE(zdsp_cic, NULL, NULL, NULL, NULL, NULL);
