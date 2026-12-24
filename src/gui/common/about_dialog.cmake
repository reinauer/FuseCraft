# Shared About dialog and its pre-rendered, high-resolution artwork.
set(_fusecraft_about_dir "${CMAKE_CURRENT_LIST_DIR}")

function(fusecraft_about_dialog target)
    target_sources(${target} PRIVATE
        "${_fusecraft_about_dir}/about_dialog.h"
        "${_fusecraft_about_dir}/about_dialog.cpp")
    qt_add_resources(${target} "${target}_about"
        PREFIX "/about"
        BASE "${_fusecraft_about_dir}/about"
        FILES "${_fusecraft_about_dir}/about/background@2x.png")
endfunction()
