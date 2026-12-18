# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of apps/zsdr-web: the message packer (pack.c) against libvrt's own encoding of the same packets, and the
# control parser and replies (ctl.c), on native_sim.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zsdr_web_pack_unit)

set(ZSDR_WEB ${CMAKE_CURRENT_LIST_DIR}/../../../apps/zsdr-web/src)
set(VRT ${CMAKE_CURRENT_LIST_DIR}/../../../apps/vrt_49_2/src)
target_sources(app PRIVATE
  src/main.c
  ${ZSDR_WEB}/pack.c
  ${ZSDR_WEB}/pack_hot.c
  ${ZSDR_WEB}/ctl.c
  ${ZSDR_WEB}/tcpframe.c
  ${ZSDR_WEB}/slot.c
  ${VRT}/vrt_pkt.c
  ${VRT}/vrt_cmd.c)

# The build with the 80 MS/s 4+4 bit start (CONFIG_ZSDR_DIAG16_WIDE4 of the web build): the rate and format in /info.
if(ZSDR_WEB_TEST_WIDE4)
  target_compile_definitions(app PRIVATE CONFIG_ZSDR_DIAG16_WIDE4=1)
endif()
target_include_directories(app PRIVATE ${ZSDR_WEB} ${VRT} ${CMAKE_CURRENT_LIST_DIR}/../../../include)
