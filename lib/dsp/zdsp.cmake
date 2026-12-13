# SPDX-License-Identifier: GPL-3.0-or-later
#
# The DSP library's modules and the choice of their backends (lib/dsp, headers include/zdsp).
#
# A module is a folder <mod>/ with its C model <mod>.c (always built, the bit exact reference), the
# backend files of the chips (<mod>_s3pie.S, later _p4pie.S, _s31pie.S, _cordic.c) and <mod>.cmake that
# declares them with zdsp_module(). zdsp_add() adds modules to a target: the library's own, or an app or
# a unit test that compiles the sources by hand. The backend is the first declared one whose capability
# symbol (Kconfig.caps) is set and whose ZDSP_<MOD>_FORCE_C is not, else the C model: native_sim and
# the hosts have no capability and always get C. A module is added to at most one target per build.
#
# Who claims a module: an explicit zdsp_add() of an app or test wins over the library (lib/dsp is read
# inside find_package(Zephyr), before the app, so it only records the modules Kconfig selects and fills
# the zdsp library at the end of the app's CMakeLists.txt, with the modules nobody claimed). A module
# that two targets ask for by name is an error, one that a target asks for twice is added once.

set(ZDSP_DIR ${CMAKE_CURRENT_LIST_DIR} CACHE INTERNAL "lib/dsp")

# zdsp_module(<mod> C <src..> [OPTIONS <src> <compile option..>].. [BACKEND <NAME> CAP <KCONFIG_CAP> SOURCES <src..> [INCLUDES <dir..>]]... [DEPENDS <mod..>])
# The sources are relative to the calling file. Each OPTIONS group gives one C source its own compile
# options (a file the old code built with other flags than its neighbours, as a bit exact move needs).
# INCLUDES are absolute include directories of the backend's sources (a kernel that includes another
# project's file). A backend NAME that ends in "PIE" of a RISC-V chip needs Espressif's assembler (see zdsp_add).
function(zdsp_module mod)
  set(mode "")
  set(backends "")
  set(c_sources "")
  set(depends "")
  set(name "")
  set(option_sources "")
  set(option_flags "")
  foreach(arg IN LISTS ARGN)
    if(arg STREQUAL "OPTIONS")
      zdsp_record_options(${mod} "${c_sources}" "${option_flags}" option_sources)
      set(option_flags "")
      set(mode OPTIONS_SOURCE)
    elseif(arg STREQUAL "C" OR arg STREQUAL "DEPENDS" OR arg STREQUAL "BACKEND")
      set(mode ${arg})
    elseif(arg STREQUAL "CAP" OR arg STREQUAL "SOURCES" OR arg STREQUAL "INCLUDES")
      set(mode ${arg})
    elseif(mode STREQUAL "C")
      get_filename_component(abs ${arg} ABSOLUTE BASE_DIR ${CMAKE_CURRENT_LIST_DIR})
      list(APPEND c_sources ${abs})
    elseif(mode STREQUAL "OPTIONS_SOURCE")
      get_filename_component(option_source ${arg} ABSOLUTE BASE_DIR ${CMAKE_CURRENT_LIST_DIR})
      list(APPEND option_sources ${option_source})
      set(mode OPTIONS)
    elseif(mode STREQUAL "OPTIONS")
      list(APPEND option_flags ${arg})
    elseif(mode STREQUAL "DEPENDS")
      list(APPEND depends ${arg})
    elseif(mode STREQUAL "BACKEND")
      set(name ${arg})
      list(APPEND backends ${name})
      set_property(GLOBAL PROPERTY ZDSP_${mod}_${name}_SOURCES "")
      set_property(GLOBAL PROPERTY ZDSP_${mod}_${name}_INCLUDES "")
    elseif(mode STREQUAL "CAP")
      set_property(GLOBAL PROPERTY ZDSP_${mod}_${name}_CAP ${arg})
    elseif(mode STREQUAL "SOURCES")
      get_filename_component(abs ${arg} ABSOLUTE BASE_DIR ${CMAKE_CURRENT_LIST_DIR})
      set_property(GLOBAL APPEND PROPERTY ZDSP_${mod}_${name}_SOURCES ${abs})
    elseif(mode STREQUAL "INCLUDES")
      set_property(GLOBAL APPEND PROPERTY ZDSP_${mod}_${name}_INCLUDES ${arg})
    else()
      message(FATAL_ERROR "zdsp_module(${mod}): ${arg} outside C, OPTIONS, BACKEND or DEPENDS")
    endif()
  endforeach()
  zdsp_record_options(${mod} "${c_sources}" "${option_flags}" option_sources)
  set_property(GLOBAL PROPERTY ZDSP_${mod}_C ${c_sources})
  set_property(GLOBAL PROPERTY ZDSP_${mod}_OPTION_SOURCES ${option_sources})
  set_property(GLOBAL PROPERTY ZDSP_${mod}_BACKENDS ${backends})
  set_property(GLOBAL PROPERTY ZDSP_${mod}_DEPENDS ${depends})
