# Help pages of FuseCraft.
#
# The pages, their stylesheet and the Qt Help project (fusecraft.qhp: table of
# contents, index keywords, file list) are copied to
# ${FUSECRAFT_BUILD_SHARE_DIR}/help, where the programs find them when run
# from the build tree.  With Qt Help, qhelpgenerator then compiles the
# collection project there into fusecraft.qch (the pages) and fusecraft.qhc (the
# collection that registers it).  Without it the programs show the copied
# pages and read the contents and index from fusecraft.qhp themselves.
#
# Everything ends up in share/fusecraft/help when installed.  The examples/
# directory holds the complete designs the pages quote; they are FuseCraft's
# example designs, which FuseCraft's Open dialogs start in, and go to
# share/fusecraft/help/examples.

file(GLOB _help_pages CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.html"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.css"
)
file(GLOB _help_examples CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/examples/*")
set(_help_sources ${_help_pages}
    "${CMAKE_CURRENT_SOURCE_DIR}/fusecraft.qhp"
    "${CMAKE_CURRENT_SOURCE_DIR}/fusecraft.qhcp"
)

set(_help_stage "${FUSECRAFT_BUILD_SHARE_DIR}/help")
set(_help_staged)
foreach(_src IN LISTS _help_sources)
    get_filename_component(_name "${_src}" NAME)
    add_custom_command(
        OUTPUT "${_help_stage}/${_name}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_help_stage}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_src}" "${_help_stage}/${_name}"
        DEPENDS "${_src}"
        VERBATIM
    )
    list(APPEND _help_staged "${_help_stage}/${_name}")
endforeach()

set(_help_outputs ${_help_staged})
if(FUSECRAFT_HAVE_QTHELP)
    add_custom_command(
        OUTPUT "${_help_stage}/fusecraft.qch" "${_help_stage}/fusecraft.qhc"
        COMMAND "${CMAKE_COMMAND}" -E remove -f "${_help_stage}/fusecraft.qch" "${_help_stage}/fusecraft.qhc"
        COMMAND "${FUSECRAFT_QHELPGENERATOR}" -s fusecraft.qhcp -o fusecraft.qhc
        WORKING_DIRECTORY "${_help_stage}"
        DEPENDS ${_help_staged}
        COMMENT "Compiling the help pages with qhelpgenerator"
        VERBATIM
    )
    list(APPEND _help_outputs "${_help_stage}/fusecraft.qch" "${_help_stage}/fusecraft.qhc")
endif()

set(_examples_staged)
foreach(_src IN LISTS _help_examples)
    get_filename_component(_name "${_src}" NAME)
    add_custom_command(
        OUTPUT "${_help_stage}/examples/${_name}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_help_stage}/examples"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_src}" "${_help_stage}/examples/${_name}"
        DEPENDS "${_src}"
        VERBATIM
    )
    list(APPEND _examples_staged "${_help_stage}/examples/${_name}")
endforeach()

add_custom_target(fusecraft_help ALL DEPENDS ${_help_outputs} ${_examples_staged})

install(FILES ${_help_outputs} DESTINATION "${CMAKE_INSTALL_DATADIR}/fusecraft/help")
install(FILES ${_examples_staged} DESTINATION "${CMAKE_INSTALL_DATADIR}/fusecraft/help/examples")
