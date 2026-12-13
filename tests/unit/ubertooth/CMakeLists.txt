# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit tests of the portable core of apps/ubertooth on native_sim, three ztest suites in one image
# (the suites share the sources, one build and link serves all three):
#   core.c, sring.c  suite ubertooth_core: the vendor request dispatcher, the Bluetooth clock, the
#                    USB packet queue, the register file and the sample ring's bookkeeping
#                    (ubt_sring.h)
#   le.c             suite ubertooth_le: the BLE packet finder, the promiscuous mode helpers and the
#                    connection follower (ubt_le.c, le_conn.c) against the independent reference in
#                    apps/ubertooth/tools/le_ref.py
#   tx.c             suite ubertooth_tx: the GFSK modulator (lib/gfsk/gfsk_mod.c) checked with an
#                    independent receiver and an ideal model, and the packet builders (ubt_tx.c)
#                    checked against the vendored upstream whitening/CRC and a bit-serial reference
# ubt_attr.h and gfsk_attr.h take their __ZEPHYR__ branch (IRAM placement from hal_espressif)
# inside any Zephyr app, so it is undefined for the sources of the le and tx suites. The core
# sources keep it, as the app has it.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(ubertooth_unit)

set(UBT_SRC ${CMAKE_CURRENT_LIST_DIR}/../../../apps/ubertooth/src)
set(BLE_LIB ${CMAKE_CURRENT_LIST_DIR}/../../../lib/bluetooth_le)
set(UBT_CORE_SRC
  ${UBT_SRC}/ubt_clock.c
  ${UBT_SRC}/ubt_ctrl.c
  ${UBT_SRC}/ubt_dev.c
  ${UBT_SRC}/ubt_queue.c
  ${UBT_SRC}/ubt_regs.c)
set(UBT_PORTABLE_SRC ${UBT_SRC}/ubt_le.c ${UBT_SRC}/le_conn.c ${BLE_LIB}/bluetooth_le.c
  ${CMAKE_CURRENT_LIST_DIR}/../../../lib/gfsk/gfsk_mod.c ${UBT_SRC}/ubt_tx.c)

target_sources(app PRIVATE src/core.c src/sring.c src/le.c src/tx.c
  ${UBT_CORE_SRC} ${UBT_PORTABLE_SRC})
target_include_directories(app PRIVATE ${UBT_SRC} ${BLE_LIB} src
  ${CMAKE_CURRENT_LIST_DIR}/../../../include ${CMAKE_CURRENT_LIST_DIR}/../../common/include)
set_source_files_properties(${UBT_PORTABLE_SRC} PROPERTIES COMPILE_OPTIONS "-U__ZEPHYR__")