endfunction()

# Ends the OPTIONS group of the last source in @p sources_var (the flags of the group so far in
# @p flags), which must be one of the module's C sources.
function(zdsp_record_options mod c_sources flags sources_var)
  list(LENGTH ${sources_var} count)
  if(count EQUAL 0)
    return()
  endif()
  list(GET ${sources_var} -1 source)
  if(NOT source IN_LIST c_sources)
    message(FATAL_ERROR "zdsp_module(${mod}): OPTIONS for ${source}, which is not a C source (list it after C)")
  endif()
  set_property(GLOBAL PROPERTY ZDSP_${mod}_OPTION_FLAGS:${source} ${flags})
endfunction()

# The compile options of the module's OPTIONS groups. Without a @p target they go to the sources of the
# calling directory (an extension of apps/multiapp compiles them there), else to the target's.
function(zdsp_apply_options mod)
  get_property(option_sources GLOBAL PROPERTY ZDSP_${mod}_OPTION_SOURCES)
  foreach(source IN LISTS option_sources)
    get_property(flags GLOBAL PROPERTY ZDSP_${mod}_OPTION_FLAGS:${source})
    if(ARGC GREATER 1)
      set_source_files_properties(${source} TARGET_DIRECTORY ${ARGV1} PROPERTIES COMPILE_OPTIONS "${flags}")
    else()
      set_source_files_properties(${source} PROPERTIES COMPILE_OPTIONS "${flags}")
    endif()
  endforeach()
endfunction()

# The modules DEPENDS names too, each once, dependencies first.
function(zdsp_resolve out)
  set(ordered "")
  foreach(mod IN LISTS ARGN)
    if(NOT mod IN_LIST ordered)
      include(${ZDSP_DIR}/${mod}/${mod}.cmake)
      get_property(deps GLOBAL PROPERTY ZDSP_${mod}_DEPENDS)
      zdsp_resolve(dep_order ${deps})
      foreach(dep IN LISTS dep_order)
        if(NOT dep IN_LIST ordered)
          list(APPEND ordered ${dep})
        endif()
      endforeach()
      list(APPEND ordered ${mod})
    endif()
  endforeach()
  set(${out} ${ordered} PARENT_SCOPE)
endfunction()

# Whether the backend can be built here: RISC-V PIE needs riscv32-esp-elf-as (the Zephyr SDK's
# assembler does not know PIE), as lib/zsdr/zsdr_pfbq.cmake probes it.
function(zdsp_backend_buildable out mod backend cap)
  set(${out} TRUE PARENT_SCOPE)
  if(cap STREQUAL "ZDSP_CAP_PIE_V2P1" OR cap STREQUAL "ZDSP_CAP_PIE_V2P2")
    find_program(ZDSP_ESP_RISCV_AS riscv32-esp-elf-as)
    if(NOT ZDSP_ESP_RISCV_AS)
      set(${out} FALSE PARENT_SCOPE)
    endif()
  endif()
endfunction()

