# Browser tools reuse the CLI entry points, phases and generated device data.
# Each invocation owns its own module and virtual filesystem.
set_target_properties(fit1502 PROPERTIES OUTPUT_NAME "fit150x")
set(_wasm_tools cupl csim jedcompare fit1502 xc95fit ${FUSECRAFT_MACHFITR_PROGRAMS})
set(_wasm_fitters "\"fit150x\", \"xc95fit\"")
if(TARGET machfitr)
    # The fitter reports invalid designs with C++ exceptions. Keep those
    # catches active in WebAssembly, just as in the native executable.
    target_compile_options(machxl_frontend PRIVATE -fexceptions)
    target_compile_options(machfitr PRIVATE -fexceptions)
    target_link_options(machfitr PRIVATE -fexceptions)
    string(APPEND _wasm_fitters ", \"machfitr\"")
endif()
foreach(_tool IN LISTS _wasm_tools)
    set_target_properties(${_tool} PROPERTIES SUFFIX ".mjs")
    target_link_options(${_tool} PRIVATE
        "-sMODULARIZE=1"
        "-sEXPORT_ES6=1"
        "-sENVIRONMENT=web,worker,node"
        "-sINVOKE_RUN=0"
        "-sEXIT_RUNTIME=1"
        "-sALLOW_MEMORY_GROWTH=1"
        "-sSTACK_SIZE=8388608"
        "-sFORCE_FILESYSTEM=1"
        "-sEXPORTED_RUNTIME_METHODS=FS,ENV,callMain"
        "-sDYNAMIC_EXECUTION=0"
    )
endforeach()

# One fitter module serves all three devices through the existing -dev option.
foreach(_tool IN ITEMS cbld jedinspect jededit jedsim jed2atf jed2pld jed2svf backpin cfitr
        fit1504 fit1508)
    set_target_properties(${_tool} PROPERTIES EXCLUDE_FROM_ALL TRUE)
endforeach()

set(_wasm_runtime "${CMAKE_CURRENT_SOURCE_DIR}/src/webcupl/wasm")
include("${CMAKE_SOURCE_DIR}/cmake/icarus_wasm.cmake")
include("${CMAKE_SOURCE_DIR}/cmake/ghdl_wasm.cmake")
add_custom_command(OUTPUT "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/yosys/manifest.json"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/build_yosys_wasm.py"
        --output "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/yosys"
    DEPENDS "${CMAKE_SOURCE_DIR}/tools/build_yosys_wasm.py"
    COMMENT "Staging the browser Verilog synthesis engine"
    VERBATIM)
add_custom_target(yosys_wasm_stage
    DEPENDS "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/yosys/manifest.json")
