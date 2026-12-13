# SPDX-License-Identifier: GPL-3.0-or-later

if(NOT CONFIG_ZSDR_AS_EXTENSION)
  include(${CMAKE_CURRENT_LIST_DIR}/sources.cmake)
  if(CONFIG_ZSDR_SDRDSP_PIE_KERN)
    zephyr_library()
    zephyr_library_sources(${SDRDSP_SOURCES} ${SDRDSP_PIE_SOURCES} ${SDRDSP_PIE_ASM})
    zephyr_library_compile_definitions(SDRDSP_PIE_KERN)
  endif()
endif()
