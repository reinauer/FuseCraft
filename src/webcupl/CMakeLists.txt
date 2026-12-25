# SPDX-License-Identifier: BSD-2-Clause
enable_language(CXX)
find_package(Qt6 REQUIRED COMPONENTS Core Network Gui)
include("${CMAKE_SOURCE_DIR}/cmake/npm.cmake")
find_program(WEB_CUPL_NODE node REQUIRED)

set(_frontend "${CMAKE_CURRENT_SOURCE_DIR}/frontend")
set(_assets "${CMAKE_CURRENT_BINARY_DIR}/assets")
file(GLOB_RECURSE _web_sources CONFIGURE_DEPENDS "${_frontend}/src/*")
add_custom_command(
    OUTPUT "${_frontend}/node_modules/.webcupl-installed"
    COMMAND "${CMAKE_COMMAND}" -E env -- "${WEB_CUPL_NPM}" ci --no-audit --no-fund
    COMMAND "${CMAKE_COMMAND}" -E touch "${_frontend}/node_modules/.webcupl-installed"
    WORKING_DIRECTORY "${_frontend}"
    DEPENDS "${_frontend}/package.json" "${_frontend}/package-lock.json"
    COMMENT "Installing FuseCraft Web frontend build dependencies"
    VERBATIM)
add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/web_assets.cpp"
    COMMAND "${CMAKE_COMMAND}" -E env -- "${WEB_CUPL_NPM}" run build -- --outDir "${_assets}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/resources.py"
        "${_assets}" "${CMAKE_SOURCE_DIR}/doc/help/examples"
        "${CMAKE_CURRENT_BINARY_DIR}/web_assets.qrc"
    COMMAND Qt6::rcc --name web_assets --output
        "${CMAKE_CURRENT_BINARY_DIR}/web_assets.cpp"
        "${CMAKE_CURRENT_BINARY_DIR}/web_assets.qrc"
    WORKING_DIRECTORY "${_frontend}"
    DEPENDS ${_web_sources} "${_frontend}/index.html"
        "${_frontend}/tsconfig.json" "${_frontend}/vite.config.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/wasm/verilog_project.mjs"
        "${CMAKE_CURRENT_SOURCE_DIR}/wasm/verilog_project.d.mts"
        "${CMAKE_SOURCE_DIR}/CMakeLists.txt"
        "${CMAKE_SOURCE_DIR}/src/gui/common/about/background@2x.png"
        "${CMAKE_SOURCE_DIR}/src/gui/common/icons/png/fusecraft-256.png"
        "${_frontend}/node_modules/.webcupl-installed" resources.py
        "${CMAKE_SOURCE_DIR}/doc/help/examples/counter.pld"
        "${CMAKE_SOURCE_DIR}/doc/help/examples/counter.si"
        "${CMAKE_SOURCE_DIR}/doc/help/examples/verilog_counter.v"
        "${CMAKE_SOURCE_DIR}/doc/help/examples/verilog_counter.pins"
        "${CMAKE_SOURCE_DIR}/doc/help/examples/verilog_counter.rtl.json"
        "${CMAKE_SOURCE_DIR}/doc/help/examples/verilog_counter.si"
    COMMENT "Building and embedding the FuseCraft Web interface"
    VERBATIM)
add_executable(fusecraft-web server.cpp "${CMAKE_CURRENT_BINARY_DIR}/web_assets.cpp"
    ../gui/waveform/SimDocument.cpp ../gui/common/line_endings.cpp
    ../gui/common/timing_stimulus.cpp ../gui/common/timing_runner.cpp
    ../gui/common/vcd_document.cpp
    ../gui/common/project_write.cpp ../gui/common/user_name.cpp
    ../gui/fusecraft/error_catalog.cpp ../gui/fusecraft/device_library.cpp
    ../gui/fusecraft/verilog_project.cpp ../shared/newdesign.c)
# device_library.cpp reads pin roles with src/shared/newdesign.c
target_include_directories(fusecraft-web PRIVATE "${CMAKE_SOURCE_DIR}/src/shared")
target_compile_features(fusecraft-web PRIVATE cxx_std_17)
set_target_properties(fusecraft-web PROPERTIES AUTOMOC ON)
target_compile_definitions(fusecraft-web PRIVATE QT_NO_KEYWORDS)
target_compile_options(fusecraft-web PRIVATE ${_cli_warn_flags})
target_link_libraries(fusecraft-web PRIVATE Qt6::Core Qt6::Network Qt6::Gui)
if(WIN32)
    # the account's display name for the designer of new designs (user_name.cpp)
    target_link_libraries(fusecraft-web PRIVATE secur32 netapi32)
endif()
add_dependencies(fusecraft-web cupl csim jedcompare xc95fit ${FUSECRAFT_MACHFITR_PROGRAMS}
    ${FUSECRAFT_FIT150X_PROGRAMS} fusecraft_data)
if(TARGET fusecraft_icarus)
    add_dependencies(fusecraft-web fusecraft_icarus)
