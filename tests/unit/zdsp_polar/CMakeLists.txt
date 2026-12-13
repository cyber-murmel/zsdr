# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of lib/dsp/polar (include/zdsp/polar.h): the C reference against the exact angle and square root
# (double precision) on native_sim, and the documented bound of its phase. The CORDIC backend is checked
# against the reference on the board by tests/bench/zdsp_kern.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zdsp_polar_unit)

include(${CMAKE_CURRENT_LIST_DIR}/../../../lib/dsp/zdsp.cmake)
zdsp_add(app MODULES polar)

target_sources(app PRIVATE src/main.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../include)
