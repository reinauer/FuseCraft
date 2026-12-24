cmake_minimum_required(VERSION 3.16)

include("${CMAKE_CURRENT_LIST_DIR}/../common/fusecraft_version.cmake")

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(fusecraft VERSION ${FUSECRAFT_VERSION} LANGUAGES CXX)
    if(APPLE)
        foreach(_qt_prefix "/opt/homebrew/opt/qt" "/usr/local/opt/qt")
            if(EXISTS "${_qt_prefix}" AND NOT "${_qt_prefix}" IN_LIST CMAKE_PREFIX_PATH)
                list(APPEND CMAKE_PREFIX_PATH "${_qt_prefix}")
            endif()
        endforeach()
    endif()
    find_package(Qt6 COMPONENTS Widgets REQUIRED)
    find_package(Qt6 COMPONENTS PrintSupport QUIET)
else()
    if(NOT TARGET Qt6::Widgets)
        find_package(Qt6 COMPONENTS Widgets REQUIRED)
    endif()
    if(NOT TARGET Qt6::PrintSupport)
        find_package(Qt6 COMPONENTS PrintSupport QUIET)
    endif()
endif()

set(FUSECRAFT_SOURCES
    main.cpp
    ../common/desktop_theme.cpp
    ../common/desktop_theme.h
    ../common/settings_migration.cpp
    ../common/settings_migration.h
    ../common/library_setting.cpp
    ../common/library_setting.h
    ../common/source_tree.h
    tool_paths.h
    tool_paths.cpp
    command_line_tools.h
    command_line_tools.cpp
    software_update.h
    device_library.h
    device_library.cpp
    error_catalog.h
    error_catalog.cpp
    ../common/cupl_highlighter.h
    ../common/cupl_highlighter.cpp
    ../common/line_endings.h
    ../common/line_endings.cpp
    ../common/user_name.h
    ../common/user_name.cpp
    code_editor.h
    code_editor.cpp
    pin_diagram.h
    pin_diagram.cpp
    compiler_options.h
    compiler_options.cpp
    dialogs.h
    dialogs.cpp
    font_settings.h
    font_settings.cpp
    user_tools.h
    user_tools.cpp
    mainwindow.h
    mainwindow.cpp
    mainwindow_fonts.cpp
    mainwindow_project.cpp
    mainwindow_recover.cpp
    recover_project.h
    recover_project.cpp
    export_fuse_map.h
    export_fuse_map.cpp
    mainwindow_verilog.cpp
    verilog_project.cpp
    mainwindow_tools.cpp
    mainwindow_pins.cpp
    mainwindow_timing.cpp
    ../common/timing_report.cpp
    ../common/timing_widget.cpp
    ../common/timing_runner.cpp
    ../common/timing_runner.h
    ../common/timing_stimulus.cpp
    ../common/timing_stimulus.h
    ../common/vcd_document.cpp
    # The waveform editor (Run > Waveform Editor, .si/.wo/.vcd documents).
    ../waveform/ColorTheme.h
    ../waveform/SimDocument.h
    ../waveform/SimDocument.cpp
    ../waveform/WaveformView.h
    ../waveform/WaveformView.cpp
    ../waveform/TimedWaveformView.h
    ../waveform/TimedWaveformView.cpp
    ../waveform/WaveformDialogs.h
    ../waveform/WaveformDialogs.cpp
    ../waveform/WaveformWindow.h
    ../waveform/WaveformWindow.cpp
    ../waveform/WaveformSelfTest.h
    ../waveform/WaveformSelfTest.cpp
    selftest.h
    selftest.cpp
)

add_executable(fusecraft ${FUSECRAFT_SOURCES})
include(../common/app_icon.cmake)
fusecraft_app_icon(fusecraft fusecraft)
# The source types named by MimeType= in fusecraft.desktop.
if(NOT APPLE AND NOT WIN32)
    include(GNUInstallDirs)
    install(FILES ../common/fusecraft-mime.xml
        DESTINATION "${CMAKE_INSTALL_DATADIR}/mime/packages" RENAME fusecraft.xml)
