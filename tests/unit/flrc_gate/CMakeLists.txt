# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of the burst gate, the span classifier and the gate servo of lib/sdrdsp on native_sim,
# on synthetic streams (Gaussian noise from tests/common/include/test_rng.h, constant envelope
# bursts with phase steps, multi tone and noise bursts).

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(flrc_gate_unit)

set(SDRDSP_LIB ${CMAKE_CURRENT_LIST_DIR}/../../../lib/sdrdsp)

target_sources(app PRIVATE src/main.c ${SDRDSP_LIB}/sdrdsp_gate.c ${SDRDSP_LIB}/sdrdsp_class.c
  ${SDRDSP_LIB}/sdrdsp_servo.c)
target_include_directories(app PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/../../../include ${CMAKE_CURRENT_LIST_DIR}/../../common/include)
