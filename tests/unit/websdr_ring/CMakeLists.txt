# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of apps/websdr's ring sender (pure C): the TCP frame stamper and checksums (tcpframe.c), the sender state
# machine and slot pool (ring_tcp.c) and the ACK frame matcher (ackparse.c), on native_sim.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(websdr_ring_unit)

set(WEBSDR ${CMAKE_CURRENT_LIST_DIR}/../../../apps/websdr/src)
target_sources(app PRIVATE
  src/main.c
  ${WEBSDR}/tcpframe.c
  ${WEBSDR}/ring_tcp.c
  ${WEBSDR}/ackparse.c)
target_include_directories(app PRIVATE ${WEBSDR})

# The variant of the shipped pool (testcase.yaml, SHIPPED_POOL=1): the pool is sized by the firmware's symbols, so that
# RS_MAX_SLOTS is 240 and the stacks and FIFOs run with 36 cells, 156 spill slots and 4 control slots. The data stacks
# are the 252 entries of the PSRAM build (RS_MAX_DATA), not the 36 of the firmware: the sender tests fill the whole
# ring with data slots.
if(SHIPPED_POOL)
  target_compile_definitions(app PRIVATE
    CONFIG_WEBSDR_STAGING=1 CONFIG_WEBSDR_SPILL=1 CONFIG_WEBSDR_STAGING_CELLS=36 CONFIG_WEBSDR_SPILL_SLOTS=156 RS_MAX_DATA=252U)
else()
  target_compile_definitions(app PRIVATE RS_MAX_SPILL=192)
endif()
