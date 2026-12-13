# SPDX-License-Identifier: GPL-3.0-or-later
#
# The generic int16 DSP's sources, for its own build and for apps that compile a library in that
# uses it (lib/lora's sources.cmake includes this). The inline helpers are in include/zsdr/sdrdsp.h;
# the portable C part has no object code. SDRDSP_PIE_SOURCES are the S3 vector kernels' C side (the
# bit exact models, begin/end) and need SDRDSP_PIE_KERN; the kernels' assembly is sdrdsp_pie.S.
# Extensions (CONFIG_ZSDR_AS_EXTENSION) do not use the kernels.

set(SDRDSP_SOURCES "")
set(SDRDSP_PIE_SOURCES
  ${CMAKE_CURRENT_LIST_DIR}/sdrdsp_pie_model.c
  ${CMAKE_CURRENT_LIST_DIR}/sdrdsp_pie_run.c
)
set(SDRDSP_PIE_ASM ${CMAKE_CURRENT_LIST_DIR}/sdrdsp_pie.S)
# The burst gate, the span classifier and the servo (sdrdsp_gate.h, sdrdsp_class.h): plain C, built
# with CONFIG_ZSDR_SDRDSP_GATE.
set(SDRDSP_GATE_SOURCES
  ${CMAKE_CURRENT_LIST_DIR}/sdrdsp_gate.c
  ${CMAKE_CURRENT_LIST_DIR}/sdrdsp_class.c
  ${CMAKE_CURRENT_LIST_DIR}/sdrdsp_servo.c
)
