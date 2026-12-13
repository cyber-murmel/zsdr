# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of lib/dsp/cic (include/zdsp/cic.h): the CIC core against the CRCs the diagnostic bus's
# diag_cic_run and the receiver's decimator gave before they shared it (src/golden.h), bit for bit on native_sim.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zdsp_cic_unit)

include(${CMAKE_CURRENT_LIST_DIR}/../../../lib/dsp/zdsp.cmake)
zdsp_add(app MODULES cic)

target_sources(app PRIVATE src/main.c)
target_include_directories(app PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/../../../lib/zsdr/src
  ${CMAKE_CURRENT_LIST_DIR}/../../../include)
