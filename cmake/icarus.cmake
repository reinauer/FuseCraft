# The simulator remains a separate program with its own license and sources.
set(FUSECRAFT_ICARUS_PREFIX "" CACHE PATH "Bundled native Icarus installation prefix")
if(FUSECRAFT_ICARUS_PREFIX)
    foreach(_required IN ITEMS bin/iverilog${CMAKE_EXECUTABLE_SUFFIX}
            bin/vvp${CMAKE_EXECUTABLE_SUFFIX} fusecraft-icarus.json
            share/fusecraft/icarus-sources/iverilog-v13_0-sources.tar.gz)
        if(NOT EXISTS "${FUSECRAFT_ICARUS_PREFIX}/${_required}")
            message(FATAL_ERROR "Incomplete Icarus bundle: ${FUSECRAFT_ICARUS_PREFIX}/${_required}")
        endif()
    endforeach()
    add_custom_target(fusecraft_icarus ALL
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${FUSECRAFT_ICARUS_PREFIX}" "${FUSECRAFT_BUILD_SHARE_DIR}/iverilog"
        COMMENT "Staging Icarus with its corresponding sources and licenses"
        VERBATIM)
    if(TARGET fusecraft)
        add_dependencies(fusecraft fusecraft_icarus)
    endif()
    install(DIRECTORY "${FUSECRAFT_ICARUS_PREFIX}/"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/fusecraft/iverilog"
        USE_SOURCE_PERMISSIONS)
    add_test(NAME icarus_native COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/build_icarus_native.py"
        --test-prefix "${FUSECRAFT_ICARUS_PREFIX}")
    set_tests_properties(icarus_native PROPERTIES TIMEOUT 60)
endif()
