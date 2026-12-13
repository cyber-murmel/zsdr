# SPDX-License-Identifier: GPL-3.0-or-later
#
# The channelizer's definition (zsdr_pfb.h) and its prototype design (module design of lib/dsp,
# zdsp_design_pfb_proto()), for zsdr_pfbq.cmake and the tests' float reference. The design builds with the
# same flags everywhere (design.cmake: -O2, multiply-adds fused), so that every app and test of a
# target gets the same taps bit for bit.

include_guard(DIRECTORY)

include(${CMAKE_CURRENT_LIST_DIR}/../dsp/zdsp.cmake)

target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../include)
zdsp_add(app MODULES design)
