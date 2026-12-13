# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of the live receiver's burst path (apps/flrc/src/rx_burst.c) on native_sim: the real
# stage (lib/zsdr/src/zsdr_ring_stage.c in its host build, in a buffer of the test), the real gate,
# classifier and servo of lib/sdrdsp, and synthetic streams. It drives the ring trailing a full
# lap, the holes in the stream, a reader overwritten while it reads, a span the copy reader lost,
# the FIFO and the span queue running full, and the stop, and checks the counters and that the
# next burst is still caught.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(flrc_rx_burst_unit)

set(ZSDR_ROOT ${CMAKE_CURRENT_LIST_DIR}/../../..)
set(SDRDSP_LIB ${ZSDR_ROOT}/lib/sdrdsp)
set(BURST_SRC ${ZSDR_ROOT}/apps/flrc/src/rx_burst.c)
set(STAGE_SRC ${ZSDR_ROOT}/lib/zsdr/src/zsdr_ring_stage.c)

target_sources(app PRIVATE src/main.c ${BURST_SRC} ${STAGE_SRC} ${SDRDSP_LIB}/sdrdsp_gate.c
  ${SDRDSP_LIB}/sdrdsp_class.c ${SDRDSP_LIB}/sdrdsp_servo.c)
target_include_directories(app PRIVATE ${ZSDR_ROOT}/include ${ZSDR_ROOT}/lib/app_common/include
  ${ZSDR_ROOT}/apps/flrc/src ${CMAKE_CURRENT_LIST_DIR}/../../common/include)
# The cycle counter of the S3 is not there: the scan time reads 0. The FIFO has its default size.
target_compile_definitions(app PRIVATE CONFIG_APP_RX_BURST_KB=256)
set_source_files_properties(${BURST_SRC} PROPERTIES COMPILE_OPTIONS "-Dzsdr_ccount()=0U;-Dzsdr_stage_advance=test_stage_advance")
set_source_files_properties(${STAGE_SRC} PROPERTIES COMPILE_DEFINITIONS ZSDR_STAGE_HOST)
# The test sits between the stage's peek and its advance (an overwrite while the reader reads).
