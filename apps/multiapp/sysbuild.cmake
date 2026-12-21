# SPDX-License-Identifier: GPL-3.0-or-later

if(BOARD_QUALIFIERS MATCHES "esp32s31")
  # sysbuild/mcuboot.overlay gives MCUboot the S3 boards' flash layout; the ESP32-S31 has its own.
  set(mcuboot_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/sysbuild/mcuboot_s31.overlay
      CACHE INTERNAL "MCUboot's devicetree overlay")
  set(mcuboot_EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/sysbuild/mcuboot_s31.conf
      CACHE INTERNAL "MCUboot's extra Kconfig fragments")
endif()

# The project's own signing key (lib/app_common/sysbuild/Kconfig.signing, apps/multiapp/Kconfig.sysbuild).
include(${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/sysbuild/signing.cmake)

if(BOARD MATCHES "^esp32s31_function_coreboard")
  # The CoreBoard is a network host: Ethernet, addresses, a name (doc/dev/network-services.md). Its
  # devicetree part is #included by boards/esp32s31_function_coreboard_esp32s31_hpcore.overlay.
  # Fragments given with -Dmultiapp_EXTRA_CONF_FILE (hil.conf) stay.
  # mcumgr.conf: MCUmgr over UDP behind the arm gate (src/netsvc.c).
  # ssh.conf: the SSH server, public key login only (src/sshd.c, src/console_mux.c).
  # The web build (SB_CONFIG_MULTIAPP_WEB): no SSH, web.conf after the net fragments (it overrides them); its overlay
  # takes the shell back to UART0 and makes the OTG port a host. Both come before the user's fragments and overlays
  # (-Dmultiapp_EXTRA_CONF_FILE, -Dmultiapp_EXTRA_DTC_OVERLAY_FILE), so those can override them, and the lists are
  # rebuilt on every configure, so that a reconfigure adds nothing twice.
  set(net_dir ${CMAKE_CURRENT_LIST_DIR}/../../lib/app_common/net)
  if(SB_CONFIG_MULTIAPP_WEB)
    set(ours ${net_dir}/net.conf ${net_dir}/mcumgr.conf ${CMAKE_CURRENT_LIST_DIR}/ncm.conf ${CMAKE_CURRENT_LIST_DIR}/web.conf)
    if(SB_CONFIG_MULTIAPP_WEB_TEST)
      list(APPEND ours ${CMAKE_CURRENT_LIST_DIR}/web_test.conf)
    endif()
    set(user_conf ${multiapp_EXTRA_CONF_FILE})
    list(REMOVE_ITEM user_conf ${ours})
    set(multiapp_EXTRA_CONF_FILE ${ours} ${user_conf} CACHE INTERNAL "multiapp's extra Kconfig fragments")
    set(ours_overlay ${CMAKE_CURRENT_LIST_DIR}/web.overlay)
    set(user_overlay ${multiapp_EXTRA_DTC_OVERLAY_FILE})
    list(REMOVE_ITEM user_overlay ${ours_overlay})
    set(multiapp_EXTRA_DTC_OVERLAY_FILE ${ours_overlay} ${user_overlay}
        CACHE INTERNAL "multiapp's extra devicetree overlays")
  else()
    foreach(frag net mcumgr ssh)
      if(NOT "${multiapp_EXTRA_CONF_FILE}" MATCHES "app_common/net/${frag}\\.conf")
        set(multiapp_EXTRA_CONF_FILE ${multiapp_EXTRA_CONF_FILE} ${net_dir}/${frag}.conf
            CACHE INTERNAL "multiapp's extra Kconfig fragments")
      endif()
    endforeach()
    # The USB network (vrt_49_2's profile), after the net fragments whose stack it needs.
    if(NOT "${multiapp_EXTRA_CONF_FILE}" MATCHES "/ncm\\.conf")
      set(multiapp_EXTRA_CONF_FILE ${multiapp_EXTRA_CONF_FILE} ${CMAKE_CURRENT_LIST_DIR}/ncm.conf
          CACHE INTERNAL "multiapp's extra Kconfig fragments")
    endif()
  endif()
endif()
