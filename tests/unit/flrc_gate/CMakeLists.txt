# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of the burst gate, the span classifier and the gate servo of lib/dsp on native_sim,
# on synthetic streams (Gaussian noise from tests/common/include/test_rng.h, constant envelope
# bursts with phase steps, multi tone and noise bursts).

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(flrc_gate_unit)

include(${CMAKE_CURRENT_LIST_DIR}/../../../lib/dsp/zdsp.cmake)

target_sources(app PRIVATE src/main.c)
zdsp_add(app MODULES gate)
target_include_directories(app PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/../../../include ${CMAKE_CURRENT_LIST_DIR}/../../common/include)
