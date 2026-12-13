/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What the callers' atan2 code gave, recorded from commit 36be4d04 (before lib/dsp/atan2), on the pairs of
 * pattern.h: dec_angle of apps/pcap/src/dec_util.h in bangle (the divide path; the reciprocal path with
 * the float clz recorded the same, which the test checks against its own table), zsdr_fsk_angle of
 * apps/micropython/cmod/zsdr_fsk.c in down, dec_step in step, atan2_q16 of lib/gfsk/gfsk_d2.c in q16
 * and atan2_rad of lib/gfsk/gfsk_rate.c in rad (two scales of each pair, folded). An edge record is the
 * CRC-32 (IEEE) of the outputs over the edge pairs in order; a level record the CRC-32 of the outputs over
 * the random pairs of one magnitude level, as 32 bit words in memory order. Do not edit by hand: a changed
 * line is a changed result.
 */

#ifndef ZDSP_ATAN2_GOLDEN_H_
#define ZDSP_ATAN2_GOLDEN_H_

#include <stdint.h>

#include "pattern.h"

#define BANGLE_EDGE_CRC 0x2e8eedc8U
static const uint32_t bangle_level_crc[ATAN_LEVELS32] = {
	0xd16b0e0bU, 0x6a3c5b2fU, 0x5818c372U, 0xb905693bU, 0x69bd8e97U,
	0x3e39dcdfU, 0xa4e6a8bfU, 0x953cb0baU, 0x5e43853dU, 0xc426585fU,
	0x9b839f18U, 0x6fe5fe17U, 0x0a0ece55U, 0xa6842949U, 0xa303a37aU,
	0xd217445aU, 0xeede16ffU, 0x35eb936cU, 0x50ced5c0U, 0x8a8a0591U,
	0x8396cbd8U, 0x986f0303U, 0x00d452bbU, 0x31efd500U, 0x66c17787U,
	0x6614aecbU, 0x856459b1U, 0xe58c7c0cU, 0x01933a45U, 0x13ef9690U,
	0x7eccd736U,
};
#define DOWN_EDGE_CRC 0xe7013cbaU
static const uint32_t down_level_crc[ATAN_LEVELS32] = {
	0x3e62581eU, 0x92cebaf3U, 0x3ebab626U, 0xd1a1ed85U, 0x0ca7de4cU,
	0x4ef39c9cU, 0x42bda0dcU, 0xb962c5cfU, 0xc13dc714U, 0x57aa249dU,
	0xf0a9b597U, 0xe78314d4U, 0xdd013966U, 0xcbe11cd0U, 0x40deb20fU,
	0x4733c40fU, 0xb320fd18U, 0x24adb5a0U, 0xdcc7eb08U, 0x847e6382U,
	0x4d68ed67U, 0xf2b5f0b5U, 0x89785f3eU, 0x170dcebeU, 0x5d68c3afU,
	0x8616681cU, 0xb3eea912U, 0x1255e985U, 0xb28c8cf6U, 0xd57d7049U,
	0xb3c78766U,
};
#define RAD_EDGE_CRC 0xf53b67c8U
static const uint32_t rad_level_crc[ATAN_LEVELS32] = {
	0x254d6a92U, 0x5ea72c66U, 0x3c87d1e4U, 0x1fd8793aU, 0x11916e97U,
	0xa201fb86U, 0xa7072719U, 0x1c48d8b9U, 0xe03c9464U, 0x6947ea0fU,
	0x4d31f9e9U, 0x28ab3d17U, 0xe9e7c09fU, 0xc6ae883aU, 0xf0401aa5U,
	0xb8bf62a7U, 0x7471d05eU, 0xcb2efeb3U, 0x8666b8c9U, 0x119e86c1U,
	0xc4d052eeU, 0xd6afcf9aU, 0x367cd3f7U, 0x40a04777U, 0x0741001fU,
	0x3d2c1b22U, 0xcf64ef2eU, 0x39c94284U, 0x6ee0a80eU, 0x4ca4f972U,
	0xbde9735bU,
};
#define Q16_EDGE_CRC 0x417ac6baU
static const uint32_t q16_level_crc[ATAN_LEVELS64] = {
	0x84a50c8eU, 0x65796eceU, 0x8d9466b8U, 0xc1463a0fU, 0x4ba5c49bU,
	0x36d4b92cU, 0xfb391250U, 0xb0f934dfU, 0xc7a486bfU, 0x466aae39U,
	0xf92fef74U, 0x9f6633f4U, 0xa18cb8d8U, 0x3bc92b7aU, 0x2d4df6ecU,
	0xd7483903U, 0x2c7fcd75U, 0x513cf706U, 0x8b3ee260U, 0x13fa55acU,
	0x534877d5U, 0x2f5cd074U, 0x5cfa35e8U, 0x121e2c53U, 0x859333d3U,
	0x1775bf57U, 0xb3921982U, 0xfc475eb4U, 0xb6535495U, 0xe0ad43f1U,
	0x4eb67d32U, 0xc7a813c2U, 0x7d5c941bU, 0x1c28e029U, 0x32005bd7U,
	0x67fb349cU, 0x3a4b9aa0U, 0x91a6a425U, 0x98c98148U, 0xc16b66b7U,
	0x480f1d13U, 0xd5b41ef8U, 0xc9e3849fU, 0x5237e8afU, 0x9bd56573U,
	0x0ce95b12U, 0x9816e05bU, 0x6a3fe623U,
};
#define STEP_EDGE_CRC 0x4c656c5aU
static const uint32_t step_level_crc[ATAN_LEVELS16] = {
	0xb153f33aU, 0x04b46844U, 0x183bbfb9U, 0xda22b2bdU, 0xda833498U,
	0x57c50b57U, 0x13221e68U, 0xdd8bbc9eU, 0xb6f172e4U, 0xd885219fU,
	0x5cd19d54U, 0x7b9c4f87U, 0x5abccfdfU, 0xa2551d8bU, 0xde9c14d8U,
};

#endif /* ZDSP_ATAN2_GOLDEN_H_ */
