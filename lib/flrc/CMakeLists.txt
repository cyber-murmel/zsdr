# SPDX-License-Identifier: GPL-3.0-or-later

include(${CMAKE_CURRENT_LIST_DIR}/sources.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../gfsk/sources.cmake)

zephyr_library()
# gfsk_rate.c (the rate front end) runs on gfsk_demod.c, whose vector kernels are S3 assembly;
# the transmitter (flrc_tx.c) modulates with gfsk_modx.c.
zephyr_library_sources(${FLRC_SOURCES} ${FLRC_TX_SOURCES} ${GFSK_RATE_SOURCES} ${GFSK_SOURCES}
  ${GFSK_MODX_SOURCES})
if(CONFIG_SOC_SERIES_ESP32S3)
  zephyr_library_sources(${GFSK_ASM})
endif()
zephyr_library_include_directories(${CMAKE_CURRENT_LIST_DIR}/../../include)
if(CONFIG_ZSDR_FLRC_IRAM)
  zephyr_library_compile_definitions(FLRC_PHY_IRAM GFSK_D2_IRAM)
endif()