configure_file("${_wasm_runtime}/fitters.mjs.in"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/fitters.mjs" @ONLY)
configure_file("${EMSCRIPTEN_ROOT_PATH}/LICENSE"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Emscripten-LICENSE.txt" COPYONLY)
configure_file("${CMAKE_SOURCE_DIR}/LICENSE"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/LICENSE" COPYONLY)
configure_file("${CMAKE_SOURCE_DIR}/third_party/espresso/COPYRIGHT"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Espresso-COPYRIGHT.txt" COPYONLY)
configure_file("${CMAKE_SOURCE_DIR}/third_party/prjcombine/LICENSE-0BSD.txt"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/prjcombine-LICENSE.txt" COPYONLY)
configure_file("${CMAKE_SOURCE_DIR}/third_party/re4k/LICENSE-MIT.txt"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/re4k-LICENSE.txt" COPYONLY)
set(_wasm_fitter_files)
if(TARGET machfitr)
    configure_file("${CMAKE_SOURCE_DIR}/third_party/openmachxl/LICENSE"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/OpenMACHXL-LICENSE.txt" COPYONLY)
    configure_file("${CMAKE_SOURCE_DIR}/third_party/openmachxl/third_party/espresso/COPYRIGHT"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/OpenMACHXL-Espresso-COPYRIGHT.txt" COPYONLY)
    list(APPEND _wasm_fitter_files
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/machfitr.mjs"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/machfitr.wasm"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/OpenMACHXL-LICENSE.txt"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/OpenMACHXL-Espresso-COPYRIGHT.txt")
endif()
add_custom_target(webcupl_wasm ALL
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${FUSECRAFT_MERGED_DL}" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/fusecraft.dl"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${_wasm_runtime}/run.mjs" "${_wasm_runtime}/worker.mjs" "${_wasm_runtime}/timing.mjs"
        "${_wasm_runtime}/verilog.mjs" "${_wasm_runtime}/verilog_project.mjs"
        "${_wasm_runtime}/vhdl.mjs"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
    DEPENDS ${_wasm_tools} fusecraft_dl icarus_wasm_stage yosys_wasm_stage ghdl_wasm_stage
    COMMENT "Staging the WebAssembly tools and device library"
    VERBATIM
)

set(FUSECRAFT_NATIVE_BIN_DIR "" CACHE PATH "Native tools for WebAssembly parity tests")
if(FUSECRAFT_NATIVE_BIN_DIR)
    find_program(FUSECRAFT_NODE_EXECUTABLE NAMES node REQUIRED)
    enable_testing()
    add_test(NAME wasm_parity COMMAND "${FUSECRAFT_NODE_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm_parity.mjs"
        "${FUSECRAFT_NATIVE_BIN_DIR}" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
    set_tests_properties(wasm_parity PROPERTIES TIMEOUT 120)
    add_test(NAME icarus_wasm COMMAND "${FUSECRAFT_NODE_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tests/icarus_wasm.mjs" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
    set_tests_properties(icarus_wasm PROPERTIES TIMEOUT 60)
    add_test(NAME vhdl_wasm COMMAND "${FUSECRAFT_NODE_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tests/webcupl_vhdl_wasm.mjs" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
    set_tests_properties(vhdl_wasm PROPERTIES TIMEOUT 180)
    add_test(NAME webcupl_offline COMMAND "${FUSECRAFT_NODE_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/webcupl_offline.mjs")
    add_test(NAME webcupl_site COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/webcupl_site.py")
    add_test(NAME webcupl_directory_storage COMMAND "${FUSECRAFT_NODE_EXECUTABLE}"
        --experimental-strip-types "${CMAKE_CURRENT_SOURCE_DIR}/tests/webcupl_directory_storage.ts")
    set_tests_properties(webcupl_offline webcupl_site webcupl_directory_storage
        PROPERTIES TIMEOUT 60)
endif()

install(FILES
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/cupl.mjs"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/cupl.wasm"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/csim.mjs"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/csim.wasm"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/jedcompare.mjs"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/jedcompare.wasm"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/fit150x.mjs"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/fit150x.wasm"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/xc95fit.mjs"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/xc95fit.wasm"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Emscripten-LICENSE.txt"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Espresso-COPYRIGHT.txt"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/prjcombine-LICENSE.txt"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/re4k-LICENSE.txt"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/LICENSE"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/fitters.mjs"
    ${_wasm_fitter_files}
    "${_wasm_runtime}/run.mjs" "${_wasm_runtime}/worker.mjs"
    "${_wasm_runtime}/verilog.mjs" "${_wasm_runtime}/verilog_project.mjs"
    "${_wasm_runtime}/vhdl.mjs"
    "${FUSECRAFT_MERGED_DL}"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/fusecraft/wasm")
install(DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/yosys/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/fusecraft/wasm/yosys")

option(FUSECRAFT_BUILD_WEB_STATIC "Build the static FuseCraft Web application" OFF)
if(FUSECRAFT_BUILD_WEB_STATIC)
    include("${CMAKE_SOURCE_DIR}/cmake/npm.cmake")
    set(_frontend "${CMAKE_SOURCE_DIR}/src/webcupl/frontend")
    set(_site "${CMAKE_BINARY_DIR}/site")
    add_custom_command(OUTPUT "${_frontend}/node_modules/.webcupl-installed"
        COMMAND "${CMAKE_COMMAND}" -E env -- "${WEB_CUPL_NPM}" ci --no-audit --no-fund
        COMMAND "${CMAKE_COMMAND}" -E touch "${_frontend}/node_modules/.webcupl-installed"
        WORKING_DIRECTORY "${_frontend}"
        DEPENDS "${_frontend}/package.json" "${_frontend}/package-lock.json"
        VERBATIM)
    add_custom_target(webcupl_static ALL
        COMMAND "${CMAKE_COMMAND}" -E env -- "${WEB_CUPL_NPM}" run build -- --mode browser --outDir "${_site}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/webcupl_assets.py"
            --tools "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}" "${_site}/wasm"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/webcupl_assets.py"
            "${FUSECRAFT_MERGED_DL}" "${_site}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/src/webcupl/resources.py"
            "${_site}" "${CMAKE_SOURCE_DIR}/doc/help/examples" -
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/webcupl_assets.py"
            --offline "${_site}"
        DEPENDS webcupl_wasm "${_frontend}/node_modules/.webcupl-installed"
        WORKING_DIRECTORY "${_frontend}"
        COMMENT "Building the static FuseCraft Web application"
        VERBATIM)
    install(DIRECTORY "${_site}/" DESTINATION "${CMAKE_INSTALL_DATADIR}/fusecraft/web")
endif()
