# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of lib/dsp/pack (include/zdsp/pack.h): the block pack's C model, the widening and the
# saturations against the outputs the callers' own code gave before it moved there (src/golden.h), bit for
# bit on native_sim. The kernel is checked against the model on the board by tests/bench/zdsp_kern.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zdsp_pack_unit)

include(${CMAKE_CURRENT_LIST_DIR}/../../../lib/dsp/zdsp.cmake)
zdsp_add(app MODULES pack)

target_sources(app PRIVATE src/main.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../include)
