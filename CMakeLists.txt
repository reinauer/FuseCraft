cmake_minimum_required(VERSION 3.16)

project(fusecraft
    VERSION 3.0.0
    DESCRIPTION "Native CUPL compiler, simulator and ATF150x fitters"
    LANGUAGES C
)

include(GNUInstallDirs)

# Default to Release for single-config generators when unspecified
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Build type (Debug, Release, RelWithDebInfo, MinSizeRel)" FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS "Debug" "Release" "RelWithDebInfo" "MinSizeRel")
endif()

if(EMSCRIPTEN)
    set(_fusecraft_gui_default OFF)
else()
    set(_fusecraft_gui_default ON)
endif()
option(FUSECRAFT_BUILD_GUI "Build Qt6 GUI applications" ${_fusecraft_gui_default})
option(FUSECRAFT_APP_STORE "Build the native apps for the macOS App Sandbox" OFF)
if(FUSECRAFT_APP_STORE AND (NOT APPLE OR NOT FUSECRAFT_BUILD_GUI))
    message(FATAL_ERROR "FUSECRAFT_APP_STORE requires the macOS GUI build")
endif()
if(FUSECRAFT_APP_STORE)
    enable_language(OBJC)
endif()
option(FUSECRAFT_BUILD_WEB "Build the FuseCraft Web browser workspace" OFF)
if(EMSCRIPTEN AND (FUSECRAFT_BUILD_GUI OR FUSECRAFT_BUILD_WEB))
    message(FATAL_ERROR "The WebAssembly tools do not use the native Qt applications or service")
endif()
option(FUSECRAFT_USE_QTHELP "Show the GUI help with Qt Help (QtHelp module and qhelpgenerator) when both are found; otherwise a plain page viewer is used" ON)
option(FUSECRAFT_REQUIRE_EXPORT_TOOLS "Require HDL and galette acceptance tests" OFF)
option(FUSECRAFT_REQUIRE_TEST_DATA "Require reference device data for comparison tests" OFF)
option(FUSECRAFT_BUILD_FUZZERS "Build the fuse-map readers as libFuzzer targets (Clang)" OFF)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

if(MSVC)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS)
    add_compile_options(/utf-8)
endif()

# __FILE__ expands to the absolute path CMake compiles a file by.  No
# program prints it (espresso's fail() prints a fixed file name), and in
# builds without debug information GCC and Clang also record the source and
# build trees as "." so that no program holds the build machine's paths
# (tests/package_contents.py).  Set before any target is created, so that
# every target, OpenMACHXL's included, gets it.
if(NOT MSVC)
    include(CheckCCompilerFlag)
    check_c_compiler_flag("-ffile-prefix-map=${CMAKE_SOURCE_DIR}=." FUSECRAFT_HAVE_FILE_PREFIX_MAP)
    if(FUSECRAFT_HAVE_FILE_PREFIX_MAP)
        add_compile_options(
            "$<$<OR:$<CONFIG:Release>,$<CONFIG:MinSizeRel>>:-ffile-prefix-map=${CMAKE_SOURCE_DIR}=.>"
            "$<$<OR:$<CONFIG:Release>,$<CONFIG:MinSizeRel>>:-ffile-prefix-map=${CMAKE_BINARY_DIR}=.>")
    endif()
endif()

if(UNIX AND NOT APPLE)
    add_compile_definitions(_DEFAULT_SOURCE)
endif()

# Shared headers (cupl_phases.h, banner.h) for every CLI tool
include_directories("${CMAKE_CURRENT_SOURCE_DIR}/include")
# Version shown in every banner and file header (include/banner.h)
set(FUSECRAFT_VERSION "${PROJECT_VERSION}")
add_compile_definitions(FUSECRAFT_VERSION="${FUSECRAFT_VERSION}")
# Installed data directory (device libraries); searched for the default
# library and named in the "no library" message (src/shared/locate.c)
if(EMSCRIPTEN)
    add_compile_definitions(FUSECRAFT_DATADIR="/library")
else()
    add_compile_definitions(FUSECRAFT_DATADIR="${CMAKE_INSTALL_FULL_DATADIR}/fusecraft")
    # Where LinCUPL 2.x installed it; searched after the new directory
    add_compile_definitions(FUSECRAFT_LEGACY_DATADIR="${CMAKE_INSTALL_FULL_DATADIR}/lincupl")
endif()

# Place all CLI and GUI executables together in ${CMAKE_BINARY_DIR}/bin
# so GUI tools immediately discover sibling CLI binaries and ../share/fusecraft.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
foreach(_cfg IN ITEMS DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${_cfg} "${CMAKE_BINARY_DIR}/bin")
endforeach()

# ------------------------------------------------------------------------------
# CLI Phase Library & Tools
# ------------------------------------------------------------------------------
# Compiler phases in pipeline order (cuplk drives cuplx..cuplc), then the
# simulator (csimk drives csima or vsima, which share the sim_* sources).
set(FUSECRAFT_PHASE_SOURCES
    src/cupl/driver.c
    src/cupl/rtl_input.c
    src/cupl/abel_input.c
    src/cupl/abel_lex.c
    src/cupl/abel_logic.c
    src/cupl/abel_parse.c
    src/cupl/abel_emit.c
    src/cupl/rtl_edif.c
    src/cupl/palasm.c
    src/cupl/galasm.c
    src/cupl/preprocess.c
    src/cupl/parse.c
    src/cupl/parse_tokens.c
    src/cupl/parse_symtab.c
    src/cupl/parse_lex.c
    src/cupl/parse_grammar.c
    src/cupl/parse_actions.c
    src/cupl/parse_lower.c
    src/cupl/parse_sequence.c
    src/cupl/parse_output.c
    src/cupl/expand.c
    src/cupl/expand_input.c
    src/cupl/expand_device.c
    src/cupl/expand_tree.c
    src/cupl/expand_frame.c
    src/cupl/minimize.c
    src/cupl/minimize_io.c
    src/cupl/minimize_cube.c
    src/cupl/minimize_cover.c
    src/cupl/minimize_levels.c
    src/cupl/minimize_espresso.c
    src/cupl/fusemap.c
    src/cupl/abs.c
    src/cupl/atv5000.c
    src/shared/atv5000.c
    src/cupl/prom.c
    src/cupl/doc.c
    src/cupl/jedec.c
    src/cupl/netlist.c
    src/cupl/abel_output.c
    src/cupl/pla.c
    src/sim/driver.c
    src/sim/sim.c
    src/sim/load.c
    src/sim/jedload.c
    src/sim/classic.c
    src/sim/flash370.c
    src/sim/ultra37k.c
    src/sim/isplsi.c
    src/sim/isplsi2000.c
    src/sim/xc7300.c
    src/sim/max5000.c
    src/sim/max5lab.c
    src/sim/max9000.c
    src/sim/max7000.c
    src/sim/coolrunner2.c
    src/sim/matrix.c
    src/sim/jed150x.c
    src/sim/jed95.c
    src/sim/jed4k.c
    src/sim/truth.c
    src/sim/seq.c
    src/sim/seqlegacy.c
    src/sim/equations.c
    src/sim/export/boolean.c
    src/sim/export/devices.c
    src/sim/export/graph.c
    src/sim/export/loops.c
    src/sim/export/max7opts.c
    src/sim/export/vectors.c
    src/sim/export/options.c
    src/sim/export/project.c
    src/sim/export/sequence.c
    src/sim/export/hdl.c
    src/sim/export/palasm.c
    src/sim/export/abel.c
    src/sim/pld/convert.c
    src/sim/pld/model.c
    src/sim/pld/cupl.c
    src/sim/pld/design.c
    src/sim/pld/gal.c
    src/sim/pld/galette.c
    src/sim/pld/mapl.c
    src/sim/pld/opal.c
    src/sim/pld/output.c
    src/sim/pld/pal.c
    src/sim/pld/v10.c
    src/sim/parse.c
    src/sim/core.c
    src/sim/bind.c
    src/sim/eval.c
    src/sim/out.c
    src/sim/jedec.c
)

# Berkeley Espresso 2.5.1 for minimize level 4 (-m4) and xc95fit, see
# third_party/espresso/README.fusecraft.md.  fusecraft_embed.c includes the
# unchanged upstream sources as one translation unit; it is third-party code
# and is not built with the warning flags of src/.
set(FUSECRAFT_ESPRESSO_SOURCES
    third_party/espresso/fusecraft_embed.c
)
add_library(fusecraft_espresso STATIC ${FUSECRAFT_ESPRESSO_SOURCES})

add_library(cupl_phases STATIC ${FUSECRAFT_PHASE_SOURCES})
set(FLASH370_DIR "${CMAKE_CURRENT_SOURCE_DIR}/devices/readback/flash370")
set(FLASH370_HEADER "${CMAKE_CURRENT_BINARY_DIR}/flash370_data.h")
add_custom_command(OUTPUT "${FLASH370_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/flash370.py"
        "${FLASH370_DIR}" "${FLASH370_HEADER}"
    DEPENDS tools/flash370.py "${FLASH370_DIR}/c371.map" "${FLASH370_DIR}/c372.map"
        "${FLASH370_DIR}/c373.map" "${FLASH370_DIR}/c374.map" "${FLASH370_DIR}/c375.map"
        "${FLASH370_DIR}/c374.pga" "${FLASH370_DIR}/c375.pga"
    VERBATIM)
set(ULTRA37K_DIR "${CMAKE_CURRENT_SOURCE_DIR}/devices/readback/ultra37k")
set(ULTRA37K_HEADER "${CMAKE_CURRENT_BINARY_DIR}/ultra37k_data.h")
add_custom_command(OUTPUT "${ULTRA37K_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/ultra37k.py"
        "${ULTRA37K_DIR}" "${ULTRA37K_HEADER}"
    DEPENDS tools/ultra37k.py "${ULTRA37K_DIR}/c37032.map" "${ULTRA37K_DIR}/c37064.map"
        "${ULTRA37K_DIR}/c37128.map" "${ULTRA37K_DIR}/c37192.map" "${ULTRA37K_DIR}/c37256.map"
        "${ULTRA37K_DIR}/c37384.map" "${ULTRA37K_DIR}/c37512.map" "${ULTRA37K_DIR}/packages.txt"
    VERBATIM)
set(ISPLSI2000_DIR "${CMAKE_CURRENT_SOURCE_DIR}/devices/readback/isplsi2000")
set(ISPLSI2000_HEADER "${CMAKE_CURRENT_BINARY_DIR}/isplsi2000_data.h")
set(ISPLSI2000_MAPS)
foreach(die 2032 2032e 2064 2064e 2064v44 2096 2096e 2128 2128e 2128v100 2128v84 2192v)
    list(APPEND ISPLSI2000_MAPS "${ISPLSI2000_DIR}/${die}.map")
endforeach()
add_custom_command(OUTPUT "${ISPLSI2000_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/isplsi2000.py"
        "${ISPLSI2000_DIR}" "${ISPLSI2000_HEADER}"
    DEPENDS tools/isplsi2000.py ${ISPLSI2000_MAPS} "${ISPLSI2000_DIR}/packages.txt"
    VERBATIM)
