# SPDX-License-Identifier: GPL-3.0-or-later

# esp-dsp's S3 kernel (west project esp-dsp): fft16_s3pie.S includes it, with the platform header in the
# include directories. The P4 kernel is our own (fft16_p4pie.S).
set(ZDSP_ESP_DSP_FFT ${WEST_TOPDIR}/modules/lib/esp-dsp/modules/fft)
if(NOT EXISTS "${ZDSP_ESP_DSP_FFT}/fixed/dsps_fft2r_sc16_aes3.S")
  message(FATAL_ERROR "esp-dsp not found at ${WEST_TOPDIR}/modules/lib/esp-dsp (west project esp-dsp)")
endif()
zdsp_module(fft16
  C fft16.c
  BACKEND S3PIE CAP ZDSP_CAP_PIE_S3 SOURCES fft16_s3pie.c fft16_s3pie.S
    INCLUDES ${ZDSP_ESP_DSP_FFT}/fixed ${ZDSP_ESP_DSP_FFT}/include
  BACKEND P4PIE CAP ZDSP_CAP_PIE_V2P1 SOURCES fft16_p4pie.S
  DEPENDS core)
