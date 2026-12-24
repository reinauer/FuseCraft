# Synthesis runs as a separate program; no Yosys library is linked into FuseCraft.
set(FUSECRAFT_YOSYS_PREFIX "" CACHE PATH "Bundled native Yosys installation prefix")
if(FUSECRAFT_YOSYS_PREFIX)
    foreach(_required IN ITEMS bin/yosys${CMAKE_EXECUTABLE_SUFFIX} fusecraft-yosys.json
            share/yosys/simlib.v sources/LICENSES.txt)
        if(NOT EXISTS "${FUSECRAFT_YOSYS_PREFIX}/${_required}")
            message(FATAL_ERROR "Incomplete Yosys bundle: ${FUSECRAFT_YOSYS_PREFIX}/${_required}")
        endif()
    endforeach()
    add_custom_target(fusecraft_yosys ALL
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${FUSECRAFT_YOSYS_PREFIX}" "${FUSECRAFT_BUILD_SHARE_DIR}/yosys"
        COMMENT "Staging the Yosys synthesis runtime and notices"
        VERBATIM)
    add_dependencies(cupl fusecraft_yosys)
    install(DIRECTORY "${FUSECRAFT_YOSYS_PREFIX}/"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/fusecraft/yosys"
        USE_SOURCE_PERMISSIONS)
    add_test(NAME yosys_native COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/build_yosys_native.py"
        --test-prefix "${FUSECRAFT_YOSYS_PREFIX}")
    set_tests_properties(yosys_native PROPERTIES TIMEOUT 90)
endif()
