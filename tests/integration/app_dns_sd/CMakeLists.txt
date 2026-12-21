# SPDX-License-Identifier: GPL-3.0-or-later
#
# lib/app_common/include/app_dns_sd.h on native_sim: the _http._tcp and _vita49._udp records answer with the hostname as instance and as
# SRV target, also after the hostname got its postfix (CONFIG_NET_TEST makes the listening-port check pass).

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(app_dns_sd_integration)

target_sources(app PRIVATE src/main.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../lib/app_common/include
                                       ${ZEPHYR_BASE}/subsys/net/lib/dns)
