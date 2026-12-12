# The simulator remains a separate program with its own license and sources.
set(LINCUPL_ICARUS_PREFIX "" CACHE PATH "Bundled native Icarus installation prefix")
if(LINCUPL_ICARUS_PREFIX)
    foreach(_required IN ITEMS bin/iverilog${CMAKE_EXECUTABLE_SUFFIX}
            bin/vvp${CMAKE_EXECUTABLE_SUFFIX} lincupl-icarus.json
            share/lincupl/icarus-sources/iverilog-v13_0-sources.tar.gz)
        if(NOT EXISTS "${LINCUPL_ICARUS_PREFIX}/${_required}")
            message(FATAL_ERROR "Incomplete Icarus bundle: ${LINCUPL_ICARUS_PREFIX}/${_required}")
        endif()
    endforeach()
    add_custom_target(lincupl_icarus ALL
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${LINCUPL_ICARUS_PREFIX}" "${LINCUPL_BUILD_SHARE_DIR}/iverilog"
        COMMENT "Staging Icarus with its corresponding sources and licenses"
        VERBATIM)
    foreach(_gui IN ITEMS lincupl linsim)
        if(TARGET ${_gui})
            add_dependencies(${_gui} lincupl_icarus)
        endif()
    endforeach()
    install(DIRECTORY "${LINCUPL_ICARUS_PREFIX}/"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/lincupl/iverilog"
        USE_SOURCE_PERMISSIONS)
    add_test(NAME icarus_native COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/build_icarus_native.py"
        --test-prefix "${LINCUPL_ICARUS_PREFIX}")
    set_tests_properties(icarus_native PROPERTIES TIMEOUT 60)
endif()
