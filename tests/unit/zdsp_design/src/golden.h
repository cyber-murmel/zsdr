/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What the callers' design code gave on their real parameters, recorded from commit 82f336b3 (the
 * copies in zsdr_dsp.h, zsdr_pfb.c, zsdr_ring.c, zsdr_chancap_dsp.h, zsdr_paced.c, zdsp/rs.h and the
 * tests' and host simulators' lowpass loops, before lib/dsp/design). A table is its length, the
 * CRC-32 (IEEE) of its bytes in memory order, and the bit patterns of its first and last value. Do not
 * edit by hand: a changed line is a changed result.
 */

#ifndef ZDSP_DESIGN_GOLDEN_H_
#define ZDSP_DESIGN_GOLDEN_H_

#include <stdint.h>

/* The fields every record ends in. */
#define GOLD_TABLE_FIELDS uint32_t n; uint32_t crc; uint64_t first; uint64_t last

struct gold {
	GOLD_TABLE_FIELDS;
};
struct gold_prim {
	int kind;
	uint32_t span;
	GOLD_TABLE_FIELDS;
};
struct gold_pfb {
	unsigned int channels, taps_per_branch;
	float stop_db, gain;
	GOLD_TABLE_FIELDS;
};
struct gold_ring {
	unsigned int decimation, taps;
	GOLD_TABLE_FIELDS;
};
struct gold_chancap {
	unsigned int taps;
	float cutoff, atten_db;
	GOLD_TABLE_FIELDS;
};
struct gold_paced {
	unsigned int interp;
	int16_t coef[64];
};
struct gold_rs {
	double spc;
	unsigned int nt, stride, phases;
	double hw, cutoff, off;
	GOLD_TABLE_FIELDS;
};
struct gold_lp {
	unsigned int rx_div;
	GOLD_TABLE_FIELDS;
	uint64_t sum;
};
struct gold_cutoff {
	double cutoff;
	uint32_t count;
	GOLD_TABLE_FIELDS;
};
struct gold_sort {
	double width_hz;
	GOLD_TABLE_FIELDS;
};

