# SPDX-License-Identifier: GPL-3.0-or-later

include(${CMAKE_CURRENT_LIST_DIR}/sources.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../gfsk/sources.cmake)

zephyr_library()
# What the framers need of lib/gfsk: the 2 samples per symbol receiver (gfsk_d2.c, with the rate front
# end it runs on), the sync search and the modulator. Not GFSK_SOURCES and GFSK_ASM (gfsk_demod.c, gfsk_mod.c
# and the S3 kernels, the Ubertooth app's): an app that compiles those itself and sets CONFIG_ZSDR_FLRC gets
# no second copy. gfsk_rate.c (the 4 samples per symbol chain, on gfsk_demod.c) is not needed either.
set(FLRC_GFSK_SOURCES ${GFSK_RATE_SOURCES})
list(FILTER FLRC_GFSK_SOURCES EXCLUDE REGEX "gfsk_rate\\.c$")
zephyr_library_sources(${FLRC_SOURCES} ${FLRC_TX_SOURCES} ${FLRC_GFSK_SOURCES} ${GFSK_MODX_SOURCES})
zephyr_library_include_directories(${CMAKE_CURRENT_LIST_DIR}/../../include)
if(CONFIG_ZSDR_FLRC_IRAM)
  zephyr_library_compile_definitions(FLRC_PHY_IRAM GFSK_D2_IRAM)
endif()
if(CONFIG_ZSDR_FLRC_SPEED)
  # The framer and the receiver at -O2 (the build's -Os otherwise); the ROM's memcpy is a byte loop.
  set_source_files_properties(${FLRC_SOURCES} ${FLRC_GFSK_SOURCES}
    PROPERTIES COMPILE_OPTIONS "-O2;-fno-tree-loop-distribute-patterns")
endif()
if(CONFIG_ZSDR_FLRC_PIE)
  # gfsk_d2.c's filter on the vector kernel (the declarations need SDRDSP_PIE_KERN where sdrdsp.h is read).
  set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/../gfsk/gfsk_d2.c
    PROPERTIES COMPILE_DEFINITIONS "GFSK_D2_PIE;SDRDSP_PIE_KERN")
  # The Viterbi trellis of the coded frames (flrc_fec_pie.S, flrc_fec.c has its C twin).
  zephyr_library_sources(${CMAKE_CURRENT_LIST_DIR}/flrc_fec_pie.S)
  set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/flrc_fec.c
    PROPERTIES COMPILE_DEFINITIONS "FLRC_FEC_PIE;SDRDSP_PIE_KERN")
endif()
