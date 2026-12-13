# SPDX-License-Identifier: GPL-3.0-or-later
#
# The S3 boards that transmit or receive keep the crystal calibration (`cal`, app_cal.c) in settings
# (ZMS) on the storage partition, with the board's starting value in boards/<board>.conf until one is
# stored
# (calstore_zms.conf, calstore_zms.overlay). Include it before find_package, which reads the lists;
# BOARD is not set yet where sysbuild passes it in its cache file or it comes from the environment:
#   include(${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/calstore_zms.cmake)
set(calstore_board "${BOARD}")
if(NOT calstore_board AND DEFINED SYSBUILD_CACHE)
  file(STRINGS "${SYSBUILD_CACHE}" calstore_board REGEX "^BOARD:STRING=" LIMIT_COUNT 1)
  string(REGEX REPLACE "^BOARD:STRING=" "" calstore_board "${calstore_board}")
endif()
if(NOT calstore_board)
  set(calstore_board "$ENV{BOARD}")
endif()
if(calstore_board MATCHES "^(esp32s3_devkitc|xiao_esp32s3)(/|$)")
  list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/calstore_zms.conf)
  list(APPEND EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/calstore_zms.overlay)
endif()
