# SPDX-License-Identifier: GPL-3.0-or-later
#
# The vector kernels of lib/dsp with a non-C backend (core, rs, fe, copy, dmacopy, pow, fft16, pack, fs4) and polar (the CORDIC unit) against their C
# models: bit equality on fixed-seed random data, and the cycles of both, and the self test of the
# vector unit (core's smoke kernel, CONFIG_ZDSP_CORE_SMOKE). On native_sim the public names are aliases
# of the models and the test runs. On a chip with a vector unit (the S3's, the P4's, the S31's) the
# board scenarios run it; there the core's backend is required, so that a build without the assembler
# (the RISC-V PIE needs Espressif's) fails instead of testing the model against itself.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zdsp_kern)

# The placement tags of the kernels (ZSDR_CODE, ZSDR_ASM_SECTION) read the generated rules.
include(${CMAKE_CURRENT_LIST_DIR}/../../../lib/zsdr/place.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../../../lib/dsp/zdsp.cmake)

target_sources(app PRIVATE src/main.c src/polar.c src/dmacopy.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../include)
set(vector_backends "")
if(CONFIG_ZDSP_CAP_PIE_S3)
  list(APPEND vector_backends core:S3PIE)
elseif(CONFIG_ZDSP_CAP_PIE_V2P1)
  list(APPEND vector_backends core:P4PIE copy:P4PIE pack:P4PIE fs4:P4PIE pow:P4PIE rs:P4PIE fe:P4PIE fft16:P4PIE)
elseif(CONFIG_ZDSP_CAP_PIE_V2P2)
  list(APPEND vector_backends core:S31PIE copy:S31PIE pack:S31PIE fs4:S31PIE pow:S31PIE rs:S31PIE fe:S31PIE)
endif()
if(CONFIG_ZDSP_CAP_CORDIC)
  list(APPEND vector_backends polar:CORDIC)
endif()
if(CONFIG_ZDSP_DMACOPY_GDMA)
  list(APPEND vector_backends dmacopy:GDMA)
endif()
zdsp_add(app MODULES core rs fe copy dmacopy pow fft16 pack fs4 polar REQUIRE ${vector_backends})
