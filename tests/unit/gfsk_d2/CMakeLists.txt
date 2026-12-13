# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of the 2 samples per symbol GFSK receiver (lib/gfsk/gfsk_d2.c) on native_sim, with the
# generalised modulator (gfsk_modx.c) as the transmitter, the sync word search behind it and, for
# the comparison, the 4 samples per symbol chain (gfsk_rate.c and the demodulator core). gfsk_attr.h
# takes its __ZEPHYR__ branch inside any Zephyr app, so it is undefined for the demodulator sources
# (as in tests/unit/gfsk_rate).

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(gfsk_d2_unit)

set(GFSK_LIB ${CMAKE_CURRENT_LIST_DIR}/../../../lib/gfsk)
set(GFSK_D2_SRC ${GFSK_LIB}/gfsk_demod.c ${GFSK_LIB}/gfsk_rate.c)

target_sources(app PRIVATE src/main.c ${GFSK_D2_SRC} ${GFSK_LIB}/gfsk_d2.c ${GFSK_LIB}/gfsk_sync.c
  ${GFSK_LIB}/gfsk_modx.c)
target_include_directories(app PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/../../../include ${CMAKE_CURRENT_LIST_DIR}/../../../lib/app_common/include
  ${CMAKE_CURRENT_LIST_DIR}/../../common/include)
set_source_files_properties(${GFSK_D2_SRC} PROPERTIES COMPILE_OPTIONS "-U__ZEPHYR__")

# The filter's real tap sum as the vector kernel's C model (lib/sdrdsp), as on the S3 (CONFIG_ZSDR_FLRC_PIE).
target_sources(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../lib/sdrdsp/sdrdsp_pie_model.c)
set_source_files_properties(${GFSK_LIB}/gfsk_d2.c
  PROPERTIES COMPILE_DEFINITIONS "GFSK_D2_PIE;SDRDSP_PIE_KERN;SDRDSP_PIE_HOST")
set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/../../../lib/sdrdsp/sdrdsp_pie_model.c
  PROPERTIES COMPILE_DEFINITIONS "SDRDSP_PIE_KERN;SDRDSP_PIE_HOST")