set(CR2_DATABASE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/prjcombine/coolrunner2.txt")
set(CR2_HEADER "${CMAKE_CURRENT_BINARY_DIR}/coolrunner2_data.h")
add_custom_command(OUTPUT "${CR2_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/coolrunner2.py"
        "${CR2_DATABASE}" "${CR2_HEADER}"
    DEPENDS tools/coolrunner2.py "${CR2_DATABASE}"
    VERBATIM)
# validate.py, the check that jedsim --project writes into every project.
set(SIM_VALIDATE_SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/generated/validate_script.c")
add_custom_command(OUTPUT "${SIM_VALIDATE_SCRIPT}"
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_text.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/sim/export/validate.py" "${SIM_VALIDATE_SCRIPT}"
        sim_validate_script
    DEPENDS tools/embed_text.py src/sim/export/validate.py
    VERBATIM)
target_sources(cupl_phases PRIVATE "${FLASH370_HEADER}" "${ULTRA37K_HEADER}" "${ISPLSI2000_HEADER}" "${CR2_HEADER}" "${SIM_VALIDATE_SCRIPT}")
target_include_directories(cupl_phases PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(CMAKE_LIBRARY_ARCHITECTURE)
    set_property(SOURCE src/cupl/rtl_input.c APPEND PROPERTY COMPILE_DEFINITIONS
        "FUSECRAFT_LIBRARY_ARCHITECTURE=\"${CMAKE_LIBRARY_ARCHITECTURE}\"")
endif()

target_include_directories(cupl_phases PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    set_source_files_properties(${FUSECRAFT_PHASE_SOURCES} PROPERTIES
        COMPILE_OPTIONS "-Wall;-Wextra;-Wno-unused-parameter;-fno-strict-aliasing"
    )
    # -fwrapv: the set macros of Espresso shift a signed 1 into the sign bit
    set_source_files_properties(${FUSECRAFT_ESPRESSO_SOURCES} PROPERTIES
        COMPILE_OPTIONS "-fno-strict-aliasing;-fwrapv"
    )
endif()

set(_cli_warn_flags "")
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    set(_cli_warn_flags -Wall -Wextra -Wno-unused-parameter)
endif()

# Code used by several programs (src/shared): file name and data file
# lookup, string helpers, starting an external fitter, JEDEC checksums,
# reading and writing JEDEC fuse maps, reading device libraries and EDIF
# netlists, the files the compiler phases hand on, the
# absolute file as text (for the GUI), the runtime of the compiler phases
# and the simulator
set(FUSECRAFT_SHARED_SOURCES
    src/shared/devdecode.c
    src/fit150x/dev_tables.c
    src/xc95fit/xc95_dev.c
    src/xc95fit/xc95_tables.c
    src/lc4k/lc4k_cfg.c
    src/lc4k/lc4k_dev.c
    src/lc4k/lc4k_tables.c
    src/shared/absdump.c
    src/shared/cfile.c
    src/shared/cli.c
    src/shared/devlib.c
    src/shared/edif.c
    src/shared/env.c
    src/shared/jedread.c
    src/shared/xepld.c
    src/shared/pof.c
    src/shared/max7.c
    src/shared/jedsum.c
    src/shared/jedwrite.c
    src/shared/locate.c
    src/shared/newdesign.c
    src/shared/newsim.c
    src/shared/phase.c
    src/shared/runfit.c
    src/shared/setsort.c
    src/shared/strutil.c
)
add_library(fusecraft_shared STATIC ${FUSECRAFT_SHARED_SOURCES})
target_include_directories(fusecraft_shared PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/shared")
target_compile_options(fusecraft_shared PRIVATE ${_cli_warn_flags})
target_link_libraries(cupl_phases PUBLIC fusecraft_shared fusecraft_espresso)

add_executable(cupl src/cupl/main.c src/cupl/new_design.c)
target_link_libraries(cupl PRIVATE cupl_phases)
target_compile_options(cupl PRIVATE ${_cli_warn_flags})

add_executable(csim src/sim/main.c)
target_link_libraries(csim PRIVATE cupl_phases)
target_compile_options(csim PRIVATE ${_cli_warn_flags})

add_executable(cbld src/tools/cbld.c)
target_link_libraries(cbld PRIVATE fusecraft_shared)
target_compile_options(cbld PRIVATE ${_cli_warn_flags})

add_executable(jedinspect src/tools/jedinspect.c)
target_link_libraries(jedinspect PRIVATE fusecraft_shared)
target_compile_options(jedinspect PRIVATE ${_cli_warn_flags})

add_executable(jededit src/tools/jededit.c)
target_link_libraries(jededit PRIVATE fusecraft_shared)
target_compile_options(jededit PRIVATE ${_cli_warn_flags})

# The register matching of jedequiv.c uses the decision diagrams of xc95fit.
set(FUSECRAFT_JEDEQUIV_SOURCES src/tools/jedequiv.c src/tools/jedrace.c src/xc95fit/xc95_bdd.c)
add_executable(jedcompare src/tools/jedcompare.c src/tools/jedcompare_seq.c
    ${FUSECRAFT_JEDEQUIV_SOURCES})
target_include_directories(jedcompare PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/xc95fit")
target_link_libraries(jedcompare PRIVATE cupl_phases)
target_compile_options(jedcompare PRIVATE ${_cli_warn_flags})

add_executable(jed2atf src/tools/jed2atf.c ${FUSECRAFT_JEDEQUIV_SOURCES})
target_include_directories(jed2atf PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/xc95fit")
target_link_libraries(jed2atf PRIVATE cupl_phases)
target_compile_options(jed2atf PRIVATE ${_cli_warn_flags})

add_executable(jed2pld src/tools/jed2pld.c)
target_link_libraries(jed2pld PRIVATE cupl_phases)
target_compile_options(jed2pld PRIVATE ${_cli_warn_flags})
execute_process(COMMAND git rev-parse --short HEAD WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE _pld_revision OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT _pld_revision)
    set(_pld_revision unknown)
endif()
set_property(SOURCE src/sim/pld/convert.c src/sim/pld/cupl.c src/sim/pld/opal.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    JED2PLD_VERSION="V1.0" JED2PLD_GIT_HASH="${_pld_revision}")

add_executable(jedsim src/tools/jedsim.c)
target_link_libraries(jedsim PRIVATE cupl_phases)
target_compile_options(jedsim PRIVATE ${_cli_warn_flags})

# jed2svf: SVF and XSVF programming files from fuse maps, and back.  The
# library part is shared with the unit test of the fuse mapping.
add_library(jed2svf_core STATIC
    src/jed2svf/atf150x.c
    src/jed2svf/device.c
    src/jed2svf/jtag.c
    src/jed2svf/lc4k.c
    src/jed2svf/max7.c
    src/jed2svf/play.c
    src/jed2svf/svf.c
    src/jed2svf/xc95.c
    src/jed2svf/xsvf.c
)
target_include_directories(jed2svf_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/jed2svf")
target_link_libraries(jed2svf_core PUBLIC fusecraft_shared)
target_compile_options(jed2svf_core PRIVATE ${_cli_warn_flags})
if(NOT WIN32)
    target_link_libraries(jed2svf_core PUBLIC m)
endif()
add_executable(jed2svf src/jed2svf/main.c)
target_link_libraries(jed2svf PRIVATE jed2svf_core)
target_compile_options(jed2svf PRIVATE ${_cli_warn_flags})

add_executable(backpin src/tools/backpin.c)
target_link_libraries(backpin PRIVATE fusecraft_shared)
target_compile_options(backpin PRIVATE ${_cli_warn_flags})

add_executable(cfitr src/tools/cfitr.c)
target_link_libraries(cfitr PRIVATE fusecraft_shared)
target_compile_options(cfitr PRIVATE ${_cli_warn_flags})

# ------------------------------------------------------------------------------
# ATF1502 / ATF1504 / ATF1508 fitter
# ------------------------------------------------------------------------------
# One program for the three devices; the device is taken from the name it is
# run under.  cupl starts it for these devices when it sits next to cupl.
file(GLOB FUSECRAFT_FIT150X_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/fit150x/*.c")
list(REMOVE_ITEM FUSECRAFT_FIT150X_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/fit150x/dev_tables.c")
add_library(fit150x_objects OBJECT ${FUSECRAFT_FIT150X_SOURCES})
target_include_directories(fit150x_objects PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/fit150x"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_compile_options(fit150x_objects PRIVATE ${_cli_warn_flags})
target_link_libraries(fit150x_objects PRIVATE fusecraft_shared)
set(FUSECRAFT_FIT150X_PROGRAMS fit1502 fit1504 fit1508)
foreach(_fit IN LISTS FUSECRAFT_FIT150X_PROGRAMS)
    add_executable(${_fit} $<TARGET_OBJECTS:fit150x_objects>)
    target_link_libraries(${_fit} PRIVATE fusecraft_shared)
    if(NOT WIN32)
        target_link_libraries(${_fit} PRIVATE m)
    endif()
endforeach()

# ------------------------------------------------------------------------------
# XC9500XL fitter
# ------------------------------------------------------------------------------
# xc95fit writes the fuse maps of the XC9500XL devices; the device tables
# (xc95_dev.c, xc95_tables.c) are part of fusecraft_shared.  cupl starts it for
# these devices when it sits next to cupl.
file(GLOB FUSECRAFT_XC95FIT_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/xc95fit/*.c")
list(REMOVE_ITEM FUSECRAFT_XC95FIT_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/xc95fit/xc95_dev.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/xc95fit/xc95_tables.c")
add_executable(xc95fit ${FUSECRAFT_XC95FIT_SOURCES})
target_link_libraries(xc95fit PRIVATE fusecraft_shared fusecraft_espresso)
target_compile_options(xc95fit PRIVATE ${_cli_warn_flags})

# ------------------------------------------------------------------------------
# MAX 7000S fitter
# ------------------------------------------------------------------------------
# max7fit maps a design with the mapping of xc95fit, fits it into an
# EPM7032S, EPM7064S or EPM7128S and writes the POF, which it reads back
# with the MAX 7000 reader of jedsim.
add_executable(max7fit src/max7fit/main.c src/max7fit/max7_cfg.c src/max7fit/max7_fit.c
    src/max7fit/max7_timing.c src/xc95fit/xc95_bdd.c src/xc95fit/xc95_esp.c src/xc95fit/xc95_exact.c
    src/xc95fit/xc95_map.c src/xc95fit/xc95_min.c src/xc95fit/xc95_net.c src/xc95fit/xc95_pla.c
    src/xc95fit/xc95_uim.c)
target_include_directories(max7fit PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/xc95fit"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/sim")
target_link_libraries(max7fit PRIVATE cupl_phases fusecraft_espresso)
if(NOT WIN32)
    target_link_libraries(max7fit PRIVATE m)
endif()
target_compile_options(max7fit PRIVATE ${_cli_warn_flags})

# ------------------------------------------------------------------------------
# MACH fitter
# ------------------------------------------------------------------------------
# machfitr from OpenMACHXL (third_party/openmachxl) fits the PLA that cupl
# writes for the MACH 1, 2, 3 and 4 devices.  cupl starts it when it sits next
# to cupl.
option(FUSECRAFT_BUILD_MACHFITR "Build machfitr from third_party/openmachxl" ON)
set(FUSECRAFT_MACHFITR_PROGRAMS)
if(FUSECRAFT_BUILD_MACHFITR)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/openmachxl/CMakeLists.txt")
        message(FATAL_ERROR "third_party/openmachxl is empty: run "
            "'git submodule update --init', or configure with -DFUSECRAFT_BUILD_MACHFITR=OFF")
    endif()
    enable_language(CXX)
    add_subdirectory(third_party/openmachxl)
    # Only machfitr is shipped; machxl, the MachXL compiler, is not built.
    set_target_properties(machxl PROPERTIES EXCLUDE_FROM_ALL ON)
    set(FUSECRAFT_MACHFITR_PROGRAMS machfitr)
endif()

# ------------------------------------------------------------------------------
# Qt6 GUI Discovery & Conditional Target (fusecraft)
# ------------------------------------------------------------------------------
if(FUSECRAFT_BUILD_GUI)
    include(CheckLanguage)
    check_language(CXX)
    if(CMAKE_CXX_COMPILER)
        enable_language(CXX)
        set(CMAKE_CXX_STANDARD 17)
        set(CMAKE_CXX_STANDARD_REQUIRED ON)

        if(APPLE)
            enable_language(OBJCXX)
            set(_fusecraft_prefix_search "${CMAKE_PREFIX_PATH};$ENV{CMAKE_PREFIX_PATH}")
            if(NOT Qt6_DIR AND NOT _fusecraft_prefix_search MATCHES "([Qq]t)")
                foreach(_qt_prefix IN ITEMS "/opt/homebrew/opt/qt" "/usr/local/opt/qt")
                    if(EXISTS "${_qt_prefix}" AND NOT "${_qt_prefix}" IN_LIST CMAKE_PREFIX_PATH)
                        list(APPEND CMAKE_PREFIX_PATH "${_qt_prefix}")
                    endif()
                endforeach()
            endif()
        endif()

        find_package(Qt6 COMPONENTS Widgets PrintSupport QUIET)
        if(NOT Qt6Widgets_FOUND)
            find_package(Qt6 COMPONENTS Widgets QUIET)
        endif()

        if(Qt6Widgets_FOUND)
            message(STATUS "Found Qt6Widgets (${Qt6Widgets_VERSION}) - GUI targets enabled")

            # Qt Help is packaged separately on most Linux distributions, so
            # the help window falls back to a plain page viewer without it.
            set(FUSECRAFT_HAVE_QTHELP FALSE)
            if(FUSECRAFT_USE_QTHELP)
                find_package(Qt6 COMPONENTS Help QUIET)
                if(NOT TARGET Qt6::qhelpgenerator)
                    find_package(Qt6 COMPONENTS ToolsTools QUIET)
                endif()
                if(TARGET Qt6::qhelpgenerator)
                    set(FUSECRAFT_QHELPGENERATOR "$<TARGET_FILE:Qt6::qhelpgenerator>")
                else()
                    find_program(FUSECRAFT_QHELPGENERATOR_EXE qhelpgenerator
                        HINTS "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_LIBEXECS}"
                              "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_BINS}")
                    set(FUSECRAFT_QHELPGENERATOR "${FUSECRAFT_QHELPGENERATOR_EXE}")
                endif()
                if(TARGET Qt6::Help AND FUSECRAFT_QHELPGENERATOR)
                    set(FUSECRAFT_HAVE_QTHELP TRUE)
                endif()
            endif()
            if(FUSECRAFT_HAVE_QTHELP)
                message(STATUS "Found Qt Help and qhelpgenerator - help window uses Qt Help")
            else()
                message(STATUS "Qt Help or qhelpgenerator not used - help window shows the plain pages")
            endif()
        else()
            message(STATUS "Qt6Widgets not found - skipping Qt6 GUI targets (CLI tools will still build)")
        endif()
    else()
        message(STATUS "No C++ compiler found - skipping Qt6 GUI targets")
    endif()
endif()

if(FUSECRAFT_BUILD_GUI AND Qt6Widgets_FOUND
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/gui/fusecraft/CMakeLists.txt"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/gui/fusecraft/main.cpp")
    add_subdirectory(src/gui/fusecraft)
    if(TARGET fusecraft)
        set_target_properties(fusecraft PROPERTIES
            MACOSX_BUNDLE FALSE
            WIN32_EXECUTABLE "${WIN32}"
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
        )
    endif()
endif()

if(FUSECRAFT_APP_STORE)
    if(NOT TARGET fusecraft)
        message(FATAL_ERROR "FUSECRAFT_APP_STORE requires the Qt GUI application")
    endif()
    foreach(_sandbox_tool IN ITEMS cupl csim cbld backpin cfitr jedinspect jededit
            jedcompare jedsim jed2atf jed2pld jed2svf ${FUSECRAFT_FIT150X_PROGRAMS} xc95fit max7fit
            ${FUSECRAFT_MACHFITR_PROGRAMS})
        fusecraft_sandbox_helper(${_sandbox_tool})
    endforeach()
endif()

# ------------------------------------------------------------------------------
# Data Files Staging (${CMAKE_BINARY_DIR}/share/fusecraft/) & Installation
# ------------------------------------------------------------------------------
set(FUSECRAFT_SOURCE_SHARE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/share/fusecraft")
# A checkout whose reference files were extracted before the rename keeps
# them in share/lincupl.
if(NOT EXISTS "${FUSECRAFT_SOURCE_SHARE_DIR}" AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/share/lincupl")
    set(FUSECRAFT_SOURCE_SHARE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/share/lincupl")
endif()
set(FUSECRAFT_BUILD_SHARE_DIR "${CMAKE_BINARY_DIR}/share/fusecraft")

# Optional examples, macros and reference libraries are staged separately.
# The default library always comes from the checked-in device descriptions.
file(MAKE_DIRECTORY "${FUSECRAFT_BUILD_SHARE_DIR}")
add_custom_target(fusecraft_data ALL
    COMMAND "${CMAKE_COMMAND}" "-DSOURCE=${FUSECRAFT_SOURCE_SHARE_DIR}"
            "-DDESTINATION=${FUSECRAFT_BUILD_SHARE_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/stage_data.cmake"
    COMMENT "Staging optional support data"
    VERBATIM
)

set(FUSECRAFT_MERGED_DL "${FUSECRAFT_BUILD_SHARE_DIR}/fusecraft.dl")
set(FUSECRAFT_DECODERS "${CMAKE_BINARY_DIR}/generated/device_decoders.c")
file(GLOB_RECURSE _device_sources CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/devices/*.dev"
    "${CMAKE_CURRENT_SOURCE_DIR}/devices/*.json")
file(GLOB _device_compiler CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/devlang/*.py")
add_custom_command(
    OUTPUT "${FUSECRAFT_MERGED_DL}" "${FUSECRAFT_DECODERS}"
    COMMAND "${CMAKE_COMMAND}" "-DPYTHON=${Python3_EXECUTABLE}"
            "-DCOMPILER=${CMAKE_CURRENT_SOURCE_DIR}/tools/devcompile.py"
            "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/devices"
            "-DOUT=${FUSECRAFT_MERGED_DL}"
            "-DDECODER=${FUSECRAFT_DECODERS}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/compile_devices.cmake"
    DEPENDS ${_device_sources} ${_device_compiler}
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/devcompile.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/compile_devices.cmake"
    COMMENT "Compiling fusecraft.dl from device descriptions"
    VERBATIM
)
# The device browser's groups, worked out from the names in fusecraft.dl
set(FUSECRAFT_DEVICE_CATEGORIES "${FUSECRAFT_BUILD_SHARE_DIR}/fusecraft.cat")
add_custom_command(
    OUTPUT "${FUSECRAFT_DEVICE_CATEGORIES}"
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/devcategories.py"
            "${FUSECRAFT_MERGED_DL}" -o "${FUSECRAFT_DEVICE_CATEGORIES}"
    DEPENDS "${FUSECRAFT_MERGED_DL}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/devcategories.py"
    COMMENT "Grouping the devices of fusecraft.dl"
    VERBATIM
)
add_custom_target(fusecraft_dl ALL
    DEPENDS "${FUSECRAFT_MERGED_DL}" "${FUSECRAFT_DECODERS}" "${FUSECRAFT_DEVICE_CATEGORIES}")
target_sources(fusecraft_shared PRIVATE "${FUSECRAFT_DECODERS}")
# The GAL16V8, GAL20V8, 22V10 and GAL6001 layouts of the compatibility converter.
set(_gal_layouts "${CMAKE_CURRENT_BINARY_DIR}/gal_v8_layouts.h" "${CMAKE_CURRENT_BINARY_DIR}/gal_v10_layouts.h"
    "${CMAKE_CURRENT_BINARY_DIR}/gal_6001_layout.h")
add_custom_command(
    OUTPUT ${_gal_layouts}
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/gal_layouts.py"
            "${FUSECRAFT_MERGED_DL}" ${_gal_layouts}
    DEPENDS fusecraft_dl "${FUSECRAFT_MERGED_DL}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/gal_layouts.py"
            ${_device_compiler}
    VERBATIM)
target_sources(cupl_phases PRIVATE ${_gal_layouts})
set(_jed_models "${CMAKE_BINARY_DIR}/generated/jed_models.c")
add_custom_command(
    OUTPUT "${_jed_models}"
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_jed.py"
            "${FUSECRAFT_MERGED_DL}" "${_jed_models}"
    DEPENDS fusecraft_dl "${FUSECRAFT_MERGED_DL}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_jed.py"
            ${_device_compiler}
    VERBATIM)
# The PAL layouts of the compatibility converter, from the same library.
set(_pal_layouts "${CMAKE_CURRENT_BINARY_DIR}/pal_layouts.h")
add_custom_command(
    OUTPUT "${_pal_layouts}"
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/pld_layouts.py"
            "${FUSECRAFT_MERGED_DL}" "${_pal_layouts}"
    DEPENDS fusecraft_dl "${FUSECRAFT_MERGED_DL}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/pld_layouts.py"
            ${_device_compiler}
    VERBATIM)
target_sources(cupl_phases PRIVATE "${_pal_layouts}")
add_library(jed_models STATIC "${_jed_models}")
target_include_directories(jed_models PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(jedsim PRIVATE jed_models)
target_link_libraries(jed2pld PRIVATE jed_models)
# The fuse and pin counts the compatibility converter checks QF and QP against.
set(_pld_geometry "${CMAKE_CURRENT_BINARY_DIR}/pld_geometry.h")
add_custom_command(
    OUTPUT "${_pld_geometry}"
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/pld_geometry.py"
            "${FUSECRAFT_MERGED_DL}" "${_pld_geometry}"
    DEPENDS fusecraft_dl "${FUSECRAFT_MERGED_DL}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/pld_geometry.py"
            ${_device_compiler}
    VERBATIM)
target_sources(cupl_phases PRIVATE "${_pld_geometry}")
# The MAPL128 and MAPL144 layouts of the compatibility converter.
set(_mapl_layouts "${CMAKE_CURRENT_BINARY_DIR}/mapl_layouts.h")
add_custom_command(
    OUTPUT "${_mapl_layouts}"
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/mapl_layouts.py"
            "${FUSECRAFT_MERGED_DL}" "${_mapl_layouts}"
    DEPENDS fusecraft_dl "${FUSECRAFT_MERGED_DL}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/mapl_layouts.py"
            ${_device_compiler}
    VERBATIM)
target_sources(cupl_phases PRIVATE "${_mapl_layouts}")
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    # Generated tables must also compile without zero-length array extensions.
    set_source_files_properties("${FUSECRAFT_DECODERS}" PROPERTIES
        COMPILE_OPTIONS "-pedantic-errors")
endif()
add_dependencies(fusecraft_shared fusecraft_dl)
add_dependencies(fusecraft_data fusecraft_dl)
foreach(_tgt IN ITEMS cupl csim cbld backpin cfitr jedcompare jedsim jed2atf jed2pld ${FUSECRAFT_FIT150X_PROGRAMS} xc95fit max7fit
        fusecraft)
    if(TARGET ${_tgt})
        add_dependencies(${_tgt} fusecraft_data)
    endif()
endforeach()
set(_device_install_depends)
if(CMAKE_VERSION VERSION_GREATER_EQUAL 4.5)
    list(APPEND _device_install_depends BUILD_DEPENDS fusecraft_dl)
endif()
if(NOT EMSCRIPTEN)
    install(FILES "${FUSECRAFT_MERGED_DL}" "${FUSECRAFT_DEVICE_CATEGORIES}"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/fusecraft" ${_device_install_depends})
endif()

# Cell libraries of the Verilog netlists the ATF150x fitters, xc95fit and
# machfitr (ispMACH 4000) write (-str Verilog_sim): staged beside the device
# library, where the tests and the macOS bundle take them from, and
# installed to share/fusecraft/verilog.
set(FUSECRAFT_FIT150X_CELLS "${CMAKE_CURRENT_SOURCE_DIR}/src/fit150x/atf150x_cells.v")
set(FUSECRAFT_XC95FIT_CELLS "${CMAKE_CURRENT_SOURCE_DIR}/src/xc95fit/xc95xl_cells.v")
set(FUSECRAFT_TIMING_CHECKS "${CMAKE_CURRENT_SOURCE_DIR}/src/shared/fusecraft_timing_checks.v")
configure_file("${FUSECRAFT_FIT150X_CELLS}" "${FUSECRAFT_BUILD_SHARE_DIR}/verilog/atf150x_cells.v" COPYONLY)
configure_file("${FUSECRAFT_XC95FIT_CELLS}" "${FUSECRAFT_BUILD_SHARE_DIR}/verilog/xc95xl_cells.v" COPYONLY)
configure_file("${FUSECRAFT_TIMING_CHECKS}" "${FUSECRAFT_BUILD_SHARE_DIR}/verilog/fusecraft_timing_checks.v" COPYONLY)
set(_verilog_cells "${FUSECRAFT_FIT150X_CELLS}" "${FUSECRAFT_XC95FIT_CELLS}" "${FUSECRAFT_TIMING_CHECKS}")
if(FUSECRAFT_BUILD_MACHFITR)
    # OpenMACHXL names its cell library MACHXL_LC4K_CELLS.
    configure_file("${MACHXL_LC4K_CELLS}" "${FUSECRAFT_BUILD_SHARE_DIR}/verilog/lc4k_cells.v" COPYONLY)
    list(APPEND _verilog_cells "${MACHXL_LC4K_CELLS}")
endif()
if(NOT EMSCRIPTEN)
    install(FILES ${_verilog_cells} DESTINATION "${CMAKE_INSTALL_DATADIR}/fusecraft/verilog")
endif()

# Notices of the third-party code and data compiled into the programs:
# Espresso (cupl, xc95fit, max7fit), the Project Combine and RE4k device
# databases (the shared tables) and OpenMACHXL (machfitr). Staged to
# share/fusecraft/licenses, where the About dialog of the build tree finds
# them, and installed there. The Mac app keeps them in Contents/Resources
# (tools/macos-package.py).
set(_third_party_notices
    "third_party/espresso/COPYRIGHT=espresso-COPYRIGHT.txt"
    "third_party/prjcombine/LICENSE-0BSD.txt=prjcombine-LICENSE.txt"
    "third_party/re4k/LICENSE-MIT.txt=re4k-LICENSE.txt")
if(FUSECRAFT_BUILD_MACHFITR)
    list(APPEND _third_party_notices "third_party/openmachxl/LICENSE=openmachxl-LICENSE.txt")
endif()
set(_third_party_notice_files)
foreach(_notice IN LISTS _third_party_notices)
    string(REPLACE "=" ";" _notice "${_notice}")
    list(GET _notice 0 _notice_source)
    list(GET _notice 1 _notice_name)
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/${_notice_source}"
        "${FUSECRAFT_BUILD_SHARE_DIR}/licenses/${_notice_name}" COPYONLY)
    list(APPEND _third_party_notice_files "${FUSECRAFT_BUILD_SHARE_DIR}/licenses/${_notice_name}")
endforeach()
if(NOT EMSCRIPTEN)
    install(FILES ${_third_party_notice_files} DESTINATION "${CMAKE_INSTALL_DATADIR}/fusecraft/licenses")
endif()

# Help pages of the GUI program (doc/help): staged into
# ${FUSECRAFT_BUILD_SHARE_DIR}/help, with the Qt Help files made from them
# when Qt Help is used, and installed to share/fusecraft/help.
if(TARGET fusecraft)
    add_subdirectory(doc/help)
    add_dependencies(fusecraft fusecraft_help)
endif()

# ------------------------------------------------------------------------------
# Tests
# ------------------------------------------------------------------------------
if(EMSCRIPTEN)
    include(cmake/wasm.cmake)
    return()
endif()

# Native regressions use the generated library. Additional catalog
# comparisons use optional reference libraries staged with support data.
enable_testing()
include(cmake/icarus.cmake)
include(cmake/yosys.cmake)
include(cmake/ghdl.cmake)
set(_rtl_test_options)
if(FUSECRAFT_YOSYS_PREFIX)
    list(APPEND _rtl_test_options --yosys "${FUSECRAFT_YOSYS_PREFIX}/bin/yosys${CMAKE_EXECUTABLE_SUFFIX}")
endif()
if(FUSECRAFT_ICARUS_PREFIX)
    list(APPEND _rtl_test_options --icarus-prefix "${FUSECRAFT_ICARUS_PREFIX}")
endif()
add_test(NAME verilog_input COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/verilog_input.py"
    --bin "$<TARGET_FILE_DIR:cupl>" --library "${FUSECRAFT_BUILD_SHARE_DIR}/fusecraft.dl"
    ${_rtl_test_options})
set_tests_properties(verilog_input PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180)
add_test(NAME abel_input COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/abel_input.py"
    --bin "$<TARGET_FILE_DIR:cupl>" --library "${FUSECRAFT_BUILD_SHARE_DIR}/fusecraft.dl")
set_tests_properties(abel_input PROPERTIES TIMEOUT 180)
add_test(NAME abel_output COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/abel_output.py"
    --bin "$<TARGET_FILE_DIR:cupl>" --library "${FUSECRAFT_BUILD_SHARE_DIR}/fusecraft.dl")
set_tests_properties(abel_output PROPERTIES TIMEOUT 1800)
set(_vhdl_test_options)
if(FUSECRAFT_GHDL_PREFIX)
    list(APPEND _vhdl_test_options --ghdl "${FUSECRAFT_GHDL_PREFIX}/bin/ghdl${CMAKE_EXECUTABLE_SUFFIX}")
endif()
if(FUSECRAFT_YOSYS_PREFIX)
    list(APPEND _vhdl_test_options --yosys "${FUSECRAFT_YOSYS_PREFIX}/bin/yosys${CMAKE_EXECUTABLE_SUFFIX}")
endif()
add_test(NAME vhdl_input COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/vhdl_input.py"
    --bin "$<TARGET_FILE_DIR:cupl>" --library "${FUSECRAFT_BUILD_SHARE_DIR}/fusecraft.dl"
    ${_vhdl_test_options})
set_tests_properties(vhdl_input PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
add_test(NAME vhdl_net_names COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/vhdl_net_names.py"
    --bin "$<TARGET_FILE_DIR:cupl>" --library "${FUSECRAFT_BUILD_SHARE_DIR}/fusecraft.dl"
    ${_vhdl_test_options})
set_tests_properties(vhdl_net_names PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
if(UNIX)
    add_executable(ghdl_wasm_fs_test tests/ghdl_wasm_fs.c
        packaging/ghdl/wasm/ghdl_wasm_fs.c)
    target_compile_options(ghdl_wasm_fs_test PRIVATE -UNDEBUG)
    add_test(NAME ghdl_wasm_fs COMMAND ghdl_wasm_fs_test)
    set_tests_properties(ghdl_wasm_fs PROPERTIES TIMEOUT 30)
    add_executable(ghdl_wasm_stdio_test tests/ghdl_wasm_stdio.c
        packaging/ghdl/wasm/ghdl_wasm_stdio.c)
    target_compile_options(ghdl_wasm_stdio_test PRIVATE -UNDEBUG)
    add_test(NAME ghdl_wasm_stdio COMMAND ghdl_wasm_stdio_test)
    set_tests_properties(ghdl_wasm_stdio PROPERTIES TIMEOUT 30)
endif()
add_test(NAME fitter_paths COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fitter_paths.py"
    --bin "$<TARGET_FILE_DIR:cupl>" --library "${FUSECRAFT_BUILD_SHARE_DIR}/fusecraft.dl"
    ${_rtl_test_options})
set_tests_properties(fitter_paths PROPERTIES TIMEOUT 180)
add_executable(rtl_edif_test tests/rtl_edif_main.c src/cupl/rtl_edif.c)
target_link_libraries(rtl_edif_test PRIVATE fusecraft_shared)
target_include_directories(rtl_edif_test PRIVATE include)
add_dependencies(rtl_edif_test fusecraft_data)
add_test(NAME rtl_edif COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/rtl_edif.py"
    "$<TARGET_FILE:rtl_edif_test>" "${FUSECRAFT_BUILD_SHARE_DIR}/fusecraft.dl")
set_tests_properties(rtl_edif PROPERTIES TIMEOUT 60)
add_test(NAME palasm_input COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/palasm_input.py"
    --bin "$<TARGET_FILE_DIR:cupl>" --library "${FUSECRAFT_BUILD_SHARE_DIR}/fusecraft.dl")
set_tests_properties(palasm_input PROPERTIES TIMEOUT 120)
add_executable(galasm_detect_test tests/galasm_detect.c src/cupl/galasm.c)
target_link_libraries(galasm_detect_test PRIVATE fusecraft_shared)
target_include_directories(galasm_detect_test PRIVATE include)
add_test(NAME galasm_input COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/galasm_input.py"
    --bin "$<TARGET_FILE_DIR:cupl>" --library "${FUSECRAFT_BUILD_SHARE_DIR}/fusecraft.dl"
    --detect "$<TARGET_FILE:galasm_detect_test>")
set_tests_properties(galasm_input PROPERTIES TIMEOUT 300)
add_test(NAME csim_physical_pins COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_physical_pins.py"
    "$<TARGET_FILE_DIR:cupl>" "${FUSECRAFT_BUILD_SHARE_DIR}/fusecraft.dl")
set_tests_properties(csim_physical_pins PROPERTIES TIMEOUT 60)
add_test(NAME yosys_runtime COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/yosys_runtime.py")
add_test(NAME ghdl_runtime COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/ghdl_runtime.py")
add_test(NAME macos_signing COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/macos_signing.py")
add_test(NAME macos_dmg_layout COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/macos_dmg_layout.py")
add_test(NAME macos_cli_install COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/macos_cli_install.py")
# Installs the build into a temporary prefix and checks share/fusecraft.
add_test(NAME package_contents COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/package_contents.py" "${CMAKE_BINARY_DIR}" "$<CONFIG>")
set_tests_properties(package_contents PROPERTIES TIMEOUT 300)
# FuseCraft's error message catalog explains every message the tools print.
add_test(NAME error_catalog COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/error_catalog.py")
if(FUSECRAFT_BUILD_WEB)
    add_subdirectory(src/webcupl)
endif()

if(TARGET Qt6::Widgets)
    add_executable(timing_report_test tests/timing_report.cpp
        src/gui/common/timing_report.cpp src/gui/common/timing_widget.cpp
        src/gui/fusecraft/pin_diagram.cpp src/gui/waveform/WaveformView.cpp
        src/gui/waveform/SimDocument.cpp src/gui/common/line_endings.cpp
        src/gui/common/project_write.cpp)
    set_target_properties(timing_report_test PROPERTIES AUTOMOC ON)
    target_include_directories(timing_report_test PRIVATE src/gui/common)
    target_link_libraries(timing_report_test PRIVATE Qt6::Widgets)
    target_compile_features(timing_report_test PRIVATE cxx_std_17)
    add_test(NAME timing_report COMMAND timing_report_test)
    set_tests_properties(timing_report PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    add_executable(vcd_document_test tests/vcd_document_test.cpp src/gui/common/vcd_document.cpp)
    target_include_directories(vcd_document_test PRIVATE src/gui/common)
    target_link_libraries(vcd_document_test PRIVATE Qt6::Core)
    target_compile_features(vcd_document_test PRIVATE cxx_std_17)
    add_test(NAME vcd_document COMMAND vcd_document_test
        "${CMAKE_SOURCE_DIR}/tests/waveforms/timed_aliases.vcd")
    add_executable(device_categories_test tests/device_categories.cpp
        src/gui/fusecraft/device_library.cpp src/gui/fusecraft/tool_paths.cpp
        src/gui/common/library_setting.cpp src/shared/newdesign.c)
    target_include_directories(device_categories_test PRIVATE src/gui/fusecraft src/shared)
    target_link_libraries(device_categories_test PRIVATE Qt6::Core)
    target_compile_features(device_categories_test PRIVATE cxx_std_17)
    add_dependencies(device_categories_test fusecraft_dl)
    add_test(NAME device_categories COMMAND device_categories_test "${FUSECRAFT_BUILD_SHARE_DIR}")
    add_executable(library_setting_test tests/library_setting_test.cpp
        src/gui/common/library_setting.cpp src/gui/fusecraft/tool_paths.cpp)
    target_include_directories(library_setting_test PRIVATE src/gui/common src/gui/fusecraft)
    target_link_libraries(library_setting_test PRIVATE Qt6::Core)
    target_compile_features(library_setting_test PRIVATE cxx_std_17)
    add_dependencies(library_setting_test fusecraft_dl)
    add_test(NAME library_setting COMMAND library_setting_test "${FUSECRAFT_BUILD_SHARE_DIR}")
    add_executable(timed_waveform_test tests/timed_waveform_test.cpp
        src/gui/common/vcd_document.cpp src/gui/waveform/TimedWaveformView.cpp)
    target_include_directories(timed_waveform_test PRIVATE src/gui/waveform)
    target_link_libraries(timed_waveform_test PRIVATE Qt6::Widgets)
    target_compile_features(timed_waveform_test PRIVATE cxx_std_17)
    set_target_properties(timed_waveform_test PROPERTIES AUTOMOC ON)
    add_test(NAME timed_waveform COMMAND timed_waveform_test
        "${CMAKE_SOURCE_DIR}/tests/waveforms/timed_aliases.vcd")
    set_tests_properties(timed_waveform PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    add_executable(timing_simulation_test tests/timing_simulation_test.cpp
        src/gui/common/timing_runner.cpp src/gui/common/timing_stimulus.cpp
        src/gui/common/vcd_document.cpp src/gui/waveform/SimDocument.cpp
        src/gui/common/line_endings.cpp src/gui/common/project_write.cpp)
    target_include_directories(timing_simulation_test PRIVATE src/gui/common)
    target_link_libraries(timing_simulation_test PRIVATE Qt6::Gui)
    target_compile_features(timing_simulation_test PRIVATE cxx_std_17)
    set_target_properties(timing_simulation_test PROPERTIES AUTOMOC ON)
    if(FUSECRAFT_ICARUS_PREFIX)
        add_dependencies(timing_simulation_test cupl csim fit1502 xc95fit fusecraft_data fusecraft_icarus
            ${FUSECRAFT_MACHFITR_PROGRAMS})
        add_test(NAME timing_simulation COMMAND timing_simulation_test
            "${CMAKE_SOURCE_DIR}" "$<TARGET_FILE_DIR:cupl>" "${FUSECRAFT_ICARUS_PREFIX}")
        set_tests_properties(timing_simulation PROPERTIES TIMEOUT 180)
        add_test(NAME timing_cells COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/timing_cells.py"
            "${FUSECRAFT_ICARUS_PREFIX}/bin/iverilog${CMAKE_EXECUTABLE_SUFFIX}"
            "${FUSECRAFT_ICARUS_PREFIX}/bin/vvp${CMAKE_EXECUTABLE_SUFFIX}")
        set_tests_properties(timing_cells PROPERTIES TIMEOUT 120)
        add_test(NAME timing_preload COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/timing_preload.py" "$<TARGET_FILE_DIR:cupl>"
            "${FUSECRAFT_ICARUS_PREFIX}/bin/iverilog${CMAKE_EXECUTABLE_SUFFIX}"
            "${FUSECRAFT_ICARUS_PREFIX}/bin/vvp${CMAKE_EXECUTABLE_SUFFIX}")
        set_tests_properties(timing_preload PROPERTIES TIMEOUT 120)
    endif()
endif()

if(APPLE AND TARGET Qt6::Widgets)
    add_executable(project_access_paths_test tests/project_access_paths.cpp
        src/gui/common/project_access_paths.cpp)
    target_link_libraries(project_access_paths_test PRIVATE Qt6::Core)
    target_compile_features(project_access_paths_test PRIVATE cxx_std_17)
    add_test(NAME project_access_paths COMMAND project_access_paths_test)
    if(FUSECRAFT_APP_STORE)
        add_test(NAME macos_project_handoff COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/macos_project_handoff.py" "$<TARGET_FILE:cupl>")
    endif()
    add_executable(gui_file_open_test tests/gui_file_open.cpp)
    target_link_libraries(gui_file_open_test PRIVATE Qt6::Widgets)
    target_compile_features(gui_file_open_test PRIVATE cxx_std_17)
    add_test(NAME gui_file_open COMMAND gui_file_open_test)
    if(Qt6_VERSION VERSION_GREATER_EQUAL 6.5)
        include(src/gui/common/qt_macos_accessibility.cmake)
        add_executable(macos_accessibility_test tests/macos_accessibility.mm)
        fusecraft_mac_accessibility(macos_accessibility_test)
        target_link_libraries(macos_accessibility_test PRIVATE Qt6::Widgets)
        target_compile_features(macos_accessibility_test PRIVATE cxx_std_17)
        add_test(NAME macos_accessibility COMMAND macos_accessibility_test)
        set_tests_properties(macos_accessibility PROPERTIES
            TIMEOUT 60 SKIP_RETURN_CODE 77 ENVIRONMENT "QT_QPA_PLATFORM=cocoa")
    endif()
endif()
add_executable(devlib_normalize_test tests/devlib_normalize.c)
target_link_libraries(devlib_normalize_test PRIVATE fusecraft_shared)
target_compile_options(devlib_normalize_test PRIVATE ${_cli_warn_flags})
add_test(NAME devlib_normalize COMMAND devlib_normalize_test)
add_executable(jed4k_fields_test tests/jed4k_fields.c)
target_link_libraries(jed4k_fields_test PRIVATE cupl_phases)
target_compile_options(jed4k_fields_test PRIVATE ${_cli_warn_flags})
add_test(NAME jed4k_fields COMMAND jed4k_fields_test)
add_executable(devdecode_binding_test tests/devdecode_binding.c)
target_link_libraries(devdecode_binding_test PRIVATE fusecraft_shared)
target_compile_options(devdecode_binding_test PRIVATE ${_cli_warn_flags})
add_test(NAME devdecode_binding COMMAND devdecode_binding_test)
add_executable(xc95fit_bounds_test tests/xc95fit_bounds.c
    src/xc95fit/xc95_bdd.c src/xc95fit/xc95_cfg.c)
target_include_directories(xc95fit_bounds_test PRIVATE src/xc95fit)
target_link_libraries(xc95fit_bounds_test PRIVATE fusecraft_shared)
target_compile_options(xc95fit_bounds_test PRIVATE ${_cli_warn_flags})
add_test(NAME xc95fit_bounds COMMAND xc95fit_bounds_test)
add_executable(jed2svf_map_test tests/jed2svf_map.c)
target_link_libraries(jed2svf_map_test PRIVATE jed2svf_core)
target_compile_options(jed2svf_map_test PRIVATE ${_cli_warn_flags})
add_test(NAME jed2svf_map COMMAND jed2svf_map_test)
add_executable(atf150x_words_test tests/atf150x_words.c)
target_link_libraries(atf150x_words_test PRIVATE jed2svf_core)
target_compile_options(atf150x_words_test PRIVATE ${_cli_warn_flags})
add_test(NAME atf150x_words COMMAND atf150x_words_test)
add_executable(devlib_read_test tests/devlib_read.c)
target_link_libraries(devlib_read_test PRIVATE fusecraft_shared)
target_compile_options(devlib_read_test PRIVATE ${_cli_warn_flags})
add_executable(ecl_model_context_test tests/ecl_model_context.c)
target_link_libraries(ecl_model_context_test PRIVATE cupl_phases)
target_compile_options(ecl_model_context_test PRIVATE ${_cli_warn_flags})
add_executable(v8_power_seq_test tests/v8_power_seq.c)
target_link_libraries(v8_power_seq_test PRIVATE cupl_phases)
target_compile_options(v8_power_seq_test PRIVATE ${_cli_warn_flags})
add_executable(pls_model_seq_test tests/pls_model_seq.c)
target_link_libraries(pls_model_seq_test PRIVATE cupl_phases)
target_compile_options(pls_model_seq_test PRIVATE ${_cli_warn_flags})
add_executable(v5000_model_seq_test tests/v5000_model_seq.c)
target_link_libraries(v5000_model_seq_test PRIVATE cupl_phases)
target_compile_options(v5000_model_seq_test PRIVATE ${_cli_warn_flags})
add_executable(seq_counts_test tests/seq_counts.c)
target_link_libraries(seq_counts_test PRIVATE cupl_phases)
add_executable(seq_api_test tests/seq_api.c)
target_link_libraries(seq_api_test PRIVATE cupl_phases)
target_compile_options(seq_api_test PRIVATE ${_cli_warn_flags})
# The fuse-map readers. An ordinary build replays files; with
# FUSECRAFT_BUILD_FUZZERS the same source is a libFuzzer target.
add_executable(jed_readers_fuzz tests/fuzz/jed_readers.c)
target_include_directories(jed_readers_fuzz PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/shared" "${CMAKE_CURRENT_SOURCE_DIR}/src/sim")
target_link_libraries(jed_readers_fuzz PRIVATE cupl_phases)
target_compile_options(jed_readers_fuzz PRIVATE ${_cli_warn_flags})
if(FUSECRAFT_BUILD_FUZZERS)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "FUSECRAFT_BUILD_FUZZERS requires Clang with libFuzzer")
    endif()
    target_compile_definitions(jed_readers_fuzz PRIVATE FUSECRAFT_LIBFUZZER)
    target_compile_options(jed_readers_fuzz PRIVATE -fsanitize=fuzzer)
    target_link_options(jed_readers_fuzz PRIVATE -fsanitize=fuzzer)
endif()
if(Python3_EXECUTABLE)
    add_test(NAME cupl_keyword_field
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/cupl_keyword_field.py"
                "$<TARGET_FILE_DIR:cupl>")
    add_test(NAME devcompile
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devcompile.py")
    add_test(NAME devcategories
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/devcategories.py"
                "${FUSECRAFT_BUILD_SHARE_DIR}")
    add_test(NAME devdecoders
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecoders.py" "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devdecoders PROPERTIES TIMEOUT 300)
    add_test(NAME devdecoders_feedback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecoders_feedback.py" "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devdecoders_feedback PROPERTIES TIMEOUT 300)
    add_test(NAME devdecode_v8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecode_v8.py" "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devdecode_v8 PROPERTIES TIMEOUT 300)
    add_test(NAME devdecode_isp
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecode_isp.py" "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devdecode_isp PROPERTIES TIMEOUT 300)
    add_test(NAME devdecode_buffered
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecode_buffered.py" "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devdecode_buffered PROPERTIES TIMEOUT 300)
    add_test(NAME devdecode_pal_controls
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecode_pal_controls.py" "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devdecode_pal_controls PROPERTIES TIMEOUT 300)
    add_test(NAME devdecoders_pls
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecoders_pls.py" "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devdecoders_pls PROPERTIES TIMEOUT 300)
    add_test(NAME devdecode_plc
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecode_plc.py" "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devdecode_plc PROPERTIES TIMEOUT 300)
    add_test(NAME devdecode_generic
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecode_generic.py" "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devdecode_generic PROPERTIES TIMEOUT 300)
    add_test(NAME devdecode_pla
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecode_pla.py" "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devdecode_pla PROPERTIES TIMEOUT 300)
    add_test(NAME devdecode_ecl
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecode_ecl.py" "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devdecode_ecl PROPERTIES TIMEOUT 300)
    add_test(NAME devdecode_plane
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecode_plane.py" "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devdecode_plane PROPERTIES TIMEOUT 300)
    add_test(NAME devdecode_xv
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecode_xv.py" "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devdecode_xv PROPERTIES TIMEOUT 300)
    add_test(NAME devdecoders_v5000
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecoders_v5000.py" "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devdecoders_v5000 PROPERTIES TIMEOUT 300)
    add_test(NAME devcompare
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devcompare.py")
    add_test(NAME devcatalog
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devcatalog.py")
    add_test(NAME devinterface
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devinterface.py")
    add_test(NAME devnative_graph
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devnative_graph.py")
    add_test(NAME devifl_graph
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devifl_graph.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devifl_graph PROPERTIES TIMEOUT 300)
    add_test(NAME cupl_wide_rows
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/cupl_wide_rows.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(cupl_wide_rows PROPERTIES TIMEOUT 120)
    add_test(NAME devpal_graph
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal_graph.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpal_graph PROPERTIES TIMEOUT 300)
    add_test(NAME devp7c335
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devp7c335.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devp7c335 PROPERTIES TIMEOUT 120)
    add_test(NAME devp20cg10lcc
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devp20cg10lcc.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devp20cg10lcc PROPERTIES TIMEOUT 120)
    add_test(NAME devnative_logic
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devnative_logic.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devnative_logic PROPERTIES TIMEOUT 1200)
    add_test(NAME devatv5000_family
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devatv5000_family.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devatv5000_family PROPERTIES TIMEOUT 300)
    add_test(NAME devatv5000
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devatv5000.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devatv5000 PROPERTIES TIMEOUT 120)
    add_test(NAME gal16z8_simple_feedback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/gal16z8_simple_feedback.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(gal16z8_simple_feedback PROPERTIES TIMEOUT 120)
    add_test(NAME devfitters
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devfitters.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devfitters PROPERTIES TIMEOUT 300)
    add_test(NAME devxc95_pins
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devxc95_pins.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devxc95_pins PROPERTIES TIMEOUT 120)
    add_test(NAME devlc4k_pins
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devlc4k_pins.py")
    set_tests_properties(devlc4k_pins PROPERTIES TIMEOUT 120)
    add_test(NAME devcatalog_complete
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devcatalog_complete.py")
    set_tests_properties(devcatalog_complete PROPERTIES TIMEOUT 120)
    add_test(NAME devcatalog_sources
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devcatalog_sources.py")
    add_test(NAME devdecompile
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecompile.py")
    set_tests_properties(devdecompile PROPERTIES TIMEOUT 300)
    add_test(NAME devdefault
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdefault.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devdefault PROPERTIES TIMEOUT 600)
    add_test(NAME devgal24
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devgal24.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devgal24 PROPERTIES TIMEOUT 180)
    add_test(NAME devplcv8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devplcv8.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devplcv8 PROPERTIES TIMEOUT 180)
    add_test(NAME devplc18
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/devplc18.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devplc18 PROPERTIES TIMEOUT 180)
    add_test(NAME devpeel
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpeel.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpeel PROPERTIES TIMEOUT 180)

    add_test(NAME devgal20x
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devgal20x.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devgal20x PROPERTIES TIMEOUT 180)
    add_test(NAME plc_v8_io
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/plc_v8_io.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(plc_v8_io PROPERTIES TIMEOUT 180)
    add_test(NAME gal20vp8_pins
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/gal20vp8_pins.py"
                "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(gal20vp8_pins PROPERTIES TIMEOUT 300)
    add_test(NAME csim_ra8_startup
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ra8_startup.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(csim_ra8_startup PROPERTIES TIMEOUT 120)
    add_test(NAME devra8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devra8.py"
                "${CMAKE_BINARY_DIR}/bin")
    add_test(NAME csim_ra8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ra8.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devra8 csim_ra8 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_ra10_startup
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ra10_startup.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_ra10_startup PROPERTIES TIMEOUT 120)
    add_test(NAME csim_pal32vx10_bypass
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal32vx10_bypass.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal32vx10_bypass PROPERTIES TIMEOUT 120)
    add_test(NAME csim_pal23s8_observability
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal23s8_observability.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal23s8_observability PROPERTIES TIMEOUT 120)
    add_test(NAME csim_pal23s8_pin_direction
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal23s8_pin_direction.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal23s8_pin_direction PROPERTIES TIMEOUT 120)
    add_test(NAME csim_pal23s8_hidden_feedback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal23s8_hidden_feedback.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal23s8_hidden_feedback PROPERTIES TIMEOUT 120)
    add_test(NAME csim_pal22xp10
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal22xp10.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal22xp10 PROPERTIES TIMEOUT 300)
    add_test(NAME devpal22xp10
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal22xp10.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpal22xp10 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pal20rp
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal20rp.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal20rp PROPERTIES TIMEOUT 600)
    add_test(NAME csim_pal20x_startup
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal20x_startup.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal20x_startup PROPERTIES TIMEOUT 120)
    add_test(NAME csim_pal20rp_startup
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal20rp_startup.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal20rp_startup PROPERTIES TIMEOUT 120)
    add_test(NAME csim_pal20xrp_startup
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal20xrp_startup.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(csim_pal20xrp_startup PROPERTIES TIMEOUT 120)
    add_test(NAME devpal20xrp4_connections
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal20xrp4_connections.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devpal20xrp4_connections PROPERTIES TIMEOUT 120)
    add_test(NAME csim_ra10
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ra10.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_ra10 PROPERTIES TIMEOUT 180)
    add_test(NAME csim_ra10_feedback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ra10_feedback.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_ra10_feedback PROPERTIES TIMEOUT 120)
    add_test(NAME csim_ra8_bypass
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/csim_ra8_bypass.py $<TARGET_FILE_DIR:csim>)
    set_tests_properties(csim_ra8_bypass PROPERTIES TIMEOUT 120)
    add_test(NAME csim_ra8_preload
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/csim_ra8_preload.py $<TARGET_FILE_DIR:csim>)
    set_tests_properties(csim_ra8_preload PROPERTIES TIMEOUT 120)
    add_test(NAME csim_ra8_pad_feedback
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/csim_ra8_pad_feedback.py $<TARGET_FILE_DIR:csim>)
    set_tests_properties(csim_ra8_pad_feedback PROPERTIES TIMEOUT 120)
    add_test(NAME csim_ra10_bypass
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ra10_bypass.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_ra10_bypass PROPERTIES TIMEOUT 120)
    add_test(NAME csim_pal20rp_feedback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal20rp_feedback.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal20rp_feedback PROPERTIES TIMEOUT 120)
    add_test(NAME csim_pal20rp8_input
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal20rp8_input.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal20rp8_input PROPERTIES TIMEOUT 120)
    add_test(NAME csim_ra10_abs_feedback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ra10_abs_feedback.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_ra10_abs_feedback PROPERTIES TIMEOUT 240)
    add_test(NAME csim_plc_v8_startup
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_plc_v8_startup.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_plc_v8_startup PROPERTIES TIMEOUT 180)
    add_test(NAME plc_v8_feedback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/plc_v8_feedback.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(plc_v8_feedback PROPERTIES TIMEOUT 180)
    add_test(NAME csim_pal19_connections
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal19_connections.py"
                "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_pal19_connections PROPERTIES TIMEOUT 120)
    add_test(NAME devmlcc_ground
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devmlcc_ground.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devmlcc_ground PROPERTIES TIMEOUT 120)
    # Thousands of short cupl and csim runs each, so the time depends on
    # how fast the machine starts processes (CI: about 30 s on Linux and
    # 60 s on macOS per package); one test per package, with room for a
    # loaded machine.
    foreach(_package p1020g8 p1020g8lcc)
        add_test(NAME ecl_g8_output_modes_${_package}
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/ecl_g8_output_modes.py"
                    "$<TARGET_FILE_DIR:cupl>" ${_package})
        set_tests_properties(ecl_g8_output_modes_${_package} PROPERTIES TIMEOUT 600)
    endforeach()
    add_test(NAME ecl_g8_plcc_gate
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/ecl_g8_plcc_gate.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(ecl_g8_plcc_gate PROPERTIES TIMEOUT 180)
    add_test(NAME gal16z8_simple_input
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/gal16z8_simple_input.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(gal16z8_simple_input PROPERTIES TIMEOUT 180)
    add_test(NAME gal16z8_startup
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/gal16z8_startup.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(gal16z8_startup PROPERTIES TIMEOUT 180)
    add_test(NAME csim_pal20l2_package
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal20l2_package.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(csim_pal20l2_package PROPERTIES TIMEOUT 120)
    add_test(NAME devpal12l10_lcc
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal12l10_lcc.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devpal12l10_lcc PROPERTIES TIMEOUT 120)
    add_test(NAME devpal20x8_enable
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal20x8_enable.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devpal20x8_enable PROPERTIES TIMEOUT 120)
    add_test(NAME devpal20l10_ground
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal20l10_ground.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devpal20l10_ground PROPERTIES TIMEOUT 120)
    add_test(NAME devpal24_power
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal24_power.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devpal24_power PROPERTIES TIMEOUT 120)
    add_test(NAME csim_pal20g10_connections
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal20g10_connections.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal20g10_connections PROPERTIES TIMEOUT 180)
    add_test(NAME csim_rsp8_connections
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_rsp8_connections.py"
                "$<TARGET_FILE_DIR:csim>")
    add_test(NAME csim_pal_polarity
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal_polarity.py"
                "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_pal_polarity PROPERTIES TIMEOUT 600)
    add_test(NAME csim_pal22p10
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal22p10.py"
                "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_pal22p10 PROPERTIES TIMEOUT 600)
    add_test(NAME devpal22p10
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal22p10.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpal22p10 PROPERTIES TIMEOUT 180)
    add_test(NAME devecl16c4
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devecl16c4.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devecl16c4 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_ecl16c4
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ecl16c4.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(csim_ecl16c4 PROPERTIES TIMEOUT 300)
    add_test(NAME devecl16pe8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devecl16pe8.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devecl16pe8 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_ecl16pe8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ecl16pe8.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(csim_ecl16pe8 PROPERTIES TIMEOUT 600)
    add_test(NAME pls151_input_direction
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/pls151_input_direction.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(pls151_input_direction PROPERTIES TIMEOUT 300)
    add_test(NAME pls151_output_feedback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/pls151_output_feedback.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(pls151_output_feedback PROPERTIES TIMEOUT 300)
    add_test(NAME csim_prom_enables
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_prom_enables.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_prom_enables PROPERTIES TIMEOUT 180)
    add_test(NAME devprom
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devprom.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devprom PROPERTIES TIMEOUT 300)
    add_test(NAME csim_ecl_lcc_latch_reset
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ecl_lcc_latch_reset.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_ecl_lcc_latch_reset PROPERTIES TIMEOUT 60)
    add_test(NAME devecl16rd8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devecl16rd8.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devecl16rd8 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_ecl16rd8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ecl16rd8.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(csim_ecl16rd8 PROPERTIES TIMEOUT 600)
    add_test(NAME devecl_output_selectors
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devecl_output_selectors.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devecl_output_selectors PROPERTIES TIMEOUT 120)
    add_test(NAME csim_ecl_lm4_gates
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ecl_lm4_gates.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_ecl_lm4_gates PROPERTIES TIMEOUT 300)
    add_test(NAME devecl16lm4
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devecl16lm4.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devecl16lm4 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_ecl16lm4
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ecl16lm4.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_ecl16lm4 PROPERTIES TIMEOUT 600)
    add_test(NAME devecl16rm4
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devecl16rm4.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devecl16rm4 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_ecl16rm4
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ecl16rm4.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_ecl16rm4 PROPERTIES TIMEOUT 600)
    add_test(NAME csim_ecl_latch_reset
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ecl_latch_reset.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_ecl_latch_reset PROPERTIES TIMEOUT 60)
    add_test(NAME csim_ecl_package_mask
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ecl_package_mask.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_ecl_package_mask PROPERTIES TIMEOUT 60)
    add_test(NAME csim_ecl_storage_polarity
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ecl_storage_polarity.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_ecl_storage_polarity PROPERTIES TIMEOUT 60)
    add_test(NAME devecl_packages
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devecl_packages.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devecl_packages PROPERTIES TIMEOUT 600)
    add_test(NAME csim_ecl_packages
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ecl_packages.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_ecl_packages PROPERTIES TIMEOUT 900)
    add_test(NAME devpls151
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpls151.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devpls151 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pls151
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pls151.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(csim_pls151 PROPERTIES TIMEOUT 600)
    add_test(NAME devecl_g8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devecl_g8.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devecl_g8 PROPERTIES TIMEOUT 180)
    add_test(NAME csim_ecl_g8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ecl_g8.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_ecl_g8 PROPERTIES TIMEOUT 600)
    add_test(NAME devpal_ecl
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal_ecl.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devpal_ecl PROPERTIES TIMEOUT 180)
    add_test(NAME devpal20rp
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal20rp.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devpal20rp PROPERTIES TIMEOUT 300)
    add_test(NAME devpal20p8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal20p8.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpal20p8 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pal20p8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal20p8.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal20p8 PROPERTIES TIMEOUT 300)
    add_test(NAME devecl16p
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devecl16p.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devecl16p PROPERTIES TIMEOUT 300)
    add_test(NAME csim_ecl16p
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ecl16p.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_ecl16p PROPERTIES TIMEOUT 300)
    add_test(NAME devpal19
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal19.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devpal19 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pal16n8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal16n8.py"
                "${CMAKE_CURRENT_BINARY_DIR}/bin")
    set_tests_properties(csim_pal16n8 PROPERTIES TIMEOUT 180)

    add_test(NAME devpal16rp
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal16rp.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpal16rp PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pal16rp
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal16rp.py"
                "$<TARGET_FILE_DIR:cupl>")
    # CI: up to 50 s on macOS; room for a loaded machine
    set_tests_properties(csim_pal16rp PROPERTIES TIMEOUT 600)
    add_test(NAME csim_pal16v
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal16v.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal16v PROPERTIES TIMEOUT 300)
    add_test(NAME csim_g18v10
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_g18v10.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_g18v10 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_shared_controls
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_shared_controls.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_shared_controls PROPERTIES TIMEOUT 300)
    add_test(NAME cupl_shared_term_notes
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/cupl_shared_term_notes.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(cupl_shared_term_notes PROPERTIES TIMEOUT 300)
    add_test(NAME csim_ecl_et6
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ecl_et6.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_ecl_et6 PROPERTIES TIMEOUT 600)
    add_test(NAME csim_pc508
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pc508.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pc508 PROPERTIES TIMEOUT 600)
    add_test(NAME csim_megapal
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_megapal.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_megapal PROPERTIES TIMEOUT 600)
    add_test(NAME csim_mach_default_clock
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_mach_default_clock.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_mach_default_clock PROPERTIES TIMEOUT 300)
    add_test(NAME devpal_fixed
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal_fixed.py"
            "$<TARGET_FILE_DIR:csim>")
    # CI: up to 65 s on macOS; room for a loaded machine
    set_tests_properties(devpal_fixed PROPERTIES TIMEOUT 600)
    add_test(NAME devpal_polarity
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal_polarity.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devpal_polarity PROPERTIES TIMEOUT 300)
    add_test(NAME devpal_large_p
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal_large_p.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devpal_large_p PROPERTIES TIMEOUT 300)
    # CI: up to 115 s on Linux and 255 s on macOS for both packages; one
    # test per package, with room for a loaded machine
    foreach(_package dip lcc)
        add_test(NAME csim_pal_large_p_${_package}
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal_large_p.py"
                    "${CMAKE_BINARY_DIR}/bin" ${_package})
        set_tests_properties(csim_pal_large_p_${_package} PROPERTIES TIMEOUT 600)
    endforeach()
    add_test(NAME devpal_shared
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal_shared.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devpal_shared PROPERTIES TIMEOUT 300)
    add_test(NAME devpal_g
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal_g.py"
                "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
    set_tests_properties(devpal_g PROPERTIES TIMEOUT 300)

    add_test(NAME devra10
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devra10.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devra10 PROPERTIES TIMEOUT 300)
    add_test(NAME devpal_complementary
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal_complementary.py"
                "${CMAKE_CURRENT_BINARY_DIR}/bin")
    set_tests_properties(devpal_complementary PROPERTIES TIMEOUT 180)
    add_test(NAME csim_pal_complementary
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal_complementary.py"
                "${CMAKE_CURRENT_BINARY_DIR}/bin")
    set_tests_properties(csim_pal_complementary PROPERTIES TIMEOUT 180)

    add_test(NAME csim_pla_faults
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pla_faults.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_pla_faults PROPERTIES TIMEOUT 300)
    add_test(NAME csim_fault_ids
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_fault_ids.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_fault_ids PROPERTIES TIMEOUT 120)
    add_test(NAME devpla
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpla.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devpla PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pla
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pla.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_pla PROPERTIES TIMEOUT 300)
    add_test(NAME devpla24
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpla24.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpla24 PROPERTIES TIMEOUT 600)
    add_test(NAME csim_pla24
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pla24.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pla24 PROPERTIES TIMEOUT 600)
    add_test(NAME devpal_simple
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal_simple.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devpal_simple PROPERTIES TIMEOUT 300)
    add_test(NAME devpls_gates
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpls_gates.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devpls_gates PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pls_gates
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pls_gates.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_pls_gates PROPERTIES TIMEOUT 600)
    add_test(NAME csim_pls_async
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pls_async.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(csim_pls_async PROPERTIES TIMEOUT 120)
    add_test(NAME pls_bank_enable
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/pls_bank_enable.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(pls_bank_enable PROPERTIES TIMEOUT 120)
    add_test(NAME devpls155
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpls155.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpls155 PROPERTIES TIMEOUT 300)
    add_test(NAME devpls157_enable_banks
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpls157_enable_banks.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpls157_enable_banks PROPERTIES TIMEOUT 120)
    add_test(NAME csim_pls155
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pls155.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pls155 PROPERTIES TIMEOUT 600)
    add_test(NAME csim_pls_oe
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pls_oe.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pls_oe PROPERTIES TIMEOUT 300)
    add_test(NAME csim_declared_enable
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_declared_enable.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_declared_enable PROPERTIES TIMEOUT 300)
    add_test(NAME csim_jedsim_agree
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_jedsim_agree.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_jedsim_agree PROPERTIES TIMEOUT 300)
    add_test(NAME devpls159
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpls159.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpls159 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pls159
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pls159.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pls159 PROPERTIES TIMEOUT 600)
    add_test(NAME devpls157
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpls157.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpls157 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pls157
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pls157.py"
                "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_pls157 PROPERTIES TIMEOUT 600)
    add_test(NAME devcatalog_libraries
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devcatalog_libraries.py"
            "$<TARGET_FILE_DIR:csim>")
    add_test(NAME devcompile_libraries
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devcompile_libraries.py"
            "$<TARGET_FILE_DIR:csim>")
    add_test(NAME devpackages
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpackages.py"
            "$<TARGET_FILE_DIR:csim>")
    add_test(NAME devgal22v10
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devgal22v10.py"
            "$<TARGET_FILE_DIR:csim>")
    add_test(NAME dev22v10_power
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/dev22v10_power.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(dev22v10_power PROPERTIES TIMEOUT 300)
    add_test(NAME devgal16v8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devgal16v8.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devgal16v8 PROPERTIES TIMEOUT 180)
    add_test(NAME devgal16z8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devgal16z8.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devgal16z8 PROPERTIES TIMEOUT 600)
    add_test(NAME devv8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devv8.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devv8 PROPERTIES TIMEOUT 180)
    if(WIN32)
        # This catalog sweep launches thousands of short-lived processes.
        # Keep its per-process watchdog while allowing for runner overhead.
        set_tests_properties(devv8 PROPERTIES TIMEOUT 600)
    endif()
    add_test(NAME devdecode_pal_sequence
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecode_pal_sequence.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devdecode_pal_sequence PROPERTIES TIMEOUT 180)
    add_test(NAME devpal23s8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal23s8.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpal23s8 PROPERTIES TIMEOUT 600)
    add_test(NAME csim_pal23s8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal23s8.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal23s8 PROPERTIES TIMEOUT 600)
    add_test(NAME csim_pal23s8_observability_jedec
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal23s8_observability.py"
            "$<TARGET_FILE_DIR:cupl>" --jedec)
    set_tests_properties(csim_pal23s8_observability_jedec PROPERTIES TIMEOUT 180)
    add_test(NAME csim_pal23s8_hidden_feedback_jedec
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal23s8_hidden_feedback.py"
            "$<TARGET_FILE_DIR:cupl>" --jedec)
    set_tests_properties(csim_pal23s8_hidden_feedback_jedec PROPERTIES TIMEOUT 180)
    add_test(NAME devdecode_pal_async
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecode_pal_async.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devdecode_pal_async PROPERTIES TIMEOUT 180)
    add_test(NAME devpal32vx10
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal32vx10.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpal32vx10 PROPERTIES TIMEOUT 300)

    add_test(NAME devpal22rx8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal22rx8.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpal22rx8 PROPERTIES TIMEOUT 300)
    add_test(NAME devgal26cv12
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devgal26cv12.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devgal26cv12 PROPERTIES TIMEOUT 300)
    add_test(NAME devpal18pu
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal18pu.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpal18pu PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pal18pu
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal18pu.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal18pu PROPERTIES TIMEOUT 300)

    add_test(NAME devpal18n8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal18n8.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devpal18n8 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pal18n8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal18n8.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(csim_pal18n8 PROPERTIES TIMEOUT 300)
    add_test(NAME devpal18v8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal18v8.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpal18v8 PROPERTIES TIMEOUT 300)
    add_test(NAME devpal22vp10
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal22vp10.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpal22vp10 PROPERTIES TIMEOUT 300)
    add_test(NAME devpal26v12
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal26v12.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpal26v12 PROPERTIES TIMEOUT 300)
    add_test(NAME devvp8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devvp8.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(devvp8 PROPERTIES TIMEOUT 180)
    add_test(NAME devpalce16v8hd
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpalce16v8hd.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devpalce16v8hd PROPERTIES TIMEOUT 180)
    add_test(NAME gal16v8h_pin
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/gal16v8h_pin.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(gal16v8h_pin PROPERTIES TIMEOUT 60)
    add_test(NAME gal16v8h_mode
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/gal16v8h_mode.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(gal16v8h_mode PROPERTIES TIMEOUT 60)
    add_test(NAME devatf2500
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devatf2500.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(devcompile PROPERTIES TIMEOUT 30)
    set_tests_properties(devcompare PROPERTIES TIMEOUT 300)
    set_tests_properties(devcatalog PROPERTIES TIMEOUT 30)
    set_tests_properties(devcatalog_sources PROPERTIES TIMEOUT 600)
    add_test(NAME devsequence
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devsequence.py" "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devsequence PROPERTIES TIMEOUT 120)
    add_test(NAME automatic_toggle
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/automatic_toggle.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(automatic_toggle PROPERTIES TIMEOUT 60)
    set_tests_properties(devcatalog_libraries PROPERTIES TIMEOUT 300)
    set_tests_properties(devcompile_libraries PROPERTIES TIMEOUT 600)
    set_tests_properties(devpackages devgal22v10 devatf2500 PROPERTIES TIMEOUT 600)
    if(NOT FUSECRAFT_REQUIRE_TEST_DATA)
        set_tests_properties(devcatalog_libraries PROPERTIES SKIP_RETURN_CODE 77)
        set_tests_properties(devcompile_libraries PROPERTIES SKIP_RETURN_CODE 77)
        set_tests_properties(devpackages devgal22v10 devatf2500 PROPERTIES SKIP_RETURN_CODE 77)
    endif()
    add_executable(runfit_test tests/runfit.c)
    target_link_libraries(runfit_test PRIVATE fusecraft_shared)
    add_test(NAME runfit
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/runfit.py"
            "$<TARGET_FILE:runfit_test>")
    set_tests_properties(runfit PROPERTIES TIMEOUT 60)
    add_test(NAME backpin
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/backpin.py"
            "$<TARGET_FILE:backpin>")
    set_tests_properties(backpin PROPERTIES TIMEOUT 60)
    add_test(NAME backpin_bounds
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/backpin_bounds.py"
            "$<TARGET_FILE:backpin>")
    add_test(NAME cbld_bounds
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/cbld_bounds.py"
            "$<TARGET_FILE:cbld>")
    set_tests_properties(backpin_bounds cbld_bounds PROPERTIES TIMEOUT 120)
    add_test(NAME fuse_plot_arithmetic
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fuse_plot_arithmetic.py"
            "$<TARGET_FILE_DIR:cupl>")
    add_test(NAME cupl_plot_bounds
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/cupl_plot_bounds.py"
            "$<TARGET_FILE_DIR:cupl>")
    add_test(NAME cupl_fusemap_bounds
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/cupl_fusemap_bounds.py"
            "$<TARGET_FILE_DIR:cupl>")
    add_test(NAME cupl_design_name
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/cupl_design_name.py"
                "$<TARGET_FILE_DIR:cupl>")
    add_test(NAME cupl_console_output
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/cupl_console_output.py"
                "$<TARGET_FILE_DIR:cupl>")
    # cupl --new-design writes the IDE's New Project files (tests/new_design)
    add_test(NAME cupl_new_design
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/new_design.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(cupl_new_design PROPERTIES TIMEOUT 120)
    # cupl --new-simulation --from-pld reads a design as the IDE's New
    # Simulation wizard does (tests/new_simulation)
    add_test(NAME cupl_new_simulation
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/new_simulation.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(cupl_new_simulation PROPERTIES TIMEOUT 120)
    set_tests_properties(fuse_plot_arithmetic cupl_plot_bounds cupl_fusemap_bounds PROPERTIES TIMEOUT 120)
    if(NOT WIN32)
        add_executable(cupl_minimize_input_test tests/cupl_minimize_input.c)
        target_link_libraries(cupl_minimize_input_test PRIVATE cupl_phases)
        target_compile_options(cupl_minimize_input_test PRIVATE ${_cli_warn_flags})
        add_test(NAME cupl_minimize_input
            COMMAND cupl_minimize_input_test "${CMAKE_CURRENT_BINARY_DIR}/share/fusecraft/fusecraft.dl")
        set_tests_properties(cupl_minimize_input PROPERTIES TIMEOUT 60)
        add_executable(cupl_library_path_errors_test tests/cupl_library_path_errors.c)
        target_link_libraries(cupl_library_path_errors_test PRIVATE cupl_phases)
        target_compile_options(cupl_library_path_errors_test PRIVATE ${_cli_warn_flags})
        add_test(NAME cupl_library_path_errors COMMAND cupl_library_path_errors_test)
        set_tests_properties(cupl_library_path_errors PROPERTIES TIMEOUT 60)
    endif()
    add_test(NAME cupl_library_path
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/cupl_library_path.py"
                "$<TARGET_FILE_DIR:cupl>")
    add_test(NAME csim_driver_errors
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_driver_errors.py"
            "$<TARGET_FILE_DIR:csim>")
    add_test(NAME csim_no_output
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_no_output.py"
                "$<TARGET_FILE_DIR:cupl>")
    add_test(NAME cli_version
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_version.py"
                "$<TARGET_FILE_DIR:cupl>")
    add_test(NAME jed_kept_on_failure
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/jed_kept_on_failure.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(jed_kept_on_failure PROPERTIES TIMEOUT 300)
    add_test(NAME csim_random
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_random.py"
                "$<TARGET_FILE_DIR:cupl>")
    add_test(NAME csim_library_bounds
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_library_bounds.py"
            "$<TARGET_FILE_DIR:csim>")
    add_test(NAME csim_device_bounds
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_device_bounds.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_driver_errors csim_library_bounds csim_device_bounds PROPERTIES TIMEOUT 120)
    add_test(NAME csim_equal_range
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_equal_range.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_equal_range PROPERTIES TIMEOUT 120)
    set(_fitter_test_sources ${FUSECRAFT_FIT150X_SOURCES})
    list(REMOVE_ITEM _fitter_test_sources "${CMAKE_CURRENT_SOURCE_DIR}/src/fit150x/main.c")
    add_library(fit150x_test_objects OBJECT ${_fitter_test_sources})
    target_link_libraries(fit150x_test_objects PRIVATE fusecraft_shared)
    target_compile_options(fit150x_test_objects PRIVATE ${_cli_warn_flags})
    if(MSVC)
        target_compile_options(fit150x_test_objects PRIVATE
            "/FI${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_test_alloc.h")
    else()
        target_compile_options(fit150x_test_objects PRIVATE
            -include "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_test_alloc.h")
    endif()
    foreach(_test IN ITEMS library domlist)
        add_executable(fit150x_${_test}_test
            tests/fit150x_${_test}.c tests/fit150x_test_support.c
            $<TARGET_OBJECTS:fit150x_test_objects>)
        target_include_directories(fit150x_${_test}_test PRIVATE src/fit150x)
        target_link_libraries(fit150x_${_test}_test PRIVATE fusecraft_shared)
        if(NOT WIN32)
            target_link_libraries(fit150x_${_test}_test PRIVATE m)
        endif()
    endforeach()
    add_test(NAME fit150x_library
        COMMAND fit150x_library_test "${CMAKE_CURRENT_BINARY_DIR}/fit150x-library-test.std")
    add_test(NAME fit150x_domlist COMMAND fit150x_domlist_test)
    add_test(NAME fit150x_tt_bounds
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_tt_bounds.py"
            "$<TARGET_FILE:fit1502>")
    add_test(NAME fit150x_strategy_equals
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_strategy_equals.py"
            "$<TARGET_FILE:fit1504>")
    add_test(NAME fit150x_quoted_paths
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_quoted_paths.py"
            "$<TARGET_FILE:fit1504>")
    set_tests_properties(fit150x_library fit150x_domlist fit150x_tt_bounds
        fit150x_strategy_equals fit150x_quoted_paths
        PROPERTIES TIMEOUT 120)
    add_test(NAME fit150x_preassign_doubling
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_preassign_doubling.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit150x_preassign_doubling PROPERTIES TIMEOUT 120)
    add_test(NAME fit150x_doubled_register
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_doubled_register.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit150x_doubled_register PROPERTIES TIMEOUT 120)
    add_test(NAME fit150x_complement
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_complement.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit150x_complement PROPERTIES TIMEOUT 120)
    add_test(NAME fit150x_active_low_oe
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_active_low_oe.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit150x_active_low_oe PROPERTIES TIMEOUT 120)
    add_test(NAME fit150x_powerup
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_powerup.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit150x_powerup PROPERTIES TIMEOUT 120)
    add_test(NAME fit150x_powerup_fallback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_powerup_fallback.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit150x_powerup_fallback PROPERTIES TIMEOUT 120)
    add_test(NAME fit150x_unread_node
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_unread_node.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit150x_unread_node PROPERTIES TIMEOUT 120)
    add_test(NAME fit150x_global_pins
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_global_pins.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit150x_global_pins PROPERTIES TIMEOUT 120)
    add_test(NAME fit150x_timing
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_timing.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit150x_timing PROPERTIES TIMEOUT 120)
    add_test(NAME fit150x_register_feedback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_register_feedback.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit150x_register_feedback PROPERTIES TIMEOUT 120)
    add_test(NAME fit150x_verilog
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_verilog.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit150x_verilog PROPERTIES TIMEOUT 300)
    add_test(NAME fit150x_foldback_off
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_foldback_off.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit150x_foldback_off PROPERTIES TIMEOUT 300)
    add_test(NAME fit150x_no_fit_time
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_no_fit_time.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit150x_no_fit_time PROPERTIES TIMEOUT 300)
    add_test(NAME fit150x_wide_complement
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_wide_complement.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit150x_wide_complement PROPERTIES TIMEOUT 600)
    add_test(NAME fit150x_builtin
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_builtin.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit150x_builtin PROPERTIES TIMEOUT 600)
    add_test(NAME fit150x_constant_controls
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_constant_controls.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit150x_constant_controls PROPERTIES TIMEOUT 120)
    add_test(NAME machfitr
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/machfitr.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(machfitr PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    add_test(NAME machfitr_lc4k
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/machfitr_lc4k.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(machfitr_lc4k PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    add_test(NAME jedsim_project_lc4k
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_project_lc4k.py"
            "$<TARGET_FILE_DIR:jedsim>")
    set_tests_properties(jedsim_project_lc4k PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77)
    add_test(NAME jedsim_project_lc4k_isplever
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_project_lc4k_isplever.py"
            "$<TARGET_FILE_DIR:jedsim>")
    set_tests_properties(jedsim_project_lc4k_isplever PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77)
    add_test(NAME max7fit
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/max7fit.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(max7fit PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)
    add_test(NAME max7fit_aeb
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/max7fit_aeb.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(max7fit_aeb PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    add_test(NAME max7fit_epm7160s
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/max7fit_epm7160s.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(max7fit_epm7160s PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    add_test(NAME max7fit_declared_input
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/max7fit_declared_input.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(max7fit_declared_input PROPERTIES TIMEOUT 600)
    add_test(NAME max7fit_numbered
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/max7fit_numbered.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(max7fit_numbered PROPERTIES TIMEOUT 600)
    add_test(NAME max7fit_refit
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/max7fit_refit.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(max7fit_refit PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)
    add_test(NAME max7fit_bdd_nodes
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/max7fit_bdd_nodes.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(max7fit_bdd_nodes PROPERTIES TIMEOUT 300)
    add_test(NAME max7fit_expander_chain
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/max7fit_expander_chain.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(max7fit_expander_chain PROPERTIES TIMEOUT 600)
    add_test(NAME max7fit_512
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/max7fit_512.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(max7fit_512 PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)
    add_test(NAME fit_complement_split
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit_complement_split.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit_complement_split PROPERTIES TIMEOUT 300)
    add_test(NAME cupl_wide_complement
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/cupl_wide_complement.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(cupl_wide_complement PROPERTIES TIMEOUT 300)
    add_test(NAME jedsim_project_max7
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_project_max7.py"
            "$<TARGET_FILE_DIR:jedsim>")
    set_tests_properties(jedsim_project_max7 PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77)
    add_test(NAME jedsim_project_quartus
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_project_quartus.py"
            "$<TARGET_FILE_DIR:jedsim>")
    set_tests_properties(jedsim_project_quartus PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77)
    add_test(NAME jedsim_project_maxplus
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_project_maxplus.py"
            "$<TARGET_FILE_DIR:jedsim>")
    set_tests_properties(jedsim_project_maxplus PROPERTIES TIMEOUT 900)
    add_test(NAME jedsim_project_isplever
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_project_isplever.py"
            "$<TARGET_FILE_DIR:jedsim>")
    set_tests_properties(jedsim_project_isplever PROPERTIES TIMEOUT 600)
    add_test(NAME jedsim_project_xepld
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_project_xepld.py"
            "$<TARGET_FILE_DIR:jedsim>")
    set_tests_properties(jedsim_project_xepld PROPERTIES TIMEOUT 600)
    add_test(NAME max7fit_fallback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/max7fit_fallback.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(max7fit_fallback PROPERTIES TIMEOUT 1800 SKIP_RETURN_CODE 77)
    add_test(NAME csim_pld_device_name
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pld_device_name.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pld_device_name PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
    add_test(NAME fit150x_edif
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_edif.py"
            "$<TARGET_FILE_DIR:cupl>")
    add_test(NAME fit150x_eqn
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_eqn.py"
            "$<TARGET_FILE_DIR:cupl>")
    add_test(NAME fit150x_eqn_extended
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_eqn.py"
            "$<TARGET_FILE_DIR:cupl>" extended)
    set_tests_properties(fit150x_eqn fit150x_eqn_extended PROPERTIES TIMEOUT 120)
    add_test(NAME fit150x_sync_controls
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_sync_controls.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(fit150x_sync_controls PROPERTIES TIMEOUT 120)
    add_test(NAME fit150x_yosys
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_yosys.py"
            "$<TARGET_FILE_DIR:cupl>" legacy
            --report "${CMAKE_CURRENT_BINARY_DIR}/test-results/yosys-legacy.json")
    add_test(NAME fit150x_edif_extended
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_edif.py"
            "$<TARGET_FILE_DIR:cupl>" extended)
    add_test(NAME fit150x_yosys_extended
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_yosys.py"
            "$<TARGET_FILE_DIR:cupl>" extended
            --report "${CMAKE_CURRENT_BINARY_DIR}/test-results/yosys-extended.json")
    set_tests_properties(fit150x_edif fit150x_yosys fit150x_edif_extended
        fit150x_yosys_extended PROPERTIES TIMEOUT 300)
    set_tests_properties(fit150x_yosys fit150x_yosys_extended PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME jedinspect_pof
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedinspect_pof.py"
                "$<TARGET_FILE:jedinspect>")
    add_test(NAME jedinspect_xepld
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedinspect_xepld.py"
                "$<TARGET_FILE:jedinspect>")
    add_test(NAME jedinspect
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedinspect.py" "$<TARGET_FILE:jedinspect>")
    add_test(NAME jededit
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jededit.py" "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(jededit PROPERTIES TIMEOUT 120)
    add_test(NAME jedcompare
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedcompare.py" "$<TARGET_FILE_DIR:jedcompare>")
    set_tests_properties(jedinspect jedcompare PROPERTIES TIMEOUT 120)
    add_test(NAME jed2svf
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jed2svf.py" "$<TARGET_FILE_DIR:jed2svf>")
    set_tests_properties(jed2svf PROPERTIES TIMEOUT 300)
    add_test(NAME jed2svf_max7
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jed2svf_max7.py" "$<TARGET_FILE_DIR:jed2svf>")
    set_tests_properties(jed2svf_max7 PROPERTIES TIMEOUT 300)
    add_test(NAME jedcompare_seq
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedcompare_seq.py" "$<TARGET_FILE_DIR:jedcompare>")
    set_tests_properties(jedcompare_seq PROPERTIES TIMEOUT 180)
    add_test(NAME jedcompare_registers
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedcompare_registers.py" "$<TARGET_FILE_DIR:jedcompare>")
    set_tests_properties(jedcompare_registers PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
    add_test(NAME jedcompare_wide
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedcompare_wide.py" "$<TARGET_FILE_DIR:jedcompare>")
    set_tests_properties(jedcompare_wide PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    add_test(NAME jedcompare_pof
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedcompare_pof.py" "$<TARGET_FILE_DIR:jedcompare>")
    set_tests_properties(jedcompare_pof PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    add_test(NAME jed2atf
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jed2atf.py" "$<TARGET_FILE_DIR:jed2atf>")
    set_tests_properties(jed2atf PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    add_test(NAME jedcompare_generic
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedcompare_generic.py" "$<TARGET_FILE_DIR:jedcompare>")
    set_tests_properties(jedcompare_generic PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
    add_test(NAME jedsim
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim.py" "$<TARGET_FILE_DIR:jedsim>")
    set_tests_properties(jedsim PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)
    find_program(GALETTE_EXECUTABLE galette)
    set(_pld_cases test_regressions test_behavior test_equations)
    if(GALETTE_EXECUTABLE)
        list(APPEND _pld_cases galette_roundtrip)
    endif()
    foreach(_case IN LISTS _pld_cases)
        add_test(NAME jed2pld_${_case}
            COMMAND "${CMAKE_COMMAND}" -E env "JED2PLD=$<TARGET_FILE:jed2pld>"
                "GALETTE=${GALETTE_EXECUTABLE}" "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/src/sim/pld/tests/${_case}.py")
        set_tests_properties(jed2pld_${_case} PROPERTIES TIMEOUT 600)
    endforeach()
    find_program(IVERILOG_EXECUTABLE iverilog)
    find_program(VVP_EXECUTABLE vvp)
    find_program(GHDL_EXECUTABLE ghdl)
    # VHDL replays prefer the bundled simulator to a GHDL on PATH.
    set(_ghdl_simulator "${GHDL_EXECUTABLE}")
    if(FUSECRAFT_GHDL_SIMULATOR)
        set(_ghdl_simulator "${FUSECRAFT_GHDL_SIMULATOR}")
    endif()
    if(FUSECRAFT_REQUIRE_EXPORT_TOOLS AND NOT
       (IVERILOG_EXECUTABLE AND VVP_EXECUTABLE AND _ghdl_simulator AND GALETTE_EXECUTABLE))
        message(FATAL_ERROR "Export tests need iverilog, vvp, ghdl and galette")
    endif()
    set(_replay_languages)
    if(IVERILOG_EXECUTABLE AND VVP_EXECUTABLE)
        list(APPEND _replay_languages verilog)
        add_test(NAME jedsim_verilog COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_hdl.py" "$<TARGET_FILE:jedsim>" verilog)
        set_tests_properties(jedsim_verilog PROPERTIES TIMEOUT 900)
    endif()
    if(_ghdl_simulator)
        list(APPEND _replay_languages vhdl)
        add_test(NAME jedsim_vhdl COMMAND "${CMAKE_COMMAND}" -E env
            "FUSECRAFT_GHDL=${_ghdl_simulator}" "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_hdl.py" "$<TARGET_FILE:jedsim>" vhdl)
        set_tests_properties(jedsim_vhdl PROPERTIES TIMEOUT 900)
    endif()
    add_test(NAME jedsim_project COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_project.py" "$<TARGET_FILE_DIR:jedsim>")
    add_test(NAME jedsim_project_pld COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_project_pld.py" "$<TARGET_FILE_DIR:jedsim>")
    set(_project_hdl_options ${_rtl_test_options})
    if(FUSECRAFT_GHDL_PREFIX)
        list(APPEND _project_hdl_options --ghdl "${FUSECRAFT_GHDL_PREFIX}/bin/ghdl${CMAKE_EXECUTABLE_SUFFIX}")
    endif()
    add_test(NAME jedsim_project_hdl COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_project_hdl.py" "$<TARGET_FILE_DIR:jedsim>"
        ${_project_hdl_options})
    set_tests_properties(jedsim_project_hdl PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
    add_test(NAME jedcompare_counted COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedcompare_counted.py" "$<TARGET_FILE:jedcompare>")
    add_test(NAME jedsim_packages COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_packages.py" "$<TARGET_FILE_DIR:jedsim>")
    add_test(NAME jedsim_pga COMMAND "${CMAKE_COMMAND}" -E env
        "FUSECRAFT_GHDL=${_ghdl_simulator}" "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_pga.py" "$<TARGET_FILE:jedsim>" ${_replay_languages})
    add_test(NAME csim_wide COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_matrix.py" "$<TARGET_FILE:csim>" --wide)
    add_test(NAME csim_matrix COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_matrix.py" "$<TARGET_FILE:csim>")
    add_test(NAME jedsim_max5000 COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_max5000.py" "$<TARGET_FILE:jedsim>")
    add_test(NAME jedsim_max5lab COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_max5lab.py" "$<TARGET_FILE:jedsim>")
    add_test(NAME jedsim_max7000 COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_max7000.py" "$<TARGET_FILE:jedsim>")
    add_test(NAME jedsim_max9000 COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_max9000.py" "$<TARGET_FILE:jedsim>")
    add_test(NAME jedsim_xepld COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_xepld.py" "$<TARGET_FILE:jedsim>")
    add_test(NAME jedsim_isplsi COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_isplsi.py" "$<TARGET_FILE:jedsim>")
    add_test(NAME jedsim_isplsi2000 COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_isplsi2000.py" "$<TARGET_FILE:jedsim>")
    add_test(NAME jedsim_cr2 COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_cr2.py" "$<TARGET_FILE:jedsim>")
    add_test(NAME jedsim_flash370 COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_flash370.py" "$<TARGET_FILE:jedsim>")
    add_test(NAME jedsim_ultra37k COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_ultra37k.py" "$<TARGET_FILE:jedsim>")
    add_test(NAME jedsim_classic COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_classic.py" "$<TARGET_FILE_DIR:jedsim>")
    add_test(NAME jedsim_matrix_formats COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_matrix_formats.py" "$<TARGET_FILE_DIR:jedsim>")
    add_test(NAME jedsim_formats COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_formats.py" "$<TARGET_FILE_DIR:jedsim>")
    # The per-device format matrix of doc/format-matrix.md must stay current,
    # and each family's accepted sources must replay.
    set(_format_matrix_args)
    if(_ghdl_simulator)
        list(APPEND _format_matrix_args --ghdl "${_ghdl_simulator}")
    endif()
    if(GALETTE_EXECUTABLE)
        list(APPEND _format_matrix_args --galette "${GALETTE_EXECUTABLE}")
    endif()
    add_test(NAME format_matrix COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/format_matrix.py" "$<TARGET_FILE_DIR:jedsim>"
        --check "${CMAKE_CURRENT_SOURCE_DIR}/doc/format-matrix.md" --replay sample
        ${_format_matrix_args})
    set_tests_properties(format_matrix PROPERTIES TIMEOUT 1800)
    add_test(NAME jedsim_strict
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_strict.py" "$<TARGET_FILE:jedsim>")
    add_test(NAME jedsim_equations
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_equations.py" "$<TARGET_FILE_DIR:jedsim>")
    set_tests_properties(jedsim_equations PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77)
    add_test(NAME jedsim_sources
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_sources.py" "$<TARGET_FILE_DIR:jedsim>")
    set_tests_properties(jedsim_sources PROPERTIES TIMEOUT 1200 SKIP_RETURN_CODE 77)
    add_test(NAME jed95_decode
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jed95_decode.py" "$<TARGET_FILE_DIR:jedsim>")
    set_tests_properties(jed95_decode PROPERTIES TIMEOUT 600)
    add_test(NAME jedsim_graph_metadata COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedsim_graph_metadata.py" "$<TARGET_FILE_DIR:jedsim>")
    set_tests_properties(jedsim_graph_metadata PROPERTIES TIMEOUT 900)
    add_test(NAME jed95_loops
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jed95_loops.py" "$<TARGET_FILE_DIR:jedsim>")
    set_tests_properties(jed95_loops PROPERTIES TIMEOUT 300)
    add_test(NAME jed4k_decode
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jed4k_decode.py" "$<TARGET_FILE_DIR:jedsim>")
    set_tests_properties(jed4k_decode PROPERTIES TIMEOUT 300)
    add_test(NAME jed150x_loops
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jed150x_loops.py" "$<TARGET_FILE_DIR:jedsim>")
    set_tests_properties(jed150x_loops PROPERTIES TIMEOUT 300)
    add_test(NAME xc95fit_jedec
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/xc95fit_jedec.py" "$<TARGET_FILE_DIR:xc95fit>")
    set_tests_properties(xc95fit_jedec PROPERTIES TIMEOUT 300)
    add_test(NAME xc95fit_map
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/xc95fit_map.py" "$<TARGET_FILE_DIR:xc95fit>")
    set_tests_properties(xc95fit_map PROPERTIES TIMEOUT 600)
    add_test(NAME xc95fit_fit
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/xc95fit_fit.py" "$<TARGET_FILE_DIR:xc95fit>")
    set_tests_properties(xc95fit_fit PROPERTIES TIMEOUT 600)
    add_test(NAME xc95fit_timing
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/xc95fit_timing.py" "$<TARGET_FILE_DIR:xc95fit>")
    set_tests_properties(xc95fit_timing PROPERTIES TIMEOUT 300)
    add_test(NAME xc95fit_verilog
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/xc95fit_verilog.py" "$<TARGET_FILE_DIR:xc95fit>")
    set_tests_properties(xc95fit_verilog PROPERTIES TIMEOUT 600)
    add_test(NAME cupl_node_numbers
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/cupl_node_numbers.py" "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(cupl_node_numbers PROPERTIES TIMEOUT 300)
    add_test(NAME pla_xor_read
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/pla_xor_read.py"
            "$<TARGET_FILE_DIR:xc95fit>")
    set_tests_properties(pla_xor_read PROPERTIES TIMEOUT 120)
    add_test(NAME cupl_xor_form
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/xor_form.py"
            "$<TARGET_FILE_DIR:cupl>" --seed 1 --count 12)
    set_tests_properties(cupl_xor_form PROPERTIES TIMEOUT 300)
    add_test(NAME seq_counts COMMAND seq_counts_test)
    add_test(NAME seq_api
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/seq_api.py" "$<TARGET_FILE_DIR:jedcompare>")
    if(NOT FUSECRAFT_BUILD_FUZZERS)
        add_test(NAME jed_readers_corpus
            COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/fuzz/corpus.py"
                    --replay "$<TARGET_FILE:jed_readers_fuzz>")
        set_tests_properties(jed_readers_corpus PROPERTIES TIMEOUT 1200)
    endif()
    set_tests_properties(seq_api PROPERTIES TIMEOUT 120)
    add_test(NAME jedcompare_options
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedcompare_options.py" "$<TARGET_FILE_DIR:jedcompare>")
    set_tests_properties(jedcompare_options PROPERTIES TIMEOUT 180)
    add_test(NAME jedcompare_latches
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedcompare_latches.py" "$<TARGET_FILE_DIR:jedcompare>")
    set_tests_properties(jedcompare_latches PROPERTIES TIMEOUT 600)
    add_test(NAME jedcompare_loops
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/jedcompare_loops.py" "$<TARGET_FILE_DIR:jedcompare>")
    set_tests_properties(jedcompare_loops PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    add_test(NAME fit1508_cbga132
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit1508_cbga132.py" "$<TARGET_FILE_DIR:jedcompare>")
    set_tests_properties(fit1508_cbga132 PROPERTIES TIMEOUT 180)
    add_test(NAME csim_150x_be
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_150x_be.py" "$<TARGET_FILE_DIR:jedcompare>")
    set_tests_properties(csim_150x_be PROPERTIES TIMEOUT 180)
    add_test(NAME fit150x_be
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fit150x_be.py" "$<TARGET_FILE_DIR:jedcompare>")
    set_tests_properties(fit150x_be PROPERTIES TIMEOUT 180)
    if(NOT FUSECRAFT_REQUIRE_TEST_DATA)
        set_tests_properties(jedcompare PROPERTIES SKIP_RETURN_CODE 77)
        set_tests_properties(jedcompare_seq PROPERTIES SKIP_RETURN_CODE 77)
        set_tests_properties(seq_api jedcompare_options PROPERTIES SKIP_RETURN_CODE 77)
    endif()
    add_test(
        NAME csim_jed
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_jed.py" --bin-dir "$<TARGET_FILE_DIR:csim>"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_test(NAME csim_gal24
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_gal24.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_gal24 PROPERTIES TIMEOUT 120)

    add_test(NAME csim_atf_jed
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_atf_jed.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_atf_jed PROPERTIES TIMEOUT 600)
    add_test(NAME csim_gal16z8_tc
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_gal16z8_tc.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_gal16z8_tc PROPERTIES TIMEOUT 120)
    add_test(NAME csim_v8_power
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_v8_power.py"
                "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_v8_power PROPERTIES TIMEOUT 180)
    add_test(NAME csim_pal19_latches
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal19_latches.py"
                "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_pal19_latches PROPERTIES TIMEOUT 180)
    add_test(NAME csim_latch_unknown
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_latch_unknown.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_latch_unknown PROPERTIES TIMEOUT 120)
    add_test(NAME csim_toggle_latch
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_toggle_latch.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_toggle_latch PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    add_test(NAME csim_latch_powerup
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_latch_powerup.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_latch_powerup PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    add_test(NAME csim_ecl_g8_gate
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ecl_g8_gate.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_ecl_g8_gate PROPERTIES TIMEOUT 180)
    add_test(NAME csim_ecl_latch_enable
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ecl_latch_enable.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_ecl_latch_enable PROPERTIES TIMEOUT 60)
    add_test(NAME csim_v8h_latch
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_v8h_latch.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_v8h_latch PROPERTIES TIMEOUT 60)
    add_test(NAME csim_io_latch_settle
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_io_latch_settle.py"
                "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_io_latch_settle PROPERTIES TIMEOUT 120)
    add_test(NAME csim_atv5000_aliases
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_atv5000_aliases.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_atv5000_aliases PROPERTIES TIMEOUT 300)
    add_test(NAME csim_atv5000_latch
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_atv5000_latch.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_atv5000_latch PROPERTIES TIMEOUT 120)
    add_test(NAME csim_atv5000_latch_startup
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_atv5000_latch_startup.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_atv5000_latch_startup PROPERTIES TIMEOUT 300)
    add_test(NAME csim_atv5000_latched_output
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_atv5000_latched_output.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_atv5000_latched_output PROPERTIES TIMEOUT 120)
    add_test(NAME csim_gal_vp8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_gal_vp8.py"
                "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_gal_vp8 PROPERTIES TIMEOUT 600)
    add_test(NAME csim_vp8_buffers
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_vp8_buffers.py"
                "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_vp8_buffers PROPERTIES TIMEOUT 300)
    add_test(NAME csim_v8h_jed
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_v8h_jed.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_v8h_jed PROPERTIES TIMEOUT 120)
    add_test(NAME devatfrevisions
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devatfrevisions.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devatfrevisions PROPERTIES TIMEOUT 600)

    add_test(NAME csim_750_extensions
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_750_extensions.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_750_extensions PROPERTIES TIMEOUT 600)
    add_test(NAME csim_750_power
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_750_power.py"
                "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_750_power PROPERTIES TIMEOUT 180)
    add_test(NAME csim_atf750_alias
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_atf750_alias.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_atf750_alias PROPERTIES TIMEOUT 180)
    add_test(NAME peel18_feedback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/peel18_feedback.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(peel18_feedback PROPERTIES TIMEOUT 120)
    add_test(NAME csim_gal20x_powerup
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_gal20x_powerup.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_gal20x_powerup PROPERTIES TIMEOUT 120)
    add_test(NAME csim_pal20x
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal20x.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal20x PROPERTIES TIMEOUT 300)
    add_test(NAME devpal20x
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal20x.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpal20x PROPERTIES TIMEOUT 300)
    add_test(NAME pal32vx10lcc_feedback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/pal32vx10lcc_feedback.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(pal32vx10lcc_feedback PROPERTIES TIMEOUT 180)
    # The longest test: CI took up to 430 s on Linux and 710 s on macOS
    # for both packages, and once more than 900 s on a slow macOS runner.
    # One test per package, started first (COST) so that it does not end
    # the run alone.
    foreach(_package dip lcc)
        add_test(NAME csim_pal32vx10_${_package}
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal32vx10.py"
                    "$<TARGET_FILE_DIR:cupl>" ${_package})
        set_tests_properties(csim_pal32vx10_${_package} PROPERTIES TIMEOUT 900 COST 1000)
    endforeach()

    add_test(NAME csim_pal22rx8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal22rx8.py"
                "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_pal22rx8 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_gal20x
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_gal20x.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_gal20x PROPERTIES TIMEOUT 120)

    add_test(NAME csim_hidden_d_polarity
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_hidden_d_polarity.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_hidden_d_polarity PROPERTIES TIMEOUT 120)
    add_test(NAME csim_explicit_feedback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_explicit_feedback.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_explicit_feedback PROPERTIES TIMEOUT 120)
    add_test(NAME csim_feedback_order
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_feedback_order.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_feedback_order PROPERTIES TIMEOUT 90)
    add_test(NAME automatic_minimize
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/automatic_minimize.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(automatic_minimize PROPERTIES TIMEOUT 120)
    add_test(NAME demorgan_storage
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/demorgan_storage.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(demorgan_storage PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pal18g8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal18g8.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal18g8 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pal20g10
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal20g10.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal20g10 PROPERTIES TIMEOUT 600)
    add_test(NAME csim_plc18
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_plc18.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_plc18 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_plc_v8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_plc_v8.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_plc_v8 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pal19
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal19.py"
                "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_pal19 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_m16v8
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_m16v8.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_m16v8 PROPERTIES TIMEOUT 300)
    add_test(NAME devdecode_m16
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecode_m16.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devdecode_m16 PROPERTIES TIMEOUT 180)
    add_test(NAME devdecode_pal_v
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devdecode_pal_v.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devdecode_pal_v PROPERTIES TIMEOUT 180)
    add_test(NAME csim_pal18n8_abs_feedback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal18n8_abs_feedback.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(csim_pal18n8_abs_feedback PROPERTIES TIMEOUT 120)
    add_test(NAME csim_peel
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_peel.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_peel PROPERTIES TIMEOUT 180)
    add_test(NAME csim_pal22vp10_feedback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal22vp10_feedback.py"
                "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_pal22vp10_feedback PROPERTIES TIMEOUT 180)
    add_test(NAME pal22vp10_register_feedback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/pal22vp10_register_feedback.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(pal22vp10_register_feedback PROPERTIES TIMEOUT 180)
    add_test(NAME pal22vp10_feedback_usage
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/pal22vp10_feedback_usage.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(pal22vp10_feedback_usage PROPERTIES TIMEOUT 180)
    add_test(NAME csim_pal18
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal18.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal18 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_dedicated_pal
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_dedicated_pal.py"
                "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_dedicated_pal PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pal20xrp
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal20xrp.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal20xrp PROPERTIES TIMEOUT 300)
    add_test(NAME devpal20xrp
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/devpal20xrp.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(devpal20xrp PROPERTIES TIMEOUT 300)
    add_test(NAME csim_fixed_pal
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_fixed_pal.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_fixed_pal PROPERTIES TIMEOUT 300)
    add_test(NAME csim_ecl_output_gate
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_ecl_output_gate.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(csim_ecl_output_gate PROPERTIES TIMEOUT 180)
    add_test(NAME csim_pal_ecl
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal_ecl.py"
                "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_pal_ecl PROPERTIES TIMEOUT 600)
    add_test(NAME csim_pal_wide
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal_wide.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(csim_pal_wide PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pal24
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal24.py"
                "${CMAKE_BINARY_DIR}/bin")
    set_tests_properties(csim_pal24 PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pal_steering
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal_steering.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal_steering PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pal_sharing
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal_sharing.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal_sharing PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pal26
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal26.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal26 PROPERTIES TIMEOUT 180)
    add_test(NAME csim_pal26_clock
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pal26_clock.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pal26_clock PROPERTIES TIMEOUT 300)
    add_test(NAME csim_pin_keeper
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_pin_keeper.py"
            "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_pin_keeper PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    add_test(NAME csim_gal26
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_gal26.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_gal26 PROPERTIES TIMEOUT 120)

    add_test(NAME atv5000_bus
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/atv5000_bus.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(atv5000_bus PROPERTIES TIMEOUT 600)
    add_test(NAME atv5000_primary
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/atv5000_primary.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(atv5000_primary PROPERTIES TIMEOUT 600)
    add_test(NAME atv5000_shared_sums
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/atv5000_shared_sums.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(atv5000_shared_sums PROPERTIES TIMEOUT 300)
    add_test(NAME csim_atv5000
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_atv5000.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_atv5000 PROPERTIES TIMEOUT 1800)

    add_test(NAME csim_750_feedback
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_750_feedback.py"
                "$<TARGET_FILE_DIR:cupl>")
    set_tests_properties(csim_750_feedback PROPERTIES TIMEOUT 600)
    foreach(_mode IN ITEMS legacy extended)
        add_test(NAME csim_150x_jed_${_mode}
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_150x_jed.py"
                "$<TARGET_FILE_DIR:csim>" ${_mode})
        set_tests_properties(csim_150x_jed_${_mode} PROPERTIES TIMEOUT 300)
    endforeach()
    add_test(NAME csim_150x_preload
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_150x_preload.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_150x_preload PROPERTIES TIMEOUT 300)
    add_test(NAME atf750c_mapping
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/atf750c_mapping.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(atf750c_mapping PROPERTIES TIMEOUT 600)
    add_test(NAME csim_v8h_reset
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/csim_v8h_reset.py"
            "$<TARGET_FILE_DIR:csim>")
    set_tests_properties(csim_v8h_reset PROPERTIES TIMEOUT 60)
    if(NOT FUSECRAFT_REQUIRE_TEST_DATA)
        set_tests_properties(csim_jed csim_atf_jed atf750c_mapping PROPERTIES SKIP_RETURN_CODE 77)
    endif()
    file(GLOB _defect_cases CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/defects/*.json")
    foreach(_case IN LISTS _defect_cases)
        get_filename_component(_name "${_case}" NAME_WE)
        add_test(NAME "defect_${_name}"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/defects.py"
                "${_case}" --bin-dir "$<TARGET_FILE_DIR:cupl>")
        set_tests_properties("defect_${_name}" PROPERTIES TIMEOUT 120)
        if(NOT FUSECRAFT_REQUIRE_TEST_DATA)
            set_tests_properties("defect_${_name}" PROPERTIES SKIP_RETURN_CODE 77)
        endif()
    endforeach()
endif()

# Install rules
if(MSVC)
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION "${CMAKE_INSTALL_BINDIR}")
    include(InstallRequiredSystemLibraries)
endif()
set(_install_targets cupl csim cbld backpin cfitr jedinspect jededit jedcompare jedsim jed2atf jed2pld jed2svf
    ${FUSECRAFT_FIT150X_PROGRAMS}
    xc95fit max7fit ${FUSECRAFT_MACHFITR_PROGRAMS})
if(TARGET fusecraft)
    list(APPEND _install_targets fusecraft)
endif()

install(TARGETS ${_install_targets}
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)
install(FILES doc/jed-tools.md doc/device-language.md doc/device-implementation.md
    DESTINATION "${CMAKE_INSTALL_DOCDIR}")

# Nothing is installed from share/fusecraft of the source tree: that is where
# wincupl-extract-data puts the WinCUPL files the regression tests compare
# against, and they are not FuseCraft's to distribute.  Each file of the
# installed share/fusecraft has its own install() rule instead: fusecraft.dl,
# fusecraft.cat, the Verilog cell libraries, the help pages (doc/help), the
# third-party notices (licenses) and the Icarus, Yosys and GHDL trees
# (cmake/icarus.cmake, yosys.cmake, ghdl.cmake).
# tests/package_contents.py installs the build and checks the result.
