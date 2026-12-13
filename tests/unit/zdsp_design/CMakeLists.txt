# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of lib/dsp/design (include/zdsp/design.h): the windows, sinc, Kaiser I0 and beta and every
# tap builder, against the outputs the callers' own code gave before it moved there (src/golden.h), bit
# for bit on native_sim. Plain C, no backends.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zdsp_design_unit)

include(${CMAKE_CURRENT_LIST_DIR}/../../../lib/dsp/zdsp.cmake)
zdsp_add(app MODULES design)

set(IEEE154_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../lib/ieee802154)

target_sources(app PRIVATE src/main.c)
target_include_directories(app PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/../../../include
  ${IEEE154_DIR}
  ${CMAKE_CURRENT_LIST_DIR}/../../common/include)
