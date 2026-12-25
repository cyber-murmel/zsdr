# SPDX-License-Identifier: GPL-3.0-or-later
#
# zsdr_place_foreign(<region> <list file> [BUDGET <bytes>]): code the placement rules cannot tag
# (Zephyr, the HAL, libraries: their sources carry no ZSDR_PLACE tag) goes to a region through a
# list of linker script statements, "FILE(SECTION ...)". scripts/place/hot_text.py writes one from
# CPU profiles; doc/dev/_code-placement/ says when to use it.
#
# Regions:
#   ZSDR_IRAM      the SoC's IRAM text, through the RAMFUNC_SECTION hook of its linker script (every
#                  Espressif SoC's has the hook; configure stops where it is missing).
#   ZSDR_HOTBLOCK  the ESP32-S3's hot flash block, aligned to the instruction cache's way
#                  (hot_text.cmake). It does nothing without CONFIG_ZSDR_HOT_TEXT, and its budget
#                  defaults to CONFIG_ZSDR_HOT_TEXT_BUDGET.
# Any other region is an error. Libraries and apps may call it any number of times. ZSDR_HOTBLOCK
# lists enter the block in the order of the calls; Zephyr sorts the RAMFUNC_SECTION snippets of
# ZSDR_IRAM lists by file path (zephyr_linker_sources_flush), so their order is not the order of
# the calls. It only matters where two patterns claim the same input section (the first match
# wins): keep the lists of an image apart.
#
# After the link scripts/place/foreign.py fails the build for a pattern that matches nothing in the
# linked image, a matched section outside the region, a clone left behind in the flash, an
# allowance ("zsdr-allow <pattern>: <reason>" in a comment) that is no longer needed and a list
# beyond its budget. place_report.py reports every list (zephyr/zsdr_foreign.tsv names them).

include_guard(GLOBAL)
include(${CMAKE_CURRENT_LIST_DIR}/hot_text.cmake)

file(WRITE ${ZEPHYR_BINARY_DIR}/zsdr_foreign.tsv "")

# The SoC linker script must take RAMFUNC_SECTION snippets.
function(zsdr_foreign_ramfunc_hook_check script)
  file(READ ${script} text)
  string(FIND "${text}" "snippets-ramfunc-section.ld" at)
  if(at EQUAL -1)
    message(FATAL_ERROR "zsdr_place_foreign(ZSDR_IRAM): ${script} has no RAMFUNC_SECTION hook "
      "(#include <snippets-ramfunc-section.ld> in its iram0 text)")
  endif()
endfunction()

# Run <command> after the link: from an app as a target after the ELF, from a library with the
# post-build commands.
function(zsdr_foreign_after_link target)
  if(DEFINED logical_target_for_zephyr_elf)
    add_custom_target(${target} ALL COMMAND ${ARGN})
    add_dependencies(${target} ${logical_target_for_zephyr_elf})
  else()
    set_property(GLOBAL APPEND PROPERTY extra_post_build_commands COMMAND ${ARGN})
  endif()
endfunction()

function(zsdr_place_foreign region list)
  cmake_parse_arguments(PARSE_ARGV 2 arg "" "BUDGET" "")
  if(arg_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "zsdr_place_foreign(): unknown arguments: ${arg_UNPARSED_ARGUMENTS}")
  endif()
  if(arg_KEYWORDS_MISSING_VALUES)
    message(FATAL_ERROR "zsdr_place_foreign(): ${arg_KEYWORDS_MISSING_VALUES} needs a value")
  endif()
  if(DEFINED arg_BUDGET AND NOT arg_BUDGET MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "zsdr_place_foreign(): BUDGET ${arg_BUDGET} is not a positive number of bytes")
  endif()
  if(NOT region MATCHES "^ZSDR_(IRAM|HOTBLOCK)$")
    message(FATAL_ERROR "zsdr_place_foreign(): region ${region} is none of ZSDR_IRAM, ZSDR_HOTBLOCK")
  endif()
  get_filename_component(list ${list} ABSOLUTE)
  if(NOT EXISTS ${list})
    message(FATAL_ERROR "zsdr_place_foreign(): no ${list}")
  endif()
  set(budget ${arg_BUDGET})
  if(region STREQUAL ZSDR_HOTBLOCK)
    if(NOT CONFIG_ZSDR_HOT_TEXT)
      return()
    endif()
    if(NOT budget)
      set(budget ${CONFIG_ZSDR_HOT_TEXT_BUDGET})
    endif()
    set_property(GLOBAL APPEND PROPERTY zsdr_hot_text_lists ${list})
    zsdr_hot_text_configure()
  else()
    zsdr_foreign_ramfunc_hook_check(${SOC_LINKER_SCRIPT})
    zephyr_linker_sources(RAMFUNC_SECTION ${list})
  endif()

  file(APPEND ${ZEPHYR_BINARY_DIR}/zsdr_foreign.tsv "${region}\t${budget}\t${list}\n")
  get_property(count GLOBAL PROPERTY zsdr_foreign_count)
  math(EXPR count "${count} + 1")
  set_property(GLOBAL PROPERTY zsdr_foreign_count ${count})
  set(budget_args)
  if(budget)
    set(budget_args --budget ${budget})
  endif()
  zsdr_foreign_after_link(zsdr_foreign_${count} ${PYTHON_EXECUTABLE}
    ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../scripts/place/foreign.py
    ${ZEPHYR_BINARY_DIR}/${CONFIG_KERNEL_BIN_NAME}.elf ${ZEPHYR_BINARY_DIR}/${CONFIG_KERNEL_BIN_NAME}.map
    ${list} --region ${region} ${budget_args})
endfunction()
