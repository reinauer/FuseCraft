# Keep VHDL analysis/synthesis in its own worker runtime and filesystem.
set(FUSECRAFT_GHDL_WASM_DIR "" CACHE PATH "Prebuilt GHDL browser runtime and source materials")
set(_ghdl_names ghdl.js ghdl-core.js ghdl-core.wasm ghdl-core.data package.json
    manifest.json LICENSES.txt sources/ghdl-6.1.0-sources.tar.gz)
if(FUSECRAFT_GHDL_WASM_DIR)
    set(_ghdl_dir "${FUSECRAFT_GHDL_WASM_DIR}")
    foreach(_file IN LISTS _ghdl_names)
        if(NOT EXISTS "${_ghdl_dir}/${_file}")
            message(FATAL_ERROR "Incomplete GHDL browser bundle: ${_ghdl_dir}/${_file}")
        endif()
    endforeach()
    add_custom_target(ghdl_wasm)
else()
    set(_ghdl_dir "${CMAKE_BINARY_DIR}/ghdl-wasm/dist")
    set(_ghdl_outputs)
    foreach(_file IN LISTS _ghdl_names)
        list(APPEND _ghdl_outputs "${_ghdl_dir}/${_file}")
    endforeach()
    file(GLOB_RECURSE _ghdl_adapters CONFIGURE_DEPENDS
        "${CMAKE_SOURCE_DIR}/packaging/ghdl/*")
    add_custom_command(OUTPUT ${_ghdl_outputs}
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/build_ghdl_wasm.py"
            --work "${CMAKE_BINARY_DIR}/ghdl-wasm" --output "${_ghdl_dir}" --jobs 3
        DEPENDS tools/build_ghdl_wasm.py tools/ghdl_source.py ${_ghdl_adapters}
        COMMENT "Building GHDL for browser VHDL synthesis"
        VERBATIM)
    add_custom_target(ghdl_wasm DEPENDS ${_ghdl_outputs})
endif()
add_custom_target(ghdl_wasm_stage
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${_ghdl_dir}" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/ghdl"
    DEPENDS ghdl_wasm
    COMMENT "Staging browser VHDL synthesis and source materials"
    VERBATIM)
install(DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/ghdl/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/fusecraft/wasm/ghdl")
