# SPDX-License-Identifier: GPL-3.0-or-later
#
# MCUboot of this image on the ESP32-S31 (the board's default bootloader): the flash layout and the trimmed
# configuration of apps/multiapp, which every S31 image shares (boards/ or socs/ include the layout too).
include(${CMAKE_CURRENT_LIST_DIR}/../../../lib/app_common/sysbuild/mcuboot_s31.cmake)

# The ESP32-C5-Zero builds without MCUboot: the 2nd stage bootloader reserves the top 19456 bytes of
# SRAM (BOOTLOADER_DRAM_LOADER_SEG_START, soc/espressif/esp32c5/default.ld), and the plain image leaves
# 2192 bytes free, so the link fails with "SRAM code/data does not fit" (overflow of 17264 bytes).
if("${BOARD}${BOARD_QUALIFIERS}" MATCHES "waveshare_esp32c5_zero")
  message(FATAL_ERROR "rfprobe on ${BOARD} does not build with --sysbuild (MCUboot): the image has no SRAM "
                      "left beside the bootloader's reserved region. Build it without --sysbuild, see README.rst.")
endif()
