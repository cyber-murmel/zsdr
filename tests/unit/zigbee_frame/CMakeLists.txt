# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit tests of lib/zigbee on native_sim, one image with two ztest suites. The library has no
# Zephyr dependency but the MIN macro, so it is compiled directly as extra sources:
#  - zigbee_crypto: zb_crypto.c (AES-128, CCM*, the MMO hash) against vectors from independent
#    implementations (src/crypto.c);
#  - zigbee_frame: zb_frame.c (NWK and APS frames, the security header, the Transport-Key
#    command), with the crypto it uses (src/frame.c).

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zigbee_frame_unit)

set(ZB_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../lib/zigbee)
target_sources(app PRIVATE
  src/crypto.c
  src/frame.c
  ${ZB_DIR}/zb_frame.c
  ${ZB_DIR}/zb_crypto.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../include)
