# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of lib/dsp/fs4 (include/zdsp/fs4.h): the -fs/4 mixer's C model and its per sample step against
# the CRCs the ring's own scalar step gave before the module existed (src/golden.h), bit for bit on
# native_sim. The kernel is checked against the model on the board by tests/bench/zdsp_kern.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zdsp_fs4_unit)

include(${CMAKE_CURRENT_LIST_DIR}/../../../lib/dsp/zdsp.cmake)
zdsp_add(app MODULES fs4)

target_sources(app PRIVATE src/main.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../include)
