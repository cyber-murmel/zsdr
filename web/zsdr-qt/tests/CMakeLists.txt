# SPDX-License-Identifier: GPL-3.0-or-later
#
# Native QtTest unit tests of the logic classes of zsdr-qt, built with the host Qt (not the WebAssembly one) and run by
# ctest; tests/host/test_zsdr_qt_unit.py does both. The classes must not need emscripten.
cmake_minimum_required(VERSION 3.21)
project(zsdr_qt_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Qml Test)
enable_testing()

set(SRC ${CMAKE_CURRENT_SOURCE_DIR}/../src)
foreach(name board_control controls_model hash_state frequency_axis view_span band_overlay load_meter
        status_fields perf_warning display_rate probe_gate trace_columns number_step dock_layout)
    add_executable(tst_${name} tst_${name}.cpp ${SRC}/board_control.cpp ${SRC}/controls_model.cpp
        ${SRC}/hash_state.cpp ${SRC}/colormaps.cpp ${SRC}/frequency_axis.cpp ${SRC}/view_span.cpp
        ${SRC}/band_overlay.cpp ${SRC}/load_meter.cpp ${SRC}/status_fields.cpp ${SRC}/perf_warning.cpp
        ${SRC}/trace_columns.cpp ${SRC}/number_step.cpp ${SRC}/dock_layout.cpp)
    target_include_directories(tst_${name} PRIVATE ${SRC})
    target_link_libraries(tst_${name} PRIVATE Qt6::Core Qt6::Qml Qt6::Test)
    add_test(NAME ${name} COMMAND tst_${name})
endforeach()
