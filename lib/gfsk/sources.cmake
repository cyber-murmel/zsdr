# SPDX-License-Identifier: GPL-3.0-or-later
#
# The software GFSK modem's sources (demodulator with its S3 kernels, modulator), for the
# applications that compile it into their own target: the objects then stay in the app's libapp.a
# under the same names and in its ZSDR_PLACE_SCOPE, which its place.h and hot text list refer to.
# GFSK_SOURCES are the C sources and the S3 kernels' assembly (the order the Ubertooth app always
# had), GFSK_REF_SOURCES the frozen reference demodulator, which is optional.

set(GFSK_SOURCES
  ${CMAKE_CURRENT_LIST_DIR}/gfsk_demod.c
  ${CMAKE_CURRENT_LIST_DIR}/gfsk_mod.c
)
set(GFSK_ASM
  ${CMAKE_CURRENT_LIST_DIR}/gfsk_pie.S
  ${CMAKE_CURRENT_LIST_DIR}/gfsk_slice.S
  ${CMAKE_CURRENT_LIST_DIR}/gfsk_groups.S
)
set(GFSK_REF_SOURCES ${CMAKE_CURRENT_LIST_DIR}/gfsk_ref.c)

# Per-sample loops of the DSP. The modulator's replay copy must stay a loop of word stores too, and
# the demodulator's copy loops must stay loops: memcpy() here is the ROM's, a byte at a time.
set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/gfsk_mod.c
  PROPERTIES COMPILE_OPTIONS "-O3;-fno-tree-loop-distribute-patterns")
set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/gfsk_demod.c
  PROPERTIES COMPILE_OPTIONS "-O3;-fno-tree-loop-distribute-patterns")

# The generalised modem (any bit rate, modulation index and pulse shape), which the FLRC, SX1280
# GFSK and BLE framers use and the Ubertooth app does not: GFSK_RATE_SOURCES are the receive side
# (rate front end to 4 samples per symbol, or the 2 samples per symbol receiver gfsk_d2.c, sync word
# search), GFSK_MODX_SOURCES the modulator.
set(GFSK_RATE_SOURCES
  ${CMAKE_CURRENT_LIST_DIR}/gfsk_rate.c
  ${CMAKE_CURRENT_LIST_DIR}/gfsk_d2.c
  ${CMAKE_CURRENT_LIST_DIR}/gfsk_sync.c
)
set(GFSK_MODX_SOURCES ${CMAKE_CURRENT_LIST_DIR}/gfsk_modx.c)
