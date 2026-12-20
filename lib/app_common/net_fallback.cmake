# SPDX-License-Identifier: GPL-3.0-or-later
#
# app_net_fallback.h: addresses for a board without a router. Included by common.cmake and by the apps that do not
# include it (zsdr-web, vrt_49_2's S31 variant). Nothing is built without CONFIG_APP_NET_FALLBACK.

if(CONFIG_APP_NET_FALLBACK)
  target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/include)
  target_sources(app PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/src/app_net_fallback.c
    ${CMAKE_CURRENT_LIST_DIR}/src/app_net_fallback_core.c)
endif()
