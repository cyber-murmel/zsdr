# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of lib/dsp/atan2 (include/zdsp/atan2.h): every variant against the outputs the callers' own code
# gave before it moved there (src/golden.h), bit for bit on native_sim, both quotients of the binary angle
# (divide and reciprocal table, the second exhaustively against the first) and the float leading zero count.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zdsp_atan2_unit)

include(${CMAKE_CURRENT_LIST_DIR}/../../../lib/dsp/zdsp.cmake)
zdsp_add(app MODULES atan2)

target_sources(app PRIVATE src/main.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../include)
