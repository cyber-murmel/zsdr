# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of apps/multiapp/src/webproto.h on native_sim: the shared name zsdr.local and the redirect to the
# board's own name, which both web images (multiapp's web build and zsdr-web) answer for "/".

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(webproto_unit)

target_sources(app PRIVATE src/main.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../apps/multiapp/src)