endif()
fusecraft_action_icons(fusecraft)
include(../common/about_dialog.cmake)
fusecraft_about_dialog(fusecraft)
include(../common/qt_macos_accessibility.cmake)
fusecraft_mac_accessibility(fusecraft)
include(../common/help.cmake)
fusecraft_help_window(fusecraft)
include(../common/app_sandbox.cmake)
fusecraft_gui_project_access(fusecraft)
# FuseCraft's error message catalog (Help > Error Messages, the Diagnostics
# explanations), written for FuseCraft; tests/error_catalog.py keeps it in
# step with the messages of the tools.
qt_add_resources(fusecraft fusecraft_errors
    PREFIX "/errors"
    FILES error_catalog.txt)

# In-app updates (Sparkle) for the direct-download Mac app. Pass the path of
# Sparkle.framework; tools/macos-package.py embeds the same framework.
set(FUSECRAFT_SPARKLE_FRAMEWORK "" CACHE PATH "Sparkle.framework for in-app updates of the Mac app")
if(APPLE AND FUSECRAFT_SPARKLE_FRAMEWORK AND NOT FUSECRAFT_APP_STORE)
    if(NOT EXISTS "${FUSECRAFT_SPARKLE_FRAMEWORK}/Headers/Sparkle.h")
        message(FATAL_ERROR "No Sparkle.framework at ${FUSECRAFT_SPARKLE_FRAMEWORK}")
    endif()
    enable_language(OBJCXX)
    get_filename_component(_fusecraft_sparkle_dir "${FUSECRAFT_SPARKLE_FRAMEWORK}" DIRECTORY)
    target_sources(fusecraft PRIVATE software_update_mac.mm)
    set_source_files_properties(software_update_mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_target_properties(fusecraft PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
    target_compile_options(fusecraft PRIVATE "-F${_fusecraft_sparkle_dir}")
    # The packaged app finds the framework in Contents/Frameworks; the build
    # tree finds it where it was given.
    target_link_options(fusecraft PRIVATE "-F${_fusecraft_sparkle_dir}"
        "LINKER:-rpath,@executable_path/../Frameworks" "LINKER:-rpath,${_fusecraft_sparkle_dir}")
    target_link_libraries(fusecraft PRIVATE "-framework Sparkle" "-framework Foundation")
    target_compile_definitions(fusecraft PRIVATE FUSECRAFT_HAS_SPARKLE=1)
endif()

set_target_properties(fusecraft PROPERTIES
    AUTOMOC ON
    MACOSX_BUNDLE FALSE
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_include_directories(fusecraft PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

target_compile_definitions(fusecraft PRIVATE
    FUSECRAFT_VERSION="${FUSECRAFT_VERSION}"
)
include(../common/source_tree.cmake)
fusecraft_source_tree_file(fusecraft)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(fusecraft PRIVATE -Wall -Wextra)
endif()

target_link_libraries(fusecraft PRIVATE Qt6::Widgets)
if(WIN32)
    # The full name of the account for the designer of a new design.
    target_link_libraries(fusecraft PRIVATE secur32 netapi32)
endif()

# The decoded view of the .abs file (src/shared/absdump.c) comes from the
# shared library of the command-line programs; built on its own, the GUI
# shows the .abs file as hex only.
if(TARGET fusecraft_shared)
    target_link_libraries(fusecraft PRIVATE fusecraft_shared)
    target_compile_definitions(fusecraft PRIVATE FUSECRAFT_HAS_ABSDUMP=1)
else()
    # The New Project generators and pin roles (src/shared/newdesign.c),
    # which cupl --new-design shares, are needed either way.
    enable_language(C)
    target_sources(fusecraft PRIVATE ../../shared/newdesign.c ../../shared/newsim.c)
    target_include_directories(fusecraft PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../shared")
endif()

if(TARGET Qt6::PrintSupport)
    target_compile_definitions(fusecraft PRIVATE FUSECRAFT_HAS_PRINTSUPPORT=1)
    target_link_libraries(fusecraft PRIVATE Qt6::PrintSupport)
endif()
