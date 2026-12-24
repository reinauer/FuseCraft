# GHDL runs as a separate synthesis and simulation program; it is not
# linked into FuseCraft.
set(FUSECRAFT_GHDL_PREFIX "" CACHE PATH "Bundled native GHDL installation")
set(FUSECRAFT_GHDL_SIMULATOR "")
if(FUSECRAFT_GHDL_PREFIX)
    foreach(_required IN ITEMS bin/ghdl${CMAKE_EXECUTABLE_SUFFIX} fusecraft-ghdl.json
            lib/ghdl sources/LICENSES.txt sources/ghdl-6.1.0-sources.tar.gz)
        if(NOT EXISTS "${FUSECRAFT_GHDL_PREFIX}/${_required}")
            message(FATAL_ERROR "Incomplete GHDL bundle: ${FUSECRAFT_GHDL_PREFIX}/${_required}")
        endif()
    endforeach()
    add_custom_target(fusecraft_ghdl ALL
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${FUSECRAFT_GHDL_PREFIX}" "${FUSECRAFT_BUILD_SHARE_DIR}/ghdl"
        COMMENT "Staging the GHDL runtime and source materials"
        VERBATIM)
    add_dependencies(cupl fusecraft_ghdl)
    install(DIRECTORY "${FUSECRAFT_GHDL_PREFIX}/"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/fusecraft/ghdl"
        USE_SOURCE_PERMISSIONS)
    add_test(NAME ghdl_native COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/build_ghdl_native.py"
        --test-prefix "${FUSECRAFT_GHDL_PREFIX}")
    set_tests_properties(ghdl_native PROPERTIES TIMEOUT 300)
    # Runtimes built before simulation was bundled only analyze and
    # synthesize; the tests then fall back to a GHDL found on PATH.
    file(READ "${FUSECRAFT_GHDL_PREFIX}/fusecraft-ghdl.json" _ghdl_metadata)
    if(_ghdl_metadata MATCHES "\"backend\": *\"interpretation-synthesis\"")
        set(FUSECRAFT_GHDL_SIMULATOR
            "${FUSECRAFT_GHDL_PREFIX}/bin/ghdl${CMAKE_EXECUTABLE_SUFFIX}")
        add_test(NAME ghdl_simulation COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_SOURCE_DIR}/tests/ghdl_simulation.py" "${FUSECRAFT_GHDL_SIMULATOR}")
        set_tests_properties(ghdl_simulation PROPERTIES TIMEOUT 300)
    else()
        message(WARNING "${FUSECRAFT_GHDL_PREFIX} does not simulate VHDL; "
            "rebuild it with tools/build_ghdl_native.py")
    endif()
endif()