static const struct gold_prim gold_window[] = {
	{.kind = 0, .span = 17, .n = 18, .crc = 0xECE3C879u, .first = 0x3DA3D70Cull, .last = 0x3DA3D70Cull},
	{.kind = 0, .span = 26, .n = 27, .crc = 0xA533BCC8u, .first = 0x3DA3D70Cull, .last = 0x3DA3D70Cull},
	{.kind = 0, .span = 63, .n = 64, .crc = 0xA40B5F72u, .first = 0x3DA3D70Cull, .last = 0x3DA3D70Cull},
	{.kind = 0, .span = 1023, .n = 1024, .crc = 0xE252F5A4u, .first = 0x3DA3D70Cull, .last = 0x3DA3D70Cull},
	{.kind = 1, .span = 17, .n = 18, .crc = 0x6BC3BF7Fu, .first = 0x0ull, .last = 0x0ull},
	{.kind = 1, .span = 26, .n = 27, .crc = 0x9E8D8B54u, .first = 0x0ull, .last = 0x0ull},
	{.kind = 1, .span = 63, .n = 64, .crc = 0xD55DF490u, .first = 0x0ull, .last = 0x0ull},
	{.kind = 1, .span = 1023, .n = 1024, .crc = 0xB91F87D1u, .first = 0x0ull, .last = 0x0ull},
	{.kind = 2, .span = 17, .n = 18, .crc = 0x493EF565u, .first = 0xB2800000ull, .last = 0xB2800000ull},
	{.kind = 2, .span = 26, .n = 27, .crc = 0xF92C67A7u, .first = 0xB2800000ull, .last = 0xB2800000ull},
	{.kind = 2, .span = 63, .n = 64, .crc = 0x96AF33F1u, .first = 0xB2800000ull, .last = 0xB2800000ull},
	{.kind = 2, .span = 1023, .n = 1024, .crc = 0xBE616DA4u, .first = 0xB2800000ull, .last = 0xB2800000ull},
	{.kind = 3, .span = 17, .n = 18, .crc = 0xF440543Eu, .first = 0x3F800000ull, .last = 0x3F800000ull},
	{.kind = 3, .span = 26, .n = 27, .crc = 0x19FE6ECCu, .first = 0x3F800000ull, .last = 0x3F800000ull},
	{.kind = 3, .span = 63, .n = 64, .crc = 0xB68DCAA8u, .first = 0x3F800000ull, .last = 0x3F800000ull},
	{.kind = 3, .span = 1023, .n = 1024, .crc = 0x69A164BCu, .first = 0x3F800000ull, .last = 0x3F800000ull},
	{.kind = 4, .span = 17, .n = 18, .crc = 0xE7FAC478u, .first = 0x387B8700ull, .last = 0x387B8700ull},
	{.kind = 4, .span = 26, .n = 27, .crc = 0x80AEC0DDu, .first = 0x387B8700ull, .last = 0x387B8700ull},
	{.kind = 4, .span = 63, .n = 64, .crc = 0xF759E4F9u, .first = 0x387B8700ull, .last = 0x387B8700ull},
	{.kind = 4, .span = 1023, .n = 1024, .crc = 0x61F4A0D5u, .first = 0x387B8700ull, .last = 0x387B8700ull},
};
static const struct gold gold_sincf = {.n = 1025, .crc = 0xC0CA5EF5u, .first = 0x32EF0965ull, .last = 0x32EF0965ull};
static const struct gold gold_sinc = {.n = 1025, .crc = 0xA4AC5857u, .first = 0xBC8678AFAE35CDD1ull, .last = 0xBC8678AFAE35CDD1ull};
static const struct gold gold_bessel_i0f = {.n = 121, .crc = 0x1F022E38u, .first = 0x3F800000ull, .last = 0x5335FF4Bull};
static const struct gold gold_kaiser_beta = {.n = 121, .crc = 0x5758A7D4u, .first = 0x0ull, .last = 0x41443E82ull};
static const struct gold_pfb gold_pfb[] = {
	{.channels = 8, .taps_per_branch = 8, .stop_db = 60.0f, .gain = 32.0f, .n = 64, .crc = 0x2BC193DCu, .first = 0xBAA892D2ull, .last = 0xBAA892D2ull},
	{.channels = 16, .taps_per_branch = 8, .stop_db = 60.0f, .gain = 32.0f, .n = 128, .crc = 0xA85F0E8Du, .first = 0xB9A81286ull, .last = 0xB9A81286ull},
	{.channels = 20, .taps_per_branch = 8, .stop_db = 60.0f, .gain = 32.0f, .n = 160, .crc = 0x190CB9B7u, .first = 0xB956EC2Dull, .last = 0xB956EC2Dull},
	{.channels = 32, .taps_per_branch = 8, .stop_db = 60.0f, .gain = 32.0f, .n = 256, .crc = 0x5576B493u, .first = 0xB8A79F8Eull, .last = 0xB8A79F8Eull},
	{.channels = 40, .taps_per_branch = 8, .stop_db = 60.0f, .gain = 32.0f, .n = 320, .crc = 0x8122DE8Du, .first = 0xB8566B5Bull, .last = 0xB8566B5Bull},
	{.channels = 48, .taps_per_branch = 8, .stop_db = 60.0f, .gain = 32.0f, .n = 384, .crc = 0x0F05BF5Du, .first = 0xB814D738ull, .last = 0xB814D738ull},
	{.channels = 64, .taps_per_branch = 8, .stop_db = 60.0f, .gain = 32.0f, .n = 512, .crc = 0xFE216CAAu, .first = 0xB7A75951ull, .last = 0xB7A75951ull},
	{.channels = 80, .taps_per_branch = 8, .stop_db = 60.0f, .gain = 32.0f, .n = 640, .crc = 0xAC835D87u, .first = 0xB756220Eull, .last = 0xB756220Eull},
	{.channels = 40, .taps_per_branch = 8, .stop_db = 60.0f, .gain = 1.0f, .n = 320, .crc = 0x4B134F7Au, .first = 0xB5D66B5Bull, .last = 0xB5D66B5Bull},
	{.channels = 16, .taps_per_branch = 4, .stop_db = 60.0f, .gain = 8.0f, .n = 64, .crc = 0x5ACEE4DDu, .first = 0xB9292047ull, .last = 0xB9292047ull},
	{.channels = 32, .taps_per_branch = 12, .stop_db = 60.0f, .gain = 60.0f, .n = 384, .crc = 0x145977CDu, .first = 0xB8D150F5ull, .last = 0xB8D150F5ull},
	{.channels = 40, .taps_per_branch = 12, .stop_db = 60.0f, .gain = 16.0f, .n = 480, .crc = 0x32424A00u, .first = 0xB78ED765ull, .last = 0xB78ED765ull},
	{.channels = 64, .taps_per_branch = 4, .stop_db = 60.0f, .gain = 32.0f, .n = 256, .crc = 0xDAC4C5BFu, .first = 0xB8275ACAull, .last = 0xB8275ACAull},
	{.channels = 80, .taps_per_branch = 12, .stop_db = 60.0f, .gain = 40.0f, .n = 960, .crc = 0x54288C31u, .first = 0xB7326498ull, .last = 0xB7326498ull},
	{.channels = 1, .taps_per_branch = 8, .stop_db = 60.0f, .gain = 1.0f, .n = 8, .crc = 0x3D6152DAu, .first = 0xBAF2B6C4ull, .last = 0xBAF2B6C4ull},
};
static const struct gold_ring gold_ring[] = {
	{.decimation = 8, .taps = 18, .n = 18, .crc = 0x51EB9924u, .first = 0xB91CA5F0ull, .last = 0xB91CA5F0ull},
	{.decimation = 4, .taps = 76, .n = 76, .crc = 0x2F947B47u, .first = 0xB92825F9ull, .last = 0xB92825F9ull},
	{.decimation = 5, .taps = 89, .n = 89, .crc = 0xAC761C0Cu, .first = 0x38B65952ull, .last = 0x38B65952ull},
	{.decimation = 6, .taps = 106, .n = 106, .crc = 0x883ABDFEu, .first = 0x38B7D98Dull, .last = 0x38B7D98Dull},
	{.decimation = 7, .taps = 121, .n = 121, .crc = 0xB2E39AF1u, .first = 0x38DDCC7Dull, .last = 0x38DDCC7Dull},
	{.decimation = 8, .taps = 144, .n = 144, .crc = 0x0A819EDBu, .first = 0x3794FA9Aull, .last = 0x3794FA9Aull},
	{.decimation = 9, .taps = 169, .n = 169, .crc = 0x4F1473C9u, .first = 0xB88CBB1Eull, .last = 0xB88CBB1Eull},
	{.decimation = 10, .taps = 186, .n = 186, .crc = 0x1058B56Eu, .first = 0xB850B1E0ull, .last = 0xB850B1E0ull},
	{.decimation = 12, .taps = 220, .n = 220, .crc = 0x2077967Bu, .first = 0xB7BED20Cull, .last = 0xB7BED20Cull},
	{.decimation = 15, .taps = 249, .n = 249, .crc = 0xE6EFB727u, .first = 0x38239D45ull, .last = 0x38239D45ull},
	{.decimation = 16, .taps = 256, .n = 256, .crc = 0x64663310u, .first = 0xB6A7E627ull, .last = 0xB6A7E627ull},
	{.decimation = 20, .taps = 252, .n = 252, .crc = 0x56F40072u, .first = 0x382569D0ull, .last = 0x382569D0ull},
	{.decimation = 24, .taps = 256, .n = 256, .crc = 0x4E03427Fu, .first = 0xB83208D9ull, .last = 0xB83208D9ull},
	{.decimation = 32, .taps = 256, .n = 256, .crc = 0x3D4E174Bu, .first = 0xB62819FDull, .last = 0xB62819FDull},
	{.decimation = 48, .taps = 256, .n = 256, .crc = 0x19BFFEDFu, .first = 0x383CD65Eull, .last = 0x383CD65Eull},
	{.decimation = 64, .taps = 256, .n = 256, .crc = 0xA2846A22u, .first = 0xB5A826F4ull, .last = 0xB5A826F4ull},
	{.decimation = 100, .taps = 252, .n = 252, .crc = 0x3E45B7A7u, .first = 0xB81C3748ull, .last = 0xB81C3748ull},
	{.decimation = 128, .taps = 256, .n = 256, .crc = 0x470630A9u, .first = 0x35282A32ull, .last = 0x35282A32ull},
};
static const struct gold_chancap gold_chancap[] = {
	{.taps = 16, .cutoff = 0.0500000007f, .atten_db = 50.0f, .n = 16, .crc = 0x84C1CB22u, .first = 0x25ull, .last = 0x25ull},
	{.taps = 32, .cutoff = 0.0500000007f, .atten_db = 50.0f, .n = 32, .crc = 0x00E32E12u, .first = 0xFFEEull, .last = 0xFFEEull},
	{.taps = 64, .cutoff = 0.0500000007f, .atten_db = 50.0f, .n = 64, .crc = 0x3A487F54u, .first = 0xFFFCull, .last = 0xFFFCull},
	{.taps = 128, .cutoff = 0.0500000007f, .atten_db = 50.0f, .n = 128, .crc = 0xB6D8C56Fu, .first = 0x4ull, .last = 0x4ull},
	{.taps = 64, .cutoff = 0.0250000004f, .atten_db = 50.0f, .n = 64, .crc = 0x23601F34u, .first = 0xFFF7ull, .last = 0xFFF7ull},
	{.taps = 128, .cutoff = 0.0125000002f, .atten_db = 50.0f, .n = 128, .crc = 0xD15DED43u, .first = 0xFFFCull, .last = 0xFFFCull},
	{.taps = 32, .cutoff = 0.075000003f, .atten_db = 40.0f, .n = 32, .crc = 0x41636AF0u, .first = 0x2Bull, .last = 0x2Bull},
	{.taps = 32, .cutoff = 0.0375000015f, .atten_db = 40.0f, .n = 32, .crc = 0xF69F5492u, .first = 0xFFE7ull, .last = 0xFFE7ull},
	{.taps = 32, .cutoff = 0.0187500007f, .atten_db = 40.0f, .n = 32, .crc = 0x8F55889Du, .first = 0x47ull, .last = 0x47ull},
	{.taps = 33, .cutoff = 0.100000001f, .atten_db = 60.0f, .n = 33, .crc = 0x8C729FBDu, .first = 0xFFFCull, .last = 0xFFFCull},
	{.taps = 2, .cutoff = 0.25f, .atten_db = 30.0f, .n = 2, .crc = 0x2267B934u, .first = 0x2000ull, .last = 0x2000ull},
	{.taps = 16, .cutoff = 0.200000003f, .atten_db = 50.0f, .n = 16, .crc = 0xC926DBD1u, .first = 0x0ull, .last = 0x0ull},
	{.taps = 32, .cutoff = 0.100000001f, .atten_db = 50.0f, .n = 32, .crc = 0x5CD56F4Du, .first = 0xFFFAull, .last = 0xFFFAull},
	{.taps = 64, .cutoff = 0.0500000007f, .atten_db = 50.0f, .n = 64, .crc = 0x3A487F54u, .first = 0xFFFCull, .last = 0xFFFCull},
	{.taps = 128, .cutoff = 0.0250000004f, .atten_db = 50.0f, .n = 128, .crc = 0x4DFB5B51u, .first = 0xFFFEull, .last = 0xFFFEull},
	{.taps = 32, .cutoff = 0.150000006f, .atten_db = 40.0f, .n = 32, .crc = 0x300CDCD8u, .first = 0x2Cull, .last = 0x2Cull},
	{.taps = 32, .cutoff = 0.075000003f, .atten_db = 40.0f, .n = 32, .crc = 0x41636AF0u, .first = 0x2Bull, .last = 0x2Bull},
	{.taps = 32, .cutoff = 0.0600000024f, .atten_db = 40.0f, .n = 32, .crc = 0x34830409u, .first = 0xFFEBull, .last = 0xFFEBull},
	{.taps = 32, .cutoff = 0.0375000015f, .atten_db = 40.0f, .n = 32, .crc = 0xF69F5492u, .first = 0xFFE7ull, .last = 0xFFE7ull},
	{.taps = 32, .cutoff = 0.0300000012f, .atten_db = 40.0f, .n = 32, .crc = 0xF280E3A3u, .first = 0xCull, .last = 0xCull},
	{.taps = 32, .cutoff = 0.0187500007f, .atten_db = 40.0f, .n = 32, .crc = 0x8F55889Du, .first = 0x47ull, .last = 0x47ull},
	{.taps = 32, .cutoff = 0.00937500037f, .atten_db = 40.0f, .n = 32, .crc = 0x558CC907u, .first = 0x6Bull, .last = 0x6Bull},
	{.taps = 32, .cutoff = 0.00468750019f, .atten_db = 40.0f, .n = 32, .crc = 0x5BC204EEu, .first = 0x74ull, .last = 0x74ull},
};
static const struct gold_paced gold_paced[] = {
	{.interp = 1, .coef = {0, 377, -3193, 19199, 19199, -3193, 377, 0, }},
	{.interp = 2, .coef = {0, 207, -1660, 8349, 28968, -3716, 658, -38, -38, 658, -3716, 28968, 8349, -1660, 207, 0, }},
	{.interp = 4, .coef = {0, 99, -778, 3701, 31787, -2504, 503, -48, -10, 441, -2818, 13864, 24731, -4142, 753, -45, -45, 753, -4142, 24731, 13864, -2818, 441, -10, -48, 503, -2504, 31787, 3701, -778, 99, 0, }},
	{.interp = 8, .coef = {0, 48, -370, 1720, 32513, -1418, 299, -34, -1, 186, -1293, 5990, 30612, -3348, 683, -66, -9, 374, -2359, 11136, 27043, -4161, 811, -64, -24, 579, -3374, 16732, 22232, -4074, 750, -45, -45, 750, -4074, 22232, 16732, -3374, 579, -24, -64, 811, -4161, 27043, 11136, -2359, 374, -9, -66, 683, -3348, 30612, 5990, -1293, 186, -1, -34, 299, -1418, 32513, 1720, -370, 48, 0, }},
};
static const struct gold_rs gold_rs[] = {
	{.spc = 1.0, .nt = 16, .stride = 16, .phases = 64, .hw = 16.0 / 2.0, .cutoff = 0.474609375, .off = 7.0, .n = 1040, .crc = 0x1769F42Eu, .first = 0x20ull, .last = 0x20ull},
	{.spc = 1.0, .nt = 16, .stride = 16, .phases = 64, .hw = 16.0 / 2.0, .cutoff = 0.2373046875, .off = 7.0, .n = 1040, .crc = 0x1E9877F4u, .first = 0xFFE2ull, .last = 0xFFE2ull},
	{.spc = 1.0, .nt = 16, .stride = 16, .phases = 64, .hw = 16.0 / 2.0, .cutoff = 0.11865234375, .off = 7.0, .n = 1040, .crc = 0x7FB4ED00u, .first = 0xFFE1ull, .last = 0xFFE1ull},
	{.spc = 1.0, .nt = 32, .stride = 32, .phases = 64, .hw = 32.0 / 2.0, .cutoff = 0.474609375, .off = 15.0, .n = 2080, .crc = 0xC53F5AF5u, .first = 0x5ull, .last = 0x5ull},
	{.spc = 1.0, .nt = 32, .stride = 32, .phases = 64, .hw = 32.0 / 2.0, .cutoff = 0.2373046875, .off = 15.0, .n = 2080, .crc = 0x4DF1959Bu, .first = 0xFFFEull, .last = 0xFFFEull},
	{.spc = 1.0, .nt = 32, .stride = 32, .phases = 64, .hw = 32.0 / 2.0, .cutoff = 0.11865234375, .off = 15.0, .n = 2080, .crc = 0x0DF815D9u, .first = 0xFFF9ull, .last = 0xFFF9ull},
	{.spc = 1.0, .nt = 64, .stride = 64, .phases = 64, .hw = 64.0 / 2.0, .cutoff = 0.474609375, .off = 31.0, .n = 4160, .crc = 0x9036D8EDu, .first = 0xFFFEull, .last = 0xFFFEull},
	{.spc = 1.0, .nt = 64, .stride = 64, .phases = 64, .hw = 64.0 / 2.0, .cutoff = 0.2373046875, .off = 31.0, .n = 4160, .crc = 0x2C9D6DF5u, .first = 0x1ull, .last = 0x1ull},
	{.spc = 1.0, .nt = 64, .stride = 64, .phases = 64, .hw = 64.0 / 2.0, .cutoff = 0.11865234375, .off = 31.0, .n = 4160, .crc = 0x1BEF9619u, .first = 0xFFFEull, .last = 0xFFFEull},
	{.spc = 1, .nt = 8, .stride = 8, .phases = 128, .hw = 3.0, .cutoff = 0.5, .off = 3.0, .n = 1032, .crc = 0xA8AFFB40u, .first = 0x0ull, .last = 0x0ull},
	{.spc = 2, .nt = 14, .stride = 16, .phases = 128, .hw = 3.0, .cutoff = 0.5, .off = 6.0, .n = 2064, .crc = 0xD556877Eu, .first = 0x0ull, .last = 0x0ull},
	{.spc = 4, .nt = 26, .stride = 32, .phases = 128, .hw = 3.0, .cutoff = 0.5, .off = 12.0, .n = 4128, .crc = 0x6194AE36u, .first = 0x0ull, .last = 0x0ull},
	{.spc = 8, .nt = 50, .stride = 56, .phases = 128, .hw = 3.0, .cutoff = 0.5, .off = 24.0, .n = 7224, .crc = 0x33BD81AFu, .first = 0x0ull, .last = 0x0ull},
	{.spc = 1.28, .nt = 8, .stride = 8, .phases = 128, .hw = 3.0, .cutoff = 0.5, .off = 3.0, .n = 1032, .crc = 0x0457FFB3u, .first = 0xC2ull, .last = 0xC2ull},
	{.spc = 2.5600000000000001, .nt = 16, .stride = 16, .phases = 128, .hw = 3.0, .cutoff = 0.5, .off = 7.0, .n = 2064, .crc = 0xE2C4FF7Au, .first = 0x10ull, .last = 0x10ull},
	{.spc = 3.2000000000000002, .nt = 20, .stride = 24, .phases = 128, .hw = 3.0, .cutoff = 0.5, .off = 9.0, .n = 3096, .crc = 0x8F44622Au, .first = 0x6ull, .last = 0x0ull},
	{.spc = 6.4000000000000004, .nt = 40, .stride = 40, .phases = 128, .hw = 3.0, .cutoff = 0.5, .off = 19.0, .n = 5160, .crc = 0x24AA7DF3u, .first = 0x0ull, .last = 0x0ull},
	{.spc = 16, .nt = 98, .stride = 104, .phases = 128, .hw = 3.0, .cutoff = 0.5, .off = 48.0, .n = 13416, .crc = 0xC29D74DDu, .first = 0x0ull, .last = 0x0ull},
	{.spc = 1.0, .nt = 8, .stride = 8, .phases = 128, .hw = 3.0, .cutoff = 0.5, .off = 3.0, .n = 1032, .crc = 0xA8AFFB40u, .first = 0x0ull, .last = 0x0ull},
};
static const struct gold_lp gold_sim[] = {
	{.rx_div = 1, .n = 31, .crc = 0xC48B39C6u, .first = 0x8000000000000000ull, .last = 0x8000000000000000ull},
	{.rx_div = 2, .n = 31, .crc = 0x5358D61Bu, .first = 0x0ull, .last = 0x0ull},
	{.rx_div = 4, .n = 31, .crc = 0xEC414DC0u, .first = 0x8000000000000000ull, .last = 0x8000000000000000ull},
};
static const struct gold_lp gold_link[] = {
	{.rx_div = 1, .n = 31, .crc = 0x10287813u, .first = 0x8000000000000000ull, .last = 0x8000000000000000ull, .sum = 0x3FEFFFF70AB45564ull},
	{.rx_div = 2, .n = 31, .crc = 0x3FE7F1FFu, .first = 0x0ull, .last = 0x0ull, .sum = 0x3FEFFE683A86F2C8ull},
	{.rx_div = 4, .n = 31, .crc = 0xBC74240Fu, .first = 0x8000000000000000ull, .last = 0x8000000000000000ull, .sum = 0x3FEFF23DD27C90E3ull},
};
static const struct gold_sort gold_sort[] = {
	{.width_hz = 17000000.0, .n = 129, .crc = 0xCC623A6Du, .first = 0xBF38CCB9062D10C6ull, .last = 0xBF38CCB9062D10C6ull},
	{.width_hz = 8000000.0, .n = 129, .crc = 0x44F4F51Fu, .first = 0x3F38CCB9062D10C1ull, .last = 0x3F38CCB9062D10C1ull},
	{.width_hz = 40000000.0, .n = 129, .crc = 0x7BF12E1Eu, .first = 0xBC3CC3703B26262Cull, .last = 0xBC3CC3703B26262Cull},
};
static const struct gold_cutoff gold_wifi[] = {
	{.cutoff = 0.625, .count = 65, .n = 65, .crc = 0xE2996D1Eu, .first = 0xBC51FA2624F7D7DCull, .last = 0xBC51FA2624F7D7DCull},
	{.cutoff = 0.53125, .count = 65, .n = 65, .crc = 0xB7F7FCA6u, .first = 0x3C45973B21E45A0Aull, .last = 0x3C45973B21E45A0Aull},
	{.cutoff = 0.3125, .count = 65, .n = 65, .crc = 0xC9C3002Eu, .first = 0xBC41FA2624F7D7DCull, .last = 0xBC41FA2624F7D7DCull},
	{.cutoff = 0.125, .count = 65, .n = 65, .crc = 0x20646E2Bu, .first = 0xBC2CC3703B26262Cull, .last = 0xBC2CC3703B26262Cull},
	{.cutoff = 0.03125, .count = 65, .n = 65, .crc = 0xB3339673u, .first = 0xBC0CC3703B26262Cull, .last = 0xBC0CC3703B26262Cull},
};
static const struct gold_cutoff gold_decim[] = {
	{.cutoff = 0.125, .count = 1, .n = 1, .crc = 0x527C374Bu, .first = 0x3FD0000000000000ull, .last = 0x3FD0000000000000ull},
	{.cutoff = 0.125, .count = 2, .n = 2, .crc = 0x3FBC6F83u, .first = 0x3F93F529878E5A69ull, .last = 0x3F93F529878E5A69ull},
	{.cutoff = 0.125, .count = 3, .n = 3, .crc = 0x53561300u, .first = 0x3F9270401AB74B9Bull, .last = 0x3F9270401AB74B9Bull},
	{.cutoff = 0.125, .count = 4, .n = 4, .crc = 0x10780691u, .first = 0x3F900F89475B1F65ull, .last = 0x3F900F89475B1F65ull},
	{.cutoff = 0.125, .count = 8, .n = 8, .crc = 0x67D0D6E4u, .first = 0x3F66CF0AE4106756ull, .last = 0x3F66CF0AE4106756ull},
	{.cutoff = 0.125, .count = 16, .n = 16, .crc = 0x777DFAC9u, .first = 0xBF5549C5E5ED2D46ull, .last = 0xBF5549C5E5ED2D46ull},
	{.cutoff = 0.125, .count = 33, .n = 33, .crc = 0x65D43868u, .first = 0xBC2CC3703B26262Cull, .last = 0xBC2CC3703B26262Cull},
	{.cutoff = 0.125, .count = 64, .n = 64, .crc = 0x3C3AA29Bu, .first = 0xBF34464291D5B128ull, .last = 0xBF34464291D5B128ull},
	{.cutoff = 0.0625, .count = 1, .n = 1, .crc = 0x18BE251Au, .first = 0x3FC0000000000000ull, .last = 0x3FC0000000000000ull},
	{.cutoff = 0.0625, .count = 2, .n = 2, .crc = 0xDD731B31u, .first = 0x3F845941B283125Aull, .last = 0x3F845941B283125Aull},
	{.cutoff = 0.0625, .count = 3, .n = 3, .crc = 0xB540F638u, .first = 0x3F83F529878E5A69ull, .last = 0x3F83F529878E5A69ull},
	{.cutoff = 0.0625, .count = 4, .n = 4, .crc = 0xD87CC6DAu, .first = 0x3F8350E71095E1DFull, .last = 0x3F8350E71095E1DFull},
	{.cutoff = 0.0625, .count = 8, .n = 8, .crc = 0x9E69FF03u, .first = 0x3F7D3A7C75613805ull, .last = 0x3F7D3A7C75613805ull},
	{.cutoff = 0.0625, .count = 16, .n = 16, .crc = 0xD81959DCu, .first = 0x3F45B48A580346D2ull, .last = 0x3F45B48A580346D2ull},
	{.cutoff = 0.0625, .count = 33, .n = 33, .crc = 0x49DF4EA8u, .first = 0xBC1CC3703B26262Cull, .last = 0xBC1CC3703B26262Cull},
	{.cutoff = 0.0625, .count = 64, .n = 64, .crc = 0xEEA70B25u, .first = 0xBF24ABF17864A4E9ull, .last = 0xBF24ABF17864A4E9ull},
	{.cutoff = 0.21875, .count = 1, .n = 1, .crc = 0xFEC97847u, .first = 0x3FDC000000000000ull, .last = 0x3FDC000000000000ull},
	{.cutoff = 0.21875, .count = 2, .n = 2, .crc = 0xEBA0F857u, .first = 0x3FA08ADB0CDF5712ull, .last = 0x3FA08ADB0CDF5712ull},
	{.cutoff = 0.21875, .count = 3, .n = 3, .crc = 0xE417B216u, .first = 0x3F99932CE6B51105ull, .last = 0x3F99932CE6B51105ull},
	{.cutoff = 0.21875, .count = 4, .n = 4, .crc = 0xC3D71CE8u, .first = 0x3F8EA99E81CAF859ull, .last = 0x3F8EA99E81CAF859ull},
	{.cutoff = 0.21875, .count = 8, .n = 8, .crc = 0x6147153Eu, .first = 0xBF7DA857349DEBA3ull, .last = 0xBF7DA857349DEBA3ull},
	{.cutoff = 0.21875, .count = 16, .n = 16, .crc = 0x9E7015FDu, .first = 0xBF658032F15FF2A8ull, .last = 0xBF658032F15FF2A8ull},
	{.cutoff = 0.21875, .count = 33, .n = 33, .crc = 0x515D4C65u, .first = 0x3C392B0233C16166ull, .last = 0x3C392B0233C16166ull},
	{.cutoff = 0.21875, .count = 64, .n = 64, .crc = 0x3FCBDD05u, .first = 0xBF40CE135A487906ull, .last = 0xBF40CE135A487906ull},
};

#endif
