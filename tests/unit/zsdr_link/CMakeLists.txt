# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit tests, one image with two ztest suites, on native_sim:
#  - zsdr_link: include/zsdr/zsdr_link.h, the framed serial link's codec (src/link.c);
#  - zsdr_link_host: lib/zsdr/src/zsdr_link_host.c, the host side of the serial transport: requests
#    and the splitter of the radio's stream (src/host.c).

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zsdr_link_unit)

set(common ${CMAKE_CURRENT_LIST_DIR}/../../../lib/zsdr)
target_sources(app PRIVATE src/link.c src/host.c ${common}/src/zsdr_link_host.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../include)
