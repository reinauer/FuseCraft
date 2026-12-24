# Prebuilt modules can be supplied for iterative application builds. Otherwise
# build pinned upstream sources and carry those sources alongside the modules.
set(FUSECRAFT_ICARUS_WASM_DIR "" CACHE PATH "Prebuilt Icarus browser modules and source materials")
set(_icarus_names icarus-ivlpp.mjs icarus-ivlpp.wasm icarus-ivl.mjs icarus-ivl.wasm
    icarus-vvp.mjs icarus-vvp.wasm iverilog-v13_0-sources.tar.gz source-manifest.json
    licenses/COPYING licenses/COPYING.lesser)
if(FUSECRAFT_ICARUS_WASM_DIR)
    set(_icarus_dir "${FUSECRAFT_ICARUS_WASM_DIR}")
    foreach(_file IN LISTS _icarus_names)
        if(NOT EXISTS "${_icarus_dir}/${_file}")
            message(FATAL_ERROR "Incomplete Icarus browser bundle: ${_icarus_dir}/${_file}")
        endif()
    endforeach()
    add_custom_target(icarus_wasm)
else()
    set(_icarus_dir "${CMAKE_BINARY_DIR}/icarus-wasm/dist")
    set(_icarus_outputs)
    foreach(_file IN LISTS _icarus_names)
        list(APPEND _icarus_outputs "${_icarus_dir}/${_file}")
    endforeach()
    add_custom_command(OUTPUT ${_icarus_outputs}
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/build_icarus_wasm.py"
            --work "${CMAKE_BINARY_DIR}/icarus-wasm" --output "${_icarus_dir}"
            --emscripten "${EMSCRIPTEN_ROOT_PATH}" --jobs 3
        DEPENDS tools/build_icarus_wasm.py tools/icarus_source.py
            packaging/icarus/wasm.patch packaging/icarus/README.md
        COMMENT "Building Icarus for browser timing simulation"
        VERBATIM)
    add_custom_target(icarus_wasm DEPENDS ${_icarus_outputs})
endif()
set(_icarus_files)
foreach(_file IN ITEMS icarus-ivlpp.mjs icarus-ivlpp.wasm icarus-ivl.mjs icarus-ivl.wasm
        icarus-vvp.mjs icarus-vvp.wasm iverilog-v13_0-sources.tar.gz)
    list(APPEND _icarus_files "${_icarus_dir}/${_file}")
endforeach()
# machfitr writes ispMACH 4000 netlists of the cells of lc4k_cells.v.
set(_lc4k_cell_copy)
set(_lc4k_cell_install)
if(TARGET machfitr AND MACHXL_LC4K_CELLS)
    set(_lc4k_cell_copy COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${MACHXL_LC4K_CELLS}"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lc4k_cells.v")
    set(_lc4k_cell_install "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lc4k_cells.v")
endif()
add_custom_target(icarus_wasm_stage
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${_icarus_files}
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_icarus_dir}/licenses/COPYING"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Icarus-COPYING.txt"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_icarus_dir}/licenses/COPYING.lesser"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Icarus-COPYING.lesser.txt"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_icarus_dir}/source-manifest.json"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Icarus-source-manifest.json"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${FUSECRAFT_FIT150X_CELLS}"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/atf150x_cells.v"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${FUSECRAFT_XC95FIT_CELLS}"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/xc95xl_cells.v"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${FUSECRAFT_TIMING_CHECKS}"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/fusecraft_timing_checks.v"
    ${_lc4k_cell_copy}
    DEPENDS icarus_wasm
    VERBATIM)
install(FILES ${_icarus_files}
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Icarus-COPYING.txt"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Icarus-COPYING.lesser.txt"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Icarus-source-manifest.json"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/atf150x_cells.v"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/xc95xl_cells.v"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/fusecraft_timing_checks.v"
    ${_lc4k_cell_install}
    "${CMAKE_SOURCE_DIR}/src/webcupl/wasm/timing.mjs"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/fusecraft/wasm")
