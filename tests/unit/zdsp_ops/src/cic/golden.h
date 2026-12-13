/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Recorded from the callers' own code at commit d80656b9 (diag_cic_run, the rx cic) over inputs.h.
 */

#ifndef ZDSP_CIC_GOLDEN_H_
#define ZDSP_CIC_GOLDEN_H_

struct diag_rec {
	uint32_t rate, pairs, crc;
	enum cic_pattern pattern;
};

static const struct diag_rec diag_recs[] = {
	{8, 9, 0x85237f36, CIC_RANDOM},
	{8, 9, 0x4eaee9f8, CIC_ALL_MAX},
	{8, 9, 0x60e5f0bf, CIC_ALL_MIN},
	{8, 9, 0xe33319ff, CIC_ALTERNATING},
	{17, 9, 0x427a7d09, CIC_RANDOM},
	{17, 9, 0xc7a639ed, CIC_ALL_MAX},
	{17, 9, 0x2de575ff, CIC_ALL_MIN},
	{17, 9, 0xe7e311ab, CIC_ALTERNATING},
	{255, 9, 0x5999e513, CIC_RANDOM},
	{255, 9, 0xb70479de, CIC_ALL_MAX},
	{255, 9, 0xa10e4f94, CIC_ALL_MIN},
	{255, 9, 0x244c1181, CIC_ALTERNATING},
};

struct rx_rec {
	unsigned int decimation;
	size_t max_out, outputs;
	uint32_t crc;
	enum cic_pattern pattern;
};

static const struct rx_rec rx_recs[] = {
	{2, 200, 37, 0xa4fc4027, CIC_RANDOM},
	{2, 10, 10, 0xdc128c3b, CIC_RANDOM},
	{2, 200, 37, 0x49387bef, CIC_ALL_MAX},
	{2, 10, 10, 0x1893e127, CIC_ALL_MAX},
	{2, 200, 37, 0x500b3847, CIC_ALL_MIN},
	{2, 10, 10, 0x71547351, CIC_ALL_MIN},
	{2, 200, 37, 0x5c929993, CIC_ALTERNATING},
	{2, 10, 10, 0x45b7ba6a, CIC_ALTERNATING},
	{3, 200, 37, 0xd02881f2, CIC_RANDOM},
	{3, 10, 10, 0xf5ef8e22, CIC_RANDOM},
	{3, 200, 37, 0x00e11b02, CIC_ALL_MAX},
	{3, 10, 10, 0x44212f88, CIC_ALL_MAX},
	{3, 200, 37, 0x500b3847, CIC_ALL_MIN},
	{3, 10, 10, 0x71547351, CIC_ALL_MIN},
	{3, 200, 37, 0x30c18fa3, CIC_ALTERNATING},
	{3, 10, 10, 0x036018d0, CIC_ALTERNATING},
	{4, 200, 37, 0x37dd3a0a, CIC_RANDOM},
	{4, 10, 10, 0xe503afc0, CIC_RANDOM},
	{4, 200, 37, 0x49387bef, CIC_ALL_MAX},
	{4, 10, 10, 0x1893e127, CIC_ALL_MAX},
	{4, 200, 37, 0x500b3847, CIC_ALL_MIN},
	{4, 10, 10, 0x71547351, CIC_ALL_MIN},
	{4, 200, 37, 0x5c929993, CIC_ALTERNATING},
	{4, 10, 10, 0x45b7ba6a, CIC_ALTERNATING},
	{16, 200, 37, 0x699d8827, CIC_RANDOM},
	{16, 10, 10, 0xe5e636ac, CIC_RANDOM},
	{16, 200, 37, 0x49387bef, CIC_ALL_MAX},
	{16, 10, 10, 0x1893e127, CIC_ALL_MAX},
	{16, 200, 37, 0x500b3847, CIC_ALL_MIN},
	{16, 10, 10, 0x71547351, CIC_ALL_MIN},
	{16, 200, 37, 0x5c929993, CIC_ALTERNATING},
	{16, 10, 10, 0x45b7ba6a, CIC_ALTERNATING},
	{160, 200, 37, 0x5f286f9a, CIC_RANDOM},
	{160, 10, 10, 0xc5efc32a, CIC_RANDOM},
	{160, 200, 37, 0x00e11b02, CIC_ALL_MAX},
	{160, 10, 10, 0x44212f88, CIC_ALL_MAX},
	{160, 200, 37, 0x500b3847, CIC_ALL_MIN},
	{160, 10, 10, 0x71547351, CIC_ALL_MIN},
	{160, 200, 37, 0x5c929993, CIC_ALTERNATING},
	{160, 10, 10, 0x45b7ba6a, CIC_ALTERNATING},
};

#endif /* ZDSP_CIC_GOLDEN_H_ */
