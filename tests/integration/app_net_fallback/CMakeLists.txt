# SPDX-License-Identifier: GPL-3.0-or-later
#
# lib/app_common/src/app_net_fallback.c on native_sim with the real network stack over a dummy Ethernet device: the
# frames the board sends (router advertisements, ARP probes) are caught in its send function, a lease and a router are
# added to the interface as the stack would.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(app_net_fallback_integration)

include(${CMAKE_CURRENT_LIST_DIR}/../../../lib/app_common/net_fallback.cmake)
target_sources(app PRIVATE src/main.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../lib/app_common/src)
