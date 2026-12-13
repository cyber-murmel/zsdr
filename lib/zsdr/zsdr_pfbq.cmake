# SPDX-License-Identifier: GPL-3.0-or-later
#
# The fixed-point channelizer and detector (zsdr_pfbq.h) for an app, with the prototype design
# (zsdr_pfb.cmake). On the ESP32-P4 its kernels are PIE SIMD in zsdr_pfbq_pie.S, which only
# Espressif's assembler takes (the Zephyr SDK's knows no PIE): with riscv32-esp-elf-as on the
# PATH (default.nix's dev shell has it) they are assembled and linked, else the C kernels run.

include(${CMAKE_CURRENT_LIST_DIR}/zsdr_pfb.cmake)
target_sources(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src/zsdr_pfbq.c)
set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/src/zsdr_pfbq.c PROPERTIES
  COMPILE_OPTIONS "-O2")

# The PIE kernels run between zdsp_vec_begin() and zdsp_vec_end() (zsdr_pfbq.c), so they need the P4
# backend of the zdsp core, which this adds to the app whether or not CONFIG_ZDSP is set. With the
# core forced to C, begin enables no vector unit and the PIE kernels would fault: the C kernels run.
# zdsp.h includes the placement rules (zsdr_place.h) on every Espressif SoC, with or without the PIE
# kernels: an app that has none yet gets them here.
if(CONFIG_SOC_FAMILY_ESPRESSIF_ESP32)
  include(${CMAKE_CURRENT_LIST_DIR}/place.cmake)
endif()
if(CONFIG_ZDSP_CAP_PIE_V2P1 AND NOT CONFIG_ZDSP_CORE_FORCE_C)
  find_program(ZSDR_ESP_RISCV_AS riscv32-esp-elf-as)
  if(ZSDR_ESP_RISCV_AS)
    set(pie_src ${CMAKE_CURRENT_LIST_DIR}/src/zsdr_pfbq_pie.S)
    set(pie_obj ${CMAKE_CURRENT_BINARY_DIR}/zsdr_pfbq_pie.o)
    # No relaxation: the hardware loops' ends are words the assembler resolves itself.
    add_custom_command(OUTPUT ${pie_obj}
      COMMAND ${ZSDR_ESP_RISCV_AS} -march=rv32imafc_zicsr_zifencei_xespv2p1 -mabi=ilp32f
              -mno-relax ${pie_src} -o ${pie_obj}
      DEPENDS ${pie_src}
      COMMENT "Assembling zsdr_pfbq_pie.S (PIE)")
    zdsp_add(app MODULES core REQUIRE core:P4PIE)
    target_sources(app PRIVATE ${pie_obj})
    set_source_files_properties(${pie_obj} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/src/zsdr_pfbq.c PROPERTIES
      COMPILE_DEFINITIONS ZSDR_PFBQ_PIE)
  else()
    message(WARNING "zsdr_pfbq: riscv32-esp-elf-as not found: the C reference kernels run "
      "on the P4, some 40 times slower than PIE (use default.nix's dev shell)")
  endif()
endif()
