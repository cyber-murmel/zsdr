# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of zdsp_rotate_q15 (include/zdsp/zdsp.h, next to zdsp_cs): the rotation x exp(-j phi) of the
# GFSK front end and the LoRa front end against the CRCs the two callers' own expressions gave before the
# helper replaced them (src/main.c), bit for bit on native_sim.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zdsp_rotate_unit)

target_sources(app PRIVATE src/main.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../include)
