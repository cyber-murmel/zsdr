# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.20.0)

# The crystal calibration in ZMS on the S3 boards that receive; before find_package.
include(${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/calstore_zms.cmake)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(flrc)

# USB shell and DFU on the OTG port, system thread pinning, crash records.
include(${ZEPHYR_ZSDR_MODULE_DIR}/lib/app_common/common.cmake)

target_sources(app PRIVATE src/main.c)
target_sources(app PRIVATE src/cal.c src/rx.c src/rx_burst.c src/modecfg.c ${ZEPHYR_ZSDR_MODULE_DIR}/lib/app_common/src/app_rx.c ${ZEPHYR_ZSDR_MODULE_DIR}/lib/app_common/src/app_cal.c ${ZEPHYR_ZSDR_MODULE_DIR}/lib/app_common/src/app_cal_math.c)
if(CONFIG_ZSDR_FLRC_PROF)
  target_sources(app PRIVATE src/prof.c)
endif()
target_sources_ifdef(CONFIG_APP_FLRC_TX app PRIVATE src/s3tx.c ${ZEPHYR_ZSDR_MODULE_DIR}/lib/app_common/src/app_s3tx.c)
target_include_directories(app PRIVATE ../../include)
