# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of the sync word correlator of the generalised GFSK receiver (lib/gfsk/gfsk_sync.c) on
# native_sim: patterns of 8 to 64 bits with injected bit errors, the false hit rate on random
# bits, the three slots, runs of adjacent hits, soft values.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(gfsk_sync_unit)

set(GFSK_LIB ${CMAKE_CURRENT_LIST_DIR}/../../../lib/gfsk)

target_sources(app PRIVATE src/main.c ${GFSK_LIB}/gfsk_sync.c)
target_include_directories(app PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/../../../include ${CMAKE_CURRENT_LIST_DIR}/../../common/include)
