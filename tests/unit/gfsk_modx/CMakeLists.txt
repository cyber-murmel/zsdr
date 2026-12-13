# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of the generalised GFSK modulator (lib/gfsk/gfsk_modx.c) on native_sim, against a
# double precision model that integrates the Gaussian frequency pulse numerically. The module has
# no Zephyr dependency, so it is compiled directly as an extra source.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(gfsk_modx_unit)

target_sources(app PRIVATE src/main.c ${CMAKE_CURRENT_LIST_DIR}/../../../lib/gfsk/gfsk_modx.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../include
  ${CMAKE_CURRENT_LIST_DIR}/../../../lib/app_common/include)
