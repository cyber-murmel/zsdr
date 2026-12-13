# SPDX-License-Identifier: GPL-3.0-or-later

include(${CMAKE_CURRENT_LIST_DIR}/sources.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../gfsk/sources.cmake)

zephyr_library()
zephyr_library_sources(${FLRC_SOURCES} ${GFSK_RATE_SOURCES})
zephyr_library_include_directories(${CMAKE_CURRENT_LIST_DIR}/../../include)
