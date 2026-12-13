# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of the FLRC, GFSK and BLE modes of drivers/lora/sx128x on native_sim: the driver runs
# against an SPI emulator (Zephyr's spi-emul) and a GPIO emulator that log every command it gets.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(sx128x_modes_unit)

target_sources(app PRIVATE src/main.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../include)
