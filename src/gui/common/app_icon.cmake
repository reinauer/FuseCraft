# Application icon of a GUI program.
#
# fusecraft_app_icon(<target> <name>) compiles icons/png/<name>-<size>.png into
# the target as Qt resources (:/icons/<name>-<size>.png, read by
# app_icon.h) and, outside macOS, installs the icon into the hicolor theme
# together with <name>.desktop, so desktop environments show it in their
# launchers and task bars.  On macOS the running program hands the icon to
# the Dock itself.

set(FUSECRAFT_ICON_SIZES 16 24 32 48 64 128 256 512)
set(_fusecraft_icon_dir "${CMAKE_CURRENT_LIST_DIR}/icons")
set(_fusecraft_common_dir "${CMAKE_CURRENT_LIST_DIR}")

function(fusecraft_app_icon target name)
    set(_files)
    foreach(_size IN LISTS FUSECRAFT_ICON_SIZES)
        list(APPEND _files "${_fusecraft_icon_dir}/png/${name}-${_size}.png")
    endforeach()
    qt_add_resources(${target} "${name}_icon"
        PREFIX "/icons"
        BASE "${_fusecraft_icon_dir}/png"
        FILES ${_files}
    )

    if(NOT APPLE)
        include(GNUInstallDirs)
        foreach(_size IN LISTS FUSECRAFT_ICON_SIZES)
            install(FILES "${_fusecraft_icon_dir}/png/${name}-${_size}.png"
                DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_size}x${_size}/apps"
                RENAME "${name}.png")
        endforeach()
        install(FILES "${_fusecraft_icon_dir}/${name}.svg"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps")
        install(FILES "${_fusecraft_common_dir}/${name}.desktop"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
    endif()
endfunction()

# Toolbar and menu icons are painted as vectors in the application palette.
function(fusecraft_action_icons target)
    target_sources(${target} PRIVATE "${_fusecraft_common_dir}/action_icons.cpp")
endfunction()
