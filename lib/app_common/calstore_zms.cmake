# SPDX-License-Identifier: GPL-3.0-or-later
#
# The S3 boards that transmit or receive keep the crystal calibration (`cal`, app_cal.c) in settings
# (ZMS) on the storage partition, with the board's starting value in boards/<board>.conf until one is
# stored
# (calstore_zms.conf, calstore_zms.overlay). Include it before find_package, which reads the lists;
# BOARD is not set yet in a sysbuild (board_name.cmake):
#   include(${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/calstore_zms.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/board_name.cmake)
if(app_board MATCHES "^(esp32s3_devkitc|xiao_esp32s3)(/|$)")
  list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/calstore_zms.conf)
  list(APPEND EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/calstore_zms.overlay)
endif()
