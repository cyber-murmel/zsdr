# SPDX-License-Identifier: GPL-3.0-or-later
#
# The ESP32-S31 boards keep the crystal calibration in settings on ZMS in the "calibration"
# partition (calstore_s31.conf, calstore_s31.overlay). Include it before find_package, which reads
# the lists; BOARD is not set yet in a sysbuild (board_name.cmake). It sets calstore_s31 to ON on such a board:
#   include(${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/calstore_s31.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/board_name.cmake)
set(calstore_s31 OFF)
if(app_board MATCHES "^(esp32s31_function_coreboard|ues31s043h800v480c_u)(/|$)")
  set(calstore_s31 ON)
  list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/calstore_s31.conf)
  list(APPEND EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/calstore_s31.overlay)
endif()
