# SPDX-License-Identifier: GPL-3.0-or-later
#
# MCUboot of this image (sysbuild.conf) on the ESP32-S31: the flash layout and the trimmed configuration of
# apps/multiapp, which every S31 image shares (boards/ includes the layout too).
include(${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/sysbuild/mcuboot_s31.cmake)

if(BOARD MATCHES "^esp32s31_function_coreboard")
  # The network defaults (hostname with the MAC, mDNS) and MCUmgr behind the arm gate (src/netsvc.c). The fragments
  # come after prj.conf and socs/, so net_override.conf, last, restores this image's own sizing for the stream.
  # -DZSDR_WEB_USB_STICK=y adds stick.conf (the page from a USB stick, for development).
  # The cached list outlives a configure: our fragments are taken out of it and put back in this configure's order,
  # so the stick fragment is gone when the option is now off. Entries of others stay in front.
  set(stick_frag ${CMAKE_CURRENT_LIST_DIR}/stick.conf)
  set(frags
      ${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/net/net.conf
      ${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/net/mcumgr.conf
      ${CMAKE_CURRENT_LIST_DIR}/net_override.conf)
  set(extra ${zsdr-web_EXTRA_CONF_FILE})
  list(REMOVE_ITEM extra ${stick_frag} ${frags})
  if(ZSDR_WEB_USB_STICK)
    set(frags ${stick_frag} ${frags})
  endif()
  set(zsdr-web_EXTRA_CONF_FILE ${extra} ${frags} CACHE INTERNAL "zsdr-web's extra Kconfig fragments")
endif()
