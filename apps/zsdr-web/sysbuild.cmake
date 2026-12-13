# SPDX-License-Identifier: GPL-3.0-or-later
#
# MCUboot of this image (sysbuild.conf) on the ESP32-S31: the flash layout and the trimmed configuration of
# apps/multiapp, which every S31 image shares (boards/ includes the layout too).
include(${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/sysbuild/mcuboot_s31.cmake)

if(BOARD MATCHES "^esp32s31_function_coreboard")
  # The network defaults (hostname with the MAC, mDNS) and MCUmgr behind the arm gate (src/netsvc.c). The fragments
  # come after prj.conf and socs/, so net_override.conf, last, restores this image's own sizing for the stream.
  foreach(frag
      ${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/net/net.conf
      ${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/net/mcumgr.conf
      ${CMAKE_CURRENT_LIST_DIR}/net_override.conf)
    if(NOT "${zsdr-web_EXTRA_CONF_FILE}" MATCHES "${frag}")
      set(zsdr-web_EXTRA_CONF_FILE ${zsdr-web_EXTRA_CONF_FILE} ${frag} CACHE INTERNAL
          "zsdr-web's extra Kconfig fragments")
    endif()
  endforeach()
endif()
