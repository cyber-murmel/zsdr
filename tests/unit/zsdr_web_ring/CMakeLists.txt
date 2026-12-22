# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of apps/zsdr-web's ring sender (pure C): the TCP frame stamper and checksums (tcpframe.c), the sender state
# machine and slot pool (ring_tcp.c) and the ACK frame matcher (ackparse.c), on native_sim.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zsdr_web_ring_unit)

set(ZSDR_WEB ${CMAKE_CURRENT_LIST_DIR}/../../../apps/zsdr-web/src)
target_sources(app PRIVATE
  src/main.c
  src/link.c
  ${ZSDR_WEB}/ring_ncm.c
  ${ZSDR_WEB}/tcpframe.c
  ${ZSDR_WEB}/ring_tcp.c
  ${ZSDR_WEB}/ackparse.c)
target_include_directories(app PRIVATE ${ZSDR_WEB})
# the USB link of the ring sender (ring_ncm.c) is compiled with a stub of the class's send (src/link.c)
target_compile_definitions(app PRIVATE CONFIG_ZSDR_WEB_RING_NCM=1)

# The variant of the shipped pool (testcase.yaml, SHIPPED_POOL=1): the pool is sized by the firmware's symbols, so that
# RS_MAX_SLOTS is 128 and the 128 entry stacks and FIFOs run with 36 cells, 64 spill slots and 4 control slots.
if(SHIPPED_POOL)
  target_compile_definitions(app PRIVATE
    CONFIG_ZSDR_WEB_STAGING=1 CONFIG_ZSDR_WEB_SPILL=1 CONFIG_ZSDR_WEB_STAGING_CELLS=36 CONFIG_ZSDR_WEB_SPILL_SLOTS=64)
else()
  target_compile_definitions(app PRIVATE RS_MAX_SPILL=64)
endif()
