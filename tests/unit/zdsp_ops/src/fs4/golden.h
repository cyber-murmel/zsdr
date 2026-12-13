/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Recorded from the ring's own scalar step (fir_scalar of lib/zsdr/src/zsdr_ring.c at commit d80656b9) over
 * inputs.h: the CRC-32 of the I plane then the Q plane of 8 * groups samples whose stream index starts at
 * offset (mod 4).
 */

#ifndef ZDSP_FS4_GOLDEN_H_
#define ZDSP_FS4_GOLDEN_H_

struct fs4_rec {
	unsigned int groups, offset;
	enum fs4_pattern pattern;
	uint32_t crc;
};

static const struct fs4_rec fs4_recs[] = {
	{1, 0, FS4_RANDOM, 0x84dd1150},
	{1, 0, FS4_ALL_MAX, 0x49f89ffd},
	{1, 0, FS4_ALL_MIN, 0x0adaa698},
	{1, 0, FS4_ALTERNATING, 0x2ea48a9b},
	{2, 0, FS4_RANDOM, 0x6de7f785},
	{2, 0, FS4_ALL_MAX, 0xd9dac6e3},
	{2, 0, FS4_ALL_MIN, 0x507a1d4c},
	{2, 0, FS4_ALTERNATING, 0xddcd9094},
	{3, 0, FS4_RANDOM, 0x2ac65947},
	{3, 1, FS4_RANDOM, 0x197f8c8e},
	{3, 2, FS4_RANDOM, 0xa81bbea6},
	{3, 3, FS4_RANDOM, 0x423166c2},
	{3, 0, FS4_ALL_MAX, 0x36ef7958},
	{3, 1, FS4_ALL_MAX, 0x526d900e},
	{3, 2, FS4_ALL_MAX, 0xa4ca3548},
	{3, 3, FS4_ALL_MAX, 0xc048dc1e},
	{3, 0, FS4_ALL_MIN, 0x78236ac3},
	{3, 1, FS4_ALL_MIN, 0x78236ac3},
	{3, 2, FS4_ALL_MIN, 0x78236ac3},
	{3, 3, FS4_ALL_MIN, 0x78236ac3},
	{3, 0, FS4_ALTERNATING, 0x1c89eba8},
	{3, 1, FS4_ALTERNATING, 0x5e487514},
	{3, 2, FS4_ALTERNATING, 0xcb6d6b6a},
	{3, 3, FS4_ALTERNATING, 0x1b89b9c6},
	{8, 0, FS4_RANDOM, 0xe0c97d1c},
	{8, 0, FS4_ALL_MAX, 0x15290f47},
	{8, 0, FS4_ALL_MIN, 0xff93393a},
	{8, 0, FS4_ALTERNATING, 0xd570c40b},
	{33, 0, FS4_RANDOM, 0x59c92553},
	{33, 0, FS4_ALL_MAX, 0x9d25d192},
	{33, 0, FS4_ALL_MIN, 0x0d356386},
	{33, 0, FS4_ALTERNATING, 0x57258355},
};

#endif /* ZDSP_FS4_GOLDEN_H_ */
