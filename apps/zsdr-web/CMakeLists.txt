# SPDX-License-Identifier: GPL-3.0-or-later
#
# The browser SDR: the CoreBoard serves a web page (from the FAT volume; a USB stick too with -DZSDR_WEB_USB_STICK=y) and streams
# VITA 49.2 packets over a WebSocket to it. The packet code is apps/vrt_49_2's.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zsdr_web)

include(${ZEPHYR_ZSDR_MODULE_DIR}/lib/app_common/net_fallback.cmake)
set(vrt_dir ${CMAKE_CURRENT_LIST_DIR}/../vrt_49_2/src)
target_sources(app PRIVATE
  src/main.c
  src/app.c
  src/radio.c
  src/verify.c
  src/stream.c
  src/slot.c
  src/usb_disk.c
  src/ctl.c
  src/pack.c
  src/pack_hot.c
  src/macdiag.c
  ${vrt_dir}/vrt_pkt.c
  ${vrt_dir}/vrt_cmd.c)
# the packer's per-sample loops (the image is -Os)
set_source_files_properties(src/pack_hot.c PROPERTIES COMPILE_OPTIONS -O3)
# Functions on 16 byte boundaries. The delivered rate at 40 MS/s requested depended on where the linker put the
# functions: a build that differed only in 8 bytes of code before ring_node gave 25 MB/s, an aligned one 42 to 45
# MB/s (rawsink, 15 s, IPv4, cb1). Without this the rate flips with every change that moves code.
target_compile_options(app PRIVATE -falign-functions=16)
# The receive ring's DMA and the Ethernet MAC stop before every software reset, MCUboot being loaded over their
# groups (lib/app_common/reboot_s31.cmake).
include(${ZEPHYR_ZSDR_MODULE_DIR}/lib/app_common/reboot_s31.cmake)
# the placement rules of place.h apply to this app's sources
target_compile_definitions(app PRIVATE ZSDR_PLACE_SCOPE=zsdr_web)
target_include_directories(app PRIVATE src ${vrt_dir} ${CMAKE_CURRENT_LIST_DIR}/../../include)

# the service's resources (HTTP_RESOURCE_DEFINE) are an iterable section of their own
zephyr_linker_sources(SECTIONS sections-rom.ld)
zephyr_linker_section(NAME http_resource_desc_zsdr_web_service KVMA RAM_REGION GROUP RODATA_REGION)
zephyr_linker_sources(RAM_SECTIONS net_psram_s31.ld)

# the ring sender (src/ring.c): the pure modules and the glue, the WebSocket library's private header for the socket's context
if(CONFIG_ZSDR_WEB_RING)
  target_sources(app PRIVATE src/ring.c src/ring_ncm.c src/ring_tcp.c src/tcpframe.c src/ackparse.c)
  target_include_directories(app PRIVATE ${ZEPHYR_BASE}/subsys/net/lib/websocket)
endif()

# the packer's PIE kernel, assembled by Espressif's assembler (xespv2p2) like apps/vrt_49_2/src/sum_pie.S
if(CONFIG_ZSDR_WEB_PIE)
  find_program(ESP_AS riscv32-esp-elf-as)
  if(NOT ESP_AS)
    message(FATAL_ERROR "CONFIG_ZSDR_WEB_PIE needs riscv32-esp-elf-as (the dev shell has it)")
  endif()
  set(pie_s ${CMAKE_CURRENT_BINARY_DIR}/pack_pie.s)
  set(pie_o ${CMAKE_CURRENT_BINARY_DIR}/pack_pie.o)
  # preprocessed first: the .section line comes from zsdr_place.h (ZSDR_ASM_SECTION)
  add_custom_command(OUTPUT ${pie_o}
    COMMAND ${CMAKE_C_COMPILER} -E -P -x assembler-with-cpp -imacros ${AUTOCONF_H} -DZSDR_PLACE_SCOPE=zsdr_web
            -I${ZEPHYR_BINARY_DIR}/include/generated -I${CMAKE_CURRENT_LIST_DIR}/../../include
            -o ${pie_s} ${CMAKE_CURRENT_LIST_DIR}/src/pack_pie.S
    COMMAND ${ESP_AS} -march=rv32imafc_zicsr_zifencei_xespv2p2 -mabi=ilp32f -o ${pie_o} ${pie_s}
    DEPENDS ${CMAKE_CURRENT_LIST_DIR}/src/pack_pie.S ${ZEPHYR_BINARY_DIR}/include/generated/zsdr_place_rules.h
    VERBATIM)
  target_sources(app PRIVATE ${pie_o})
  set_source_files_properties(${pie_o} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
endif()

# MCUmgr's arm gate (src/netsvc.c, lib/app_common/net/mcumgr.conf appended by sysbuild.cmake)
if(CONFIG_MCUMGR)
  target_sources(app PRIVATE src/netsvc.c)
endif()

# -O2 for the IP stack and the Ethernet drivers only (per-segment TCP cost); the image stays -Os,
# a -O2 image does not fit below the sample ring.
foreach(lib subsys__net__ip drivers__ethernet)
  if(TARGET ${lib})
    target_compile_options(${lib} PRIVATE -O2)
  endif()
endforeach()
# The system timer lock in IRAM (esp_timer_iram.ld): the receive interrupt wakes the sender with k_sem_give(), which
# reprograms the system timer under it. The SoC's linker script does this itself with CONFIG_ESP32_PM_SLP_IRAM_OPT,
# and a second match would not place the file twice, so the snippet is left out then.
if(NOT CONFIG_ESP32_PM_SLP_IRAM_OPT)
  zsdr_place_foreign(ZSDR_IRAM esp_timer_iram.ld BUDGET 192)
endif()
