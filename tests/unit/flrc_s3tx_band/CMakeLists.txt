# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of the S3 transmitter's band edge check, apps/flrc/src/s3tx_band.h, on native_sim.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(flrc_s3tx_band_unit)

target_sources(app PRIVATE src/main.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../apps/flrc/src)
