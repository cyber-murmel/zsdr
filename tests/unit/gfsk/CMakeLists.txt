# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit tests of the generalised GFSK modulator, sync word correlator and rate front end
# (lib/gfsk/gfsk_modx.c, gfsk_sync.c, gfsk_rate.c) on native_sim, three ztest suites in one image
# (the suites share the sources, one build and link serves all three):
#   modx.c  suite gfsk_modx: the modulator against a double precision model that integrates the
#           Gaussian frequency pulse numerically
#   sync.c  suite gfsk_sync: patterns of 8 to 64 bits with injected bit errors, the false hit
#           rate on random bits, the three slots, runs of adjacent hits, soft values
#   rate.c  suite gfsk_rate: bursts from the product's modulator, any bit rate from 2 or 4 MS/s,
#           through the front end and the unchanged demodulator core (gfsk_demod.c)
# gfsk_attr.h takes its __ZEPHYR__ branch inside any Zephyr app, so it is undefined for the
# sources (as in tests/unit/ubertooth_demod).

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(gfsk_unit)

set(GFSK_LIB ${CMAKE_CURRENT_LIST_DIR}/../../../lib/gfsk)
set(GFSK_SRC ${GFSK_LIB}/gfsk_demod.c ${GFSK_LIB}/gfsk_rate.c ${GFSK_LIB}/gfsk_d2.c
  ${GFSK_LIB}/gfsk_sync.c ${GFSK_LIB}/gfsk_modx.c)

target_sources(app PRIVATE src/modx.c src/sync.c src/rate.c ${GFSK_SRC})
target_include_directories(app PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/../../../include ${CMAKE_CURRENT_LIST_DIR}/../../common/include
  ${CMAKE_CURRENT_LIST_DIR}/../../../lib/app_common/include)
set_source_files_properties(${GFSK_SRC} PROPERTIES COMPILE_OPTIONS "-U__ZEPHYR__")
