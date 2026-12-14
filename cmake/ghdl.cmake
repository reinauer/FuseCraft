# GHDL runs as a separate synthesis program; it is not linked into LinCUPL.
set(LINCUPL_GHDL_PREFIX "" CACHE PATH "Bundled native GHDL synthesis installation")
if(LINCUPL_GHDL_PREFIX)
    foreach(_required IN ITEMS bin/ghdl${CMAKE_EXECUTABLE_SUFFIX} lincupl-ghdl.json
            lib/ghdl sources/LICENSES.txt sources/ghdl-6.1.0-sources.tar.gz)
        if(NOT EXISTS "${LINCUPL_GHDL_PREFIX}/${_required}")
            message(FATAL_ERROR "Incomplete GHDL bundle: ${LINCUPL_GHDL_PREFIX}/${_required}")
        endif()
    endforeach()
    add_custom_target(lincupl_ghdl ALL
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${LINCUPL_GHDL_PREFIX}" "${LINCUPL_BUILD_SHARE_DIR}/ghdl"
        COMMENT "Staging the GHDL synthesis runtime and source materials"
        VERBATIM)
    add_dependencies(cupl lincupl_ghdl)
    install(DIRECTORY "${LINCUPL_GHDL_PREFIX}/"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/lincupl/ghdl"
        USE_SOURCE_PERMISSIONS)
    add_test(NAME ghdl_native COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/build_ghdl_native.py"
        --test-prefix "${LINCUPL_GHDL_PREFIX}")
    set_tests_properties(ghdl_native PROPERTIES TIMEOUT 90)
endif()
