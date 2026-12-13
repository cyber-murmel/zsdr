# SPDX-License-Identifier: GPL-3.0-or-later

# The CORDIC backend uses the HAL's register layer (static inline functions of cordic_ll.h, no HAL source file);
# its headers are not in the HAL module's include path, and sit in one folder per chip below the component.
set(zdsp_cordic_hal ${ZEPHYR_HAL_ESPRESSIF_MODULE_DIR}/components/esp_hal_cordic)
file(GLOB zdsp_cordic_ll_includes ${zdsp_cordic_hal}/*/include)
list(LENGTH zdsp_cordic_ll_includes zdsp_cordic_ll_count)
if(CONFIG_ZDSP_CAP_CORDIC AND NOT CONFIG_ZDSP_POLAR_FORCE_C AND NOT zdsp_cordic_ll_count EQUAL 1)
  message(FATAL_ERROR "polar: the CORDIC backend needs exactly one chip folder with a register layer below "
                      "${zdsp_cordic_hal}, found: ${zdsp_cordic_ll_includes}")
endif()

zdsp_module(polar
  C polar.c
  BACKEND CORDIC CAP ZDSP_CAP_CORDIC SOURCES polar_cordic.c
    INCLUDES ${zdsp_cordic_hal}/include ${zdsp_cordic_ll_includes}
  DEPENDS atan2)
