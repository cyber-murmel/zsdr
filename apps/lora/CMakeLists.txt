# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.20.0)

# The crystal calibration in ZMS on the S3 boards that transmit or receive; before find_package.
include(${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/calstore_zms.cmake)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(lora)

# On the XIAO the DRAM image must end below the ring banks (0x3fcb0000, lib/zsdr/zsdr_bank_s3.ld). With
# --sysbuild (MCUboot) it has 296 B to spare; the simple-boot loader code of a build without it adds about
# 4 KiB of IRAM and puts the image 5.5 KiB over, and the link fails. The devkitc has about 22 KiB spare.
if(BOARD MATCHES "^xiao_esp32s3" AND NOT CONFIG_BOOTLOADER_MCUBOOT)
  message(FATAL_ERROR "lora on the XIAO ESP32S3 must be built with --sysbuild (MCUboot): the simple-boot "
                      "loader code pushes the DRAM image past the ring banks at 0x3fcb0000 "
                      "(lib/zsdr/zsdr_bank_s3.ld). See doc/apps/lora.rst.")
endif()

# USB shell and DFU on the OTG port, system thread pinning, crash records.
include(${ZEPHYR_ZSDR_MODULE_DIR}/lib/app_common/common.cmake)

target_sources(app PRIVATE src/main.c)
target_sources(app PRIVATE src/cal.c ${ZEPHYR_ZSDR_MODULE_DIR}/lib/app_common/src/app_rx.c ${ZEPHYR_ZSDR_MODULE_DIR}/lib/app_common/src/app_cal.c ${ZEPHYR_ZSDR_MODULE_DIR}/lib/app_common/src/app_cal_math.c)
target_sources_ifdef(CONFIG_APP_LORA_TX app PRIVATE src/s3tx.c ${ZEPHYR_ZSDR_MODULE_DIR}/lib/app_common/src/app_s3tx.c)
target_include_directories(app PRIVATE ../../include ../../lib/lora)
