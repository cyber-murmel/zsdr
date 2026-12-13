# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit tests of apps/vrt_49_2 on native_sim, one image with two ztest suites:
#  - vrt_eth: the receive path: the packetizer (vrt_pkt.c), the staging cells (vrt_cells.c), the
#    frame templates (netframe.c) and the cookie protocol (ctlproto.c), against libvrt's own
#    encoding (src/eth.c);
#  - vrt_vfy: the 80 MS/s check's state machine (rx_verify.c): whose answer counts, with the library's
#    zsdr_diag16_ring_verify(), the engine's mode and the MAC's hold stubbed so that the test decides
#    when and what the thread answers (src/vfy.c).

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(vrt_eth_unit)

set(APP ${CMAKE_CURRENT_LIST_DIR}/../../../apps/vrt_49_2/src)
target_sources(app PRIVATE
  src/eth.c
  src/vfy.c
  ${APP}/vrt_pkt.c
  ${APP}/vrt_cells.c
  ${APP}/ctlproto.c
  ${APP}/netframe.c
  ${APP}/rx_verify.c)
target_include_directories(app PRIVATE ${APP} ${CMAKE_CURRENT_LIST_DIR}/../../../include)
# rx_verify.c is compiled with the check on and nothing else is.
set_source_files_properties(${APP}/rx_verify.c src/vfy.c
  PROPERTIES COMPILE_DEFINITIONS CONFIG_APP_VRT_RX80_VERIFY=1)
# the count of lost samples is kept by the web build only: the test asks for it
target_compile_definitions(app PRIVATE VRT_CELLS_COUNT_LOST=1)
