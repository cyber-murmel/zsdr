# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.20.0)

# ESP32-S31 (USB_HS): the crystal calibration kept in settings on ZMS in the calibration partition, with the
# die temperature. Before find_package, which reads the lists; the variant's Kconfig choice is not known yet.
include(${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/calstore_s31.cmake)
if(calstore_s31)
  list(APPEND EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/dietemp.overlay)
endif()

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zsdr_osmosdr)

# The sources of the variant the SoC selects (Kconfig, OSMOSDR_VARIANT).
include(${CMAKE_CURRENT_LIST_DIR}/sources.cmake)
