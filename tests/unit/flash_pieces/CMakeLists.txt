# SPDX-License-Identifier: GPL-3.0-or-later
#
# Unit test of the flash reads in pieces (apps/multiapp/src/flash_pieces.c, no hardware: a fake HAL read
# stands in, stub/esp_flash.h for the HAL's header) on native_sim: where a read is cut, and what an error does.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(flash_pieces_unit)

target_sources(app PRIVATE src/main.c ${CMAKE_CURRENT_LIST_DIR}/../../../apps/multiapp/src/flash_pieces.c)
target_include_directories(app PRIVATE stub)
target_compile_definitions(app PRIVATE CONFIG_MULTIAPP_FLASH_PIECE_BYTES=256 CONFIG_MULTIAPP_FLASH_PIECE_GAP_US=10)