# The RISC-V PIE sources (.S) of a backend as objects: preprocessed by Zephyr's compiler (-imacros
# autoconf.h: the Kconfig values and the placement macros ZSDR_ASM_SECTION of include/zsdr/zsdr_place.h,
# the include directories and compile definitions of the target (ZSDR_PLACE_SCOPE of an app), the
# module's backend define and the backend's include directories; a depfile rebuilds the object when a
# header changes), then assembled by Espressif's assembler, as
# apps/vrt_49_2/sources.cmake does it. No relaxation (the hardware loops' ends are words the assembler
# resolves itself). Both chips' march has xesploop: the P4 and the S31 have the hardware loops
# (esp.lp.setup). The object is named after module, backend and path, so that two backends or modules
# with a file of the same name do not meet.
function(zdsp_assemble_riscv target mod backend cap)
  if(cap STREQUAL "ZDSP_CAP_PIE_V2P1")
    set(arch rv32imafc_zicsr_zifencei_xesploop_xespv2p1)
  else()
    set(arch rv32imafc_zicsr_zifencei_xesploop_xespv2p2)
  endif()
  set(generated ${ZEPHYR_BINARY_DIR}/include/generated)
  set(autoconf ${generated}/zephyr/autoconf.h)
  set(rules ${generated}/zsdr_place_rules.h)
  string(TOUPPER ${mod} MOD)
  get_property(backend_includes GLOBAL PROPERTY ZDSP_${mod}_${backend}_INCLUDES)
  set(target_includes "$<TARGET_PROPERTY:${target},INCLUDE_DIRECTORIES>")
  set(target_defines "$<TARGET_PROPERTY:${target},COMPILE_DEFINITIONS>")
  set(backend_include_flags "")
  foreach(include IN LISTS backend_includes)
    list(APPEND backend_include_flags -I${include})
  endforeach()
  set(extra_deps ${autoconf})
  if(EXISTS ${rules})
    list(APPEND extra_deps ${rules})
  endif()
  foreach(src IN LISTS ARGN)
    file(RELATIVE_PATH relative ${ZDSP_DIR} ${src})
    string(MAKE_C_IDENTIFIER ${relative} path_id)
    set(stem ${CMAKE_CURRENT_BINARY_DIR}/zdsp_${mod}_${backend}_${path_id})
    add_custom_command(OUTPUT ${stem}.o
      COMMAND ${CMAKE_C_COMPILER} -E -P -x assembler-with-cpp -imacros ${autoconf}
              -I${generated} -I${ZDSP_DIR}/../../include
              "$<$<BOOL:${target_includes}>:-I$<JOIN:${target_includes},;-I>>"
              "$<$<BOOL:${target_defines}>:-D$<JOIN:${target_defines},;-D>>"
              -DZDSP_${MOD}_BACKEND_${backend} ${backend_include_flags}
              -MD -MF ${stem}.d -MT ${stem}.o
              -o ${stem}.s ${src}
      COMMAND ${ZDSP_ESP_RISCV_AS} -march=${arch} -mabi=ilp32f -mno-relax ${stem}.s -o ${stem}.o
      DEPENDS ${src} ${extra_deps}
      DEPFILE ${stem}.d
      COMMAND_EXPAND_LISTS VERBATIM
      COMMENT "Assembling ${relative} (PIE)")
    # The rule belongs to the directory that runs this, which has no target that uses the object when the
    # target is the library (filled at the end of the app's CMakeLists.txt): a target of its own carries it.
    add_custom_target(zdsp_${mod}_${backend}_${path_id} DEPENDS ${stem}.o)
    add_dependencies(${target} zdsp_${mod}_${backend}_${path_id})
    target_sources(${target} PRIVATE ${stem}.o)
    # the target may be in another directory than the one that runs this (the library, filled at the end of the app's)
    set_source_files_properties(${stem}.o TARGET_DIRECTORY ${target} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
  endforeach()
endfunction()

# The first declared backend that the build selects, else C (backend NAME in ${out}). A REQUIRE entry
# <mod>:<NAME> of the caller makes a different outcome an error.
function(zdsp_pick out mod)
  string(TOUPPER ${mod} MOD)
  set(picked C)
  get_property(backends GLOBAL PROPERTY ZDSP_${mod}_BACKENDS)
  if(NOT CONFIG_ZDSP_${MOD}_FORCE_C)
    foreach(backend IN LISTS backends)
      get_property(cap GLOBAL PROPERTY ZDSP_${mod}_${backend}_CAP)
      if(CONFIG_${cap})
        zdsp_backend_buildable(ok ${mod} ${backend} ${cap})
        if(ok)
          set(picked ${backend})
          break()
        endif()
        if("${mod}:${backend}" IN_LIST ZDSP_REQUIRE)
          message(FATAL_ERROR "zdsp ${mod}: backend ${backend} required, but riscv32-esp-elf-as is not on the PATH")
        endif()
        message(WARNING "zdsp ${mod}: riscv32-esp-elf-as not found, the C model runs in place of ${backend}")
      endif()
    endforeach()
  endif()
  foreach(required IN LISTS ZDSP_REQUIRE)
    if(required MATCHES "^${mod}:(.*)$" AND NOT CMAKE_MATCH_1 STREQUAL picked)
      if(CONFIG_ZDSP_${MOD}_FORCE_C)
        message(WARNING "zdsp ${mod}: backend ${CMAKE_MATCH_1} required, but CONFIG_ZDSP_${MOD}_FORCE_C builds the C model")
        continue()
      endif()
      message(FATAL_ERROR "zdsp ${mod}: backend ${CMAKE_MATCH_1} required, the build picks ${picked}")
    endif()
  endforeach()
  set(${out} ${picked} PARENT_SCOPE)
endfunction()

# The sources of one module into the target, with the backend the build picks.
function(zdsp_attach target mod)
  string(TOUPPER ${mod} MOD)
  zdsp_pick(backend ${mod})
  get_property(c_sources GLOBAL PROPERTY ZDSP_${mod}_C)
  set(sources ${c_sources})
  if(NOT backend STREQUAL "C")
    get_property(cap GLOBAL PROPERTY ZDSP_${mod}_${backend}_CAP)
    get_property(backend_sources GLOBAL PROPERTY ZDSP_${mod}_${backend}_SOURCES)
    if(cap MATCHES "^ZDSP_CAP_PIE_V2P[12]$")
      # the .S files go through Espressif's assembler, the C files of the backend through Zephyr's compiler
      set(riscv_asm ${backend_sources})
      list(FILTER riscv_asm INCLUDE REGEX "\\.S$")
      list(FILTER backend_sources EXCLUDE REGEX "\\.S$")
      zdsp_assemble_riscv(${target} ${mod} ${backend} ${cap} ${riscv_asm})
    endif()
    list(APPEND sources ${backend_sources})
  endif()
  target_sources(${target} PRIVATE ${sources})
  if(NOT backend STREQUAL "C")
    get_property(includes GLOBAL PROPERTY ZDSP_${mod}_${backend}_INCLUDES)
    if(includes)
      set_source_files_properties(${backend_sources} TARGET_DIRECTORY ${target} PROPERTIES
        INCLUDE_DIRECTORIES "${includes}")
    endif()
  endif()
  set_source_files_properties(${c_sources} TARGET_DIRECTORY ${target} PROPERTIES
    COMPILE_DEFINITIONS ZDSP_${MOD}_BACKEND_${backend})
  zdsp_apply_options(${mod} ${target})
  message(STATUS "zdsp ${mod}: ${backend} (${target})")
endfunction()

# The sources of the modules named (and their DEPENDS) as a list in @p out, for a build that compiles the
# library's sources by hand into another module: the extensions of apps/multiapp (CONFIG_ZSDR_AS_EXTENSION,
# where lib/dsp builds nothing). Their compile options and the backend define are set for the sources of the
# calling directory. The C models, or with BACKENDS the backends the build picks (zdsp_add's rule), of the
# S3 vector unit's only (ZDSP_CAP_PIE_S3): another chip's backend needs Espressif's assembler, which an extension does not get.
function(zdsp_extension_sources out)
  cmake_parse_arguments(ARG "BACKENDS" "" "" ${ARGN})
  zdsp_resolve(order ${ARG_UNPARSED_ARGUMENTS})
  set(sources "")
  foreach(mod IN LISTS order)
    string(TOUPPER ${mod} MOD)
    set(backend C)
    if(ARG_BACKENDS)
      zdsp_pick(backend ${mod})
    endif()
    get_property(c_sources GLOBAL PROPERTY ZDSP_${mod}_C)
    set_source_files_properties(${c_sources} PROPERTIES COMPILE_DEFINITIONS ZDSP_${MOD}_BACKEND_${backend})
    zdsp_apply_options(${mod})
    list(APPEND sources ${c_sources})
    if(NOT backend STREQUAL "C")
      get_property(cap GLOBAL PROPERTY ZDSP_${mod}_${backend}_CAP)
      if(NOT cap STREQUAL "ZDSP_CAP_PIE_S3")
        message(FATAL_ERROR "zdsp ${mod}: backend ${backend} cannot be built into an extension")
      endif()
      get_property(backend_sources GLOBAL PROPERTY ZDSP_${mod}_${backend}_SOURCES)
      get_property(includes GLOBAL PROPERTY ZDSP_${mod}_${backend}_INCLUDES)
      if(includes)
        set_source_files_properties(${backend_sources} PROPERTIES INCLUDE_DIRECTORIES "${includes}")
      endif()
      list(APPEND sources ${backend_sources})
    endif()
  endforeach()
  set(${out} ${sources} PARENT_SCOPE)
endfunction()

# zdsp_add(<target> MODULES <mod..> [REQUIRE <mod>:<BACKEND>..])
# The modules named, and the ones they DEPEND on that no target has yet. REQUIRE is checked for every
# module named, also when it was added before.
function(zdsp_add target)
  cmake_parse_arguments(ARG "" "" "MODULES;REQUIRE" ${ARGN})
  set(ZDSP_REQUIRE ${ARG_REQUIRE})
  zdsp_resolve(order ${ARG_MODULES})
  foreach(mod IN LISTS order)
    get_property(owner GLOBAL PROPERTY ZDSP_ADDED_${mod})
    if(NOT owner)
      set_property(GLOBAL PROPERTY ZDSP_ADDED_${mod} ${target})
      zdsp_attach(${target} ${mod})
    elseif(mod IN_LIST ARG_MODULES)
      if(NOT owner STREQUAL target)
        message(FATAL_ERROR "zdsp ${mod}: already added to ${owner}, cannot be added to ${target} too")
      endif()
      zdsp_pick(ignored ${mod})
    endif()
  endforeach()
endfunction()

# lib/dsp: the modules Kconfig selects (core always), for the library at the end of the app's CMakeLists.txt.
function(zdsp_select_for_library)
  set_property(GLOBAL PROPERTY ZDSP_LIBRARY_MODULES ${ARGN})
  cmake_language(DEFER DIRECTORY ${CMAKE_SOURCE_DIR} CALL zdsp_fill_library)
endfunction()

# What no explicit zdsp_add() took goes into the zdsp library; the library may stay empty (an archive
# without objects, so its language is set).
function(zdsp_fill_library)
  get_property(wanted GLOBAL PROPERTY ZDSP_LIBRARY_MODULES)
  set_target_properties(zdsp PROPERTIES LINKER_LANGUAGE C)
  set(ZDSP_REQUIRE "")
  zdsp_resolve(order ${wanted})
  foreach(mod IN LISTS order)
    get_property(owner GLOBAL PROPERTY ZDSP_ADDED_${mod})
    if(NOT owner)
      set_property(GLOBAL PROPERTY ZDSP_ADDED_${mod} zdsp)
      zdsp_attach(zdsp ${mod})
    endif()
  endforeach()
endfunction()
