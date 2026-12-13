# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of the generalised GFSK receiver's rate front end (lib/gfsk/gfsk_rate.c) on native_sim:
# bursts from the product's modulator (gfsk_modx.c), any bit rate from 2 or 4 MS/s,
# through the front end and the unchanged demodulator core (gfsk_demod.c). gfsk_attr.h takes its
# __ZEPHYR__ branch inside any Zephyr app, so it is undefined for the sources (as in
# tests/unit/ubertooth_demod).

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(gfsk_rate_unit)

set(GFSK_LIB ${CMAKE_CURRENT_LIST_DIR}/../../../lib/gfsk)
set(GFSK_RATE_SRC ${GFSK_LIB}/gfsk_demod.c ${GFSK_LIB}/gfsk_rate.c ${GFSK_LIB}/gfsk_d2.c
  ${GFSK_LIB}/gfsk_sync.c
  ${GFSK_LIB}/gfsk_modx.c)

target_sources(app PRIVATE src/main.c ${GFSK_RATE_SRC})
target_include_directories(app PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/../../../include ${CMAKE_CURRENT_LIST_DIR}/../../common/include)
set_source_files_properties(${GFSK_RATE_SRC} PROPERTIES COMPILE_OPTIONS "-U__ZEPHYR__")
