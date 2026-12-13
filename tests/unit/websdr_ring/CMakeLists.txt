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
