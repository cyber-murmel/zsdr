# SPDX-License-Identifier: GPL-3.0-or-later
#
# The vector kernels of lib/dsp with a non-C backend (core, rs, fe, copy, pow, fft16, pack, fs4) against their C
# models: bit equality on fixed-seed random data, and the cycles of both. On native_sim the public
# names are aliases of the models and the test runs; on the ESP32-S3 it is built (build only), the
# kernels there are the PIE assembly.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zdsp_kern)

# The placement tags of the kernels (ZSDR_CODE, ZSDR_ASM_SECTION) read the generated rules.
include(${CMAKE_CURRENT_LIST_DIR}/../../../lib/zsdr/place.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../../../lib/dsp/zdsp.cmake)

target_sources(app PRIVATE src/main.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../include)
zdsp_add(app MODULES core rs fe copy pow fft16 pack fs4)
