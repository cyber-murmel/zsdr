# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit tests on native_sim, one image with two ztest suites. The modules have no Zephyr
# dependencies, so they are compiled directly as extra sources:
#  - lora_tx: lib/lora/lora_tx.c, together with the host receiver lora_phy.c (portable loops, no
#    vector kernels) that the loopback cases feed (src/tx.c);
#  - lora_cal: lib/app_common/src/app_cal_math.c, the arithmetic of `slora cal run` (src/cal.c).

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(lora_tx_unit)

set(PHY_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../lib/lora)
set(CAL_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../lib/app_common)

target_sources(app PRIVATE
  src/tx.c
  src/cal.c
  ${PHY_DIR}/lora_tx.c
  ${PHY_DIR}/lora_phy.c
  ${CAL_DIR}/src/app_cal_math.c)
target_include_directories(app PRIVATE
  ${PHY_DIR}
  ${CAL_DIR}/include
  ${CMAKE_CURRENT_LIST_DIR}/../../../include
  ${CMAKE_CURRENT_LIST_DIR}/../../common/include)
