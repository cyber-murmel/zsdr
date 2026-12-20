# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit tests of lib/app_common/src/app_net_fallback_core.c on native_sim: the addresses a board derives from its device
# ID and the state machine behind app_net_fallback_start(), without any networking.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(app_net_fallback_unit)

set(COMMON ${CMAKE_CURRENT_LIST_DIR}/../../../lib/app_common/src)
target_sources(app PRIVATE src/main.c ${COMMON}/app_net_fallback_core.c)
target_include_directories(app PRIVATE ${COMMON})
