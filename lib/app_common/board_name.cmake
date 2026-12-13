# SPDX-License-Identifier: GPL-3.0-or-later
#
# Sets app_board to the board name (with its qualifiers) before find_package, when BOARD is not
# set yet: sysbuild passes it in its cache file, or it comes from the environment. Include it
# from an app's CMakeLists.txt to choose Kconfig and overlay fragments by board:
#   include(${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/board_name.cmake)
set(app_board "${BOARD}")
if(NOT app_board AND DEFINED SYSBUILD_CACHE)
  file(STRINGS "${SYSBUILD_CACHE}" app_board REGEX "^BOARD:STRING=" LIMIT_COUNT 1)
  string(REGEX REPLACE "^BOARD:STRING=" "" app_board "${app_board}")
endif()
if(NOT app_board)
  set(app_board "$ENV{BOARD}")
endif()
