# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of apps/websdr: the message packer (pack.c) against libvrt's own encoding of the same packets, and the
# control parser and replies (ctl.c), on native_sim.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(websdr_pack_unit)

set(WEBSDR ${CMAKE_CURRENT_LIST_DIR}/../../../apps/websdr/src)
set(VRT ${CMAKE_CURRENT_LIST_DIR}/../../../apps/vrt_49_2/src)
target_sources(app PRIVATE
  src/main.c
  ${WEBSDR}/pack.c
  ${WEBSDR}/pack_hot.c
  ${WEBSDR}/ctl.c
  ${WEBSDR}/tcpframe.c
  ${WEBSDR}/slot.c
  ${VRT}/vrt_pkt.c)
target_include_directories(app PRIVATE ${WEBSDR} ${VRT} ${CMAKE_CURRENT_LIST_DIR}/../../../include)
