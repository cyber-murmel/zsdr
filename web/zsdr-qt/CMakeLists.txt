# SPDX-License-Identifier: GPL-3.0-or-later
#
# zsdr-qt: the Qt Quick front end of zsdr-web for WebAssembly. Built through web/zsdr-qt/Makefile (qt-cmake of
# nix-shell web/zsdr-qt/shell.nix). The workers and the wasm core are the ones of web/zsdr-core, bridged in by
# www/loader.js.
cmake_minimum_required(VERSION 3.21)
project(zsdr_qt LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 REQUIRED COMPONENTS Quick QuickControls2 ShaderTools)
qt_standard_project_setup(REQUIRES 6.8)

# Size first: the page is served by a board, so the wasm is built for size and linked with LTO.
set(ZSDR_QT_SIZE_FLAGS -Oz -flto)

qt_add_executable(zsdr_qt src/main.cpp)
qt_add_qml_module(zsdr_qt
    URI ZsdrQt
    VERSION 1.0
    QML_FILES qml/Main.qml qml/DockArea.qml qml/DockPanel.qml qml/RadioPanel.qml qml/ViewPanel.qml
        qml/RowField.qml qml/RowButton.qml qml/StatusBar.qml qml/BandMarks.qml qml/AxisLabels.qml
        qml/ViewInteraction.qml
    SOURCES src/bridge.cpp src/bridge.h src/colormaps.cpp src/colormaps.h src/ring_texture.cpp src/ring_texture.h
        src/waterfall_item.cpp src/waterfall_item.h src/spectrum_item.cpp src/spectrum_item.h
        src/board_control.cpp src/board_control.h src/controls_model.cpp src/controls_model.h
        src/hash_state.cpp src/hash_state.h src/frequency_axis.cpp src/frequency_axis.h
        src/view_span.cpp src/view_span.h src/trace_columns.cpp src/trace_columns.h
        src/number_step.cpp src/number_step.h src/dock_layout.cpp src/dock_layout.h
        src/band_overlay.cpp src/band_overlay.h src/load_meter.cpp src/load_meter.h
        src/status_fields.cpp src/status_fields.h src/perf_warning.cpp src/perf_warning.h src/display_rate.h
)
qt_add_shaders(zsdr_qt "zsdr_shaders"
    PREFIX "/zsdr"
    GLSL "300 es"
    BATCHABLE NOHLSL NOMSL
    FILES shaders/waterfall.vert shaders/waterfall.frag
)
target_include_directories(zsdr_qt PRIVATE src)
target_compile_options(zsdr_qt PRIVATE ${ZSDR_QT_SIZE_FLAGS})
target_link_options(zsdr_qt PRIVATE ${ZSDR_QT_SIZE_FLAGS} -lembind)
target_link_libraries(zsdr_qt PRIVATE Qt6::Quick Qt6::QuickControls2 Qt6::GuiPrivate)

# The waterfall history lives in the GPU textures (WebGL memory, not this heap): 2048 rows * 8192 bins * 4 B = 64 MiB
# each for max and mean, 128 MiB at 8192 bins. The heap holds Qt, the Bridge row buffers and the 256 row pending
# queues (8 MiB for max and mean at 8192 bins); it still grows when needed.
set_target_properties(zsdr_qt PROPERTIES QT_WASM_INITIAL_MEMORY "128MB")
