# SPDX-License-Identifier: GPL-3.0-or-later
#
# The hot flash block (CONFIG_ZSDR_HOT_TEXT, place.cmake): its wrapper
# ${ZEPHYR_BINARY_DIR}/zsdr_hot_text.ld from hot_text.ld.in, which zsdr_place_foreign() makes
# again with the lists, and the check of the SoC linker script's hook.

include_guard(GLOBAL)

# The SoC linker script must take TEXT_SECTIONS snippets, ahead of the flash text's catch-all.
function(zsdr_hot_text_hook_check script)
  file(READ ${script} text)
  string(FIND "${text}" "snippets-text-sections.ld" at)
  if(at EQUAL -1)
    message(FATAL_ERROR "CONFIG_ZSDR_HOT_TEXT: ${script} has no TEXT_SECTIONS hook "
      "(#include <snippets-text-sections.ld> ahead of the flash text's catch-all, Zephyr commit "
      "\"soc: espressif: let applications place code in esp32s3 flash text\")")
  endif()
endfunction()

# The wrapper, which includes the lists of the apps' ZSDR_HOTBLOCK calls (zsdr_place_foreign(),
# global property zsdr_hot_text_lists) in the order of the calls.
function(zsdr_hot_text_configure)
  get_property(lists GLOBAL PROPERTY zsdr_hot_text_lists)
  set(includes "/* No list: what the rules place in ZSDR_HOTBLOCK only. */")
  if(lists)
    set(includes "")
    foreach(list ${lists})
      string(APPEND includes "#include \"${list}\"\n")
    endforeach()
  endif()
  set(ZSDR_HOT_TEXT_INCLUDE "${includes}")
  configure_file(${CMAKE_CURRENT_FUNCTION_LIST_DIR}/hot_text.ld.in
                 ${ZEPHYR_BINARY_DIR}/zsdr_hot_text.ld @ONLY)
endfunction()
