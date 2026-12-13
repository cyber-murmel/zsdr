/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * esp-dsp's 16 bit radix 2 FFT kernel for the ESP32-S3 (west project esp-dsp, modules/fft/fixed), as it is:
 * only its platform header is told the target. The include paths are fft16.cmake's.
 */

#define CONFIG_IDF_TARGET_ESP32S3 1
#include "dsps_fft2r_sc16_aes3.S"