endif()
install(TARGETS fusecraft-web RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
add_test(NAME webcupl_api COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/tests/webcupl_api.py" "$<TARGET_FILE:fusecraft-web>")
set_tests_properties(webcupl_api PROPERTIES TIMEOUT 60)
if(FUSECRAFT_ICARUS_PREFIX)
    add_test(NAME webcupl_timing_api COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tests/webcupl_timing_api.py" "$<TARGET_FILE:fusecraft-web>")
    set_tests_properties(webcupl_timing_api PROPERTIES TIMEOUT 180)
endif()
if(FUSECRAFT_ICARUS_PREFIX AND FUSECRAFT_YOSYS_PREFIX)
    add_test(NAME webcupl_verilog_api COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tests/webcupl_verilog_api.py" "$<TARGET_FILE:fusecraft-web>")
    set_tests_properties(webcupl_verilog_api PROPERTIES TIMEOUT 180)
endif()
if(FUSECRAFT_GHDL_PREFIX AND FUSECRAFT_YOSYS_PREFIX)
    add_test(NAME webcupl_vhdl_api COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tests/webcupl_vhdl_api.py" "$<TARGET_FILE:fusecraft-web>")
    set_tests_properties(webcupl_vhdl_api PROPERTIES TIMEOUT 180)
endif()
add_test(NAME webcupl_process_tree COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/tests/webcupl_process_tree.py" "$<TARGET_FILE:fusecraft-web>"
    "$<TARGET_FILE:webcupl_process_fixture>")
add_executable(webcupl_process_fixture "${CMAKE_SOURCE_DIR}/tests/webcupl_process_fixture.cpp")
target_compile_features(webcupl_process_fixture PRIVATE cxx_std_17)
target_link_libraries(webcupl_process_fixture PRIVATE Qt6::Core)
set_tests_properties(webcupl_process_tree PROPERTIES TIMEOUT 60)
add_test(NAME webcupl_backend COMMAND "${WEB_CUPL_NODE}" --experimental-strip-types
    "${CMAKE_SOURCE_DIR}/tests/webcupl_backend.ts" "$<TARGET_FILE:fusecraft-web>")
set_tests_properties(webcupl_backend PROPERTIES TIMEOUT 60)
add_test(NAME webcupl_artifacts COMMAND "${WEB_CUPL_NODE}" --experimental-strip-types
    "${CMAKE_SOURCE_DIR}/tests/webcupl_artifacts.ts" "$<TARGET_FILE:fusecraft-web>")
add_test(NAME webcupl_timing COMMAND "${WEB_CUPL_NODE}" --experimental-strip-types
    "${CMAKE_SOURCE_DIR}/tests/webcupl_timing.ts")
add_test(NAME webcupl_vcd COMMAND "${WEB_CUPL_NODE}" --experimental-strip-types
    "${CMAKE_SOURCE_DIR}/tests/webcupl_vcd.ts")
# Needs the frontend's node_modules (Monaco's Monarch lexer), which the
# fusecraft-web target installs.
add_test(NAME webcupl_editor_languages COMMAND "${WEB_CUPL_NODE}" --experimental-strip-types
    "${CMAKE_SOURCE_DIR}/tests/webcupl_editor_languages.ts")
add_test(NAME webcupl_timing_diagnostics COMMAND "${WEB_CUPL_NODE}" --experimental-strip-types
    "${CMAKE_SOURCE_DIR}/tests/webcupl_timing_diagnostics.ts")
add_test(NAME webcupl_timing_stimulus COMMAND "${WEB_CUPL_NODE}" --experimental-strip-types
    "${CMAKE_SOURCE_DIR}/tests/webcupl_timing_stimulus.ts")
set_tests_properties(webcupl_artifacts PROPERTIES TIMEOUT 60)
add_test(NAME webcupl_browser_storage COMMAND "${WEB_CUPL_NODE}" --experimental-strip-types
    "${CMAKE_SOURCE_DIR}/tests/webcupl_browser_storage.ts")
set_tests_properties(webcupl_browser_storage PROPERTIES TIMEOUT 60)
add_test(NAME webcupl_browser_backend COMMAND "${WEB_CUPL_NODE}" --experimental-strip-types
    "${CMAKE_SOURCE_DIR}/tests/webcupl_browser_backend.ts")
set_tests_properties(webcupl_browser_backend PROPERTIES TIMEOUT 60)
add_test(NAME webcupl_directory_storage COMMAND "${WEB_CUPL_NODE}" --experimental-strip-types
    "${CMAKE_SOURCE_DIR}/tests/webcupl_directory_storage.ts")
set_tests_properties(webcupl_directory_storage PROPERTIES TIMEOUT 60)
add_test(NAME webcupl_offline COMMAND "${WEB_CUPL_NODE}"
    "${CMAKE_SOURCE_DIR}/tests/webcupl_offline.mjs")
add_test(NAME webcupl_verilog COMMAND "${WEB_CUPL_NODE}"
    "${CMAKE_SOURCE_DIR}/tests/webcupl_verilog.mjs")
add_test(NAME webcupl_vhdl COMMAND "${WEB_CUPL_NODE}"
    "${CMAKE_SOURCE_DIR}/tests/webcupl_vhdl.mjs")
set_tests_properties(webcupl_offline PROPERTIES TIMEOUT 60)
set_tests_properties(webcupl_verilog PROPERTIES TIMEOUT 60)
set_tests_properties(webcupl_vhdl PROPERTIES TIMEOUT 60)
add_test(NAME webcupl_site COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/tests/webcupl_site.py")
add_test(NAME webcupl_vectors COMMAND "${WEB_CUPL_NODE}" --experimental-strip-types
    "${CMAKE_SOURCE_DIR}/tests/webcupl_vectors.ts" "$<TARGET_FILE_DIR:cupl>")
set_tests_properties(webcupl_vectors PROPERTIES TIMEOUT 60)
add_test(NAME webcupl_new_design COMMAND "${WEB_CUPL_NODE}" --experimental-strip-types
    "${CMAKE_SOURCE_DIR}/tests/webcupl_new_design.ts" "$<TARGET_FILE_DIR:cupl>")
set_tests_properties(webcupl_new_design PROPERTIES TIMEOUT 60)
