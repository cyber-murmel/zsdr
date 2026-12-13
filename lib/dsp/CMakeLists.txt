# SPDX-License-Identifier: GPL-3.0-or-later

if(NOT CONFIG_ZSDR_AS_EXTENSION)
  include(${CMAKE_CURRENT_LIST_DIR}/zdsp.cmake)
  # core is the library itself (CONFIG_ZDSP, which this folder needs); the others are selected by their users.
  set(zdsp_modules core)
  foreach(mod rs fe copy dmacopy pow fft16 pack fs4 cic atan2 polar gate design)
    string(TOUPPER ${mod} MOD)
    if(CONFIG_ZDSP_${MOD})
      list(APPEND zdsp_modules ${mod})
    endif()
  endforeach()
  zephyr_library_named(zdsp)
  # The app may claim every module and the modules are added after Zephyr
  # dropped empty libraries from the link, so the library holds one empty file.
  zephyr_library_sources(${ZEPHYR_BASE}/misc/empty_file.c)
  zephyr_library_include_directories(${CMAKE_CURRENT_LIST_DIR}/../../include)
  # An app's own zdsp_add() claims first: the library takes what is left, at the end of the app's CMakeLists.txt.
  zdsp_select_for_library(${zdsp_modules})
endif()
