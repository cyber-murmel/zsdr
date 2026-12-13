# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit tests of the small lib/dsp modules in one image, one ztest suite per module (each keeps its old
# suite name, so twister still lists every case by name):
#   atan2  (include/zdsp/atan2.h): every variant against the callers' old outputs (src/atan2/golden.h), both
#          quotients of the binary angle and the float leading zero count.
#   cic    (include/zdsp/cic.h): the CIC core against the CRCs of the diagnostic bus and the receiver's decimator.
#   fs4    (include/zdsp/fs4.h): the -fs/4 mixer's C model and per sample step.
#   pack   (include/zdsp/pack.h): the block pack's C model, the widening and the saturations.
#   polar  (include/zdsp/polar.h): the C reference against the exact angle and square root, and its phase bound.
#   rotate (zdsp_rotate_q15 in include/zdsp/zdsp.h): the rotation x exp(-j phi) of the GFSK and LoRa front ends.
# All bit exact on native_sim; the kernels are checked against the models on the board by tests/bench/zdsp_kern.
# Each suite keeps its golden and input headers in its own folder under src/ (the names repeat).

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zdsp_ops_unit)

include(${CMAKE_CURRENT_LIST_DIR}/../../../lib/dsp/zdsp.cmake)
zdsp_add(app MODULES atan2 cic fs4 pack polar)

target_sources(app PRIVATE
  src/atan2/atan2.c
  src/cic/cic.c
  src/fs4/fs4.c
  src/pack/pack.c
  src/polar/polar.c
  src/rotate/rotate.c)
target_include_directories(app PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/../../../lib/zsdr/src
  ${CMAKE_CURRENT_LIST_DIR}/../../../include)
