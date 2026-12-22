cmake_minimum_required(VERSION 3.16)

include("${CMAKE_CURRENT_LIST_DIR}/../common/lincupl_version.cmake")

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(linsim VERSION ${LINCUPL_VERSION} LANGUAGES CXX)
    include(GNUInstallDirs)

    if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
        set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Build type" FORCE)
    endif()

    if(APPLE)
        foreach(_qt_prefix IN ITEMS "/opt/homebrew/opt/qt" "/usr/local/opt/qt")
            if(EXISTS "${_qt_prefix}" AND NOT "${_qt_prefix}" IN_LIST CMAKE_PREFIX_PATH)
                list(APPEND CMAKE_PREFIX_PATH "${_qt_prefix}")
            endif()
        endforeach()
    endif()
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

if(NOT Qt6Widgets_FOUND)
    find_package(Qt6 REQUIRED COMPONENTS Widgets)
endif()
if(NOT Qt6PrintSupport_FOUND)
    find_package(Qt6 COMPONENTS PrintSupport QUIET)
endif()

set(LINSIM_SOURCES
    main.cpp
    ../common/desktop_theme.cpp
    ../common/desktop_theme.h
    ../common/library_setting.cpp
    ../common/library_setting.h
    ../common/source_tree.h
    SimDocument.h
    SimDocument.cpp
    ColorTheme.h
    WaveformView.h
    WaveformView.cpp
    TimedWaveformView.h
    TimedWaveformView.cpp
    ../common/vcd_document.h
    ../common/vcd_document.cpp
    ../common/timing_stimulus.h
    ../common/timing_stimulus.cpp
    ../common/timing_runner.h
    ../common/timing_runner.cpp
    Dialogs.h
    Dialogs.cpp
    MainWindow.h
    MainWindow.cpp
    ../common/cupl_highlighter.h
    ../common/cupl_highlighter.cpp
    ../common/line_endings.h
    ../common/line_endings.cpp
    ../common/user_name.h
    ../common/user_name.cpp
    ../common/timing_report.h
    ../common/timing_report.cpp
    ../common/timing_widget.h
    ../common/timing_widget.cpp
    ../lincupl/device_library.h
    ../lincupl/device_library.cpp
    ../lincupl/verilog_project.cpp
    ../lincupl/pin_diagram.h
    ../lincupl/pin_diagram.cpp
    SelfTest.h
    SelfTest.cpp
)

add_executable(linsim ${LINSIM_SOURCES})
include(../common/qt_macos_accessibility.cmake)
lincupl_mac_accessibility(linsim)
include(../common/app_icon.cmake)
lincupl_app_icon(linsim linsim)
lincupl_action_icons(linsim)
include(../common/about_dialog.cmake)
lincupl_about_dialog(linsim)
include(../common/help.cmake)
lincupl_help_window(linsim)
include(../common/app_sandbox.cmake)
lincupl_gui_project_access(linsim)

target_include_directories(linsim PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
# device_library.cpp reads the pin roles of a device with LinCUPL's C
# code (src/shared/newdesign.c).
enable_language(C)
target_sources(linsim PRIVATE ../../shared/newdesign.c)
target_include_directories(linsim PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../shared")

target_compile_definitions(linsim PRIVATE
    LINCUPL_VERSION="${LINCUPL_VERSION}"
)
include(../common/source_tree.cmake)
lincupl_source_tree_file(linsim)

target_link_libraries(linsim PRIVATE Qt6::Widgets)
if(WIN32)
    # The full name of the account for the designer of a new design.
    target_link_libraries(linsim PRIVATE secur32 netapi32)
endif()

if(TARGET Qt6::PrintSupport)
    target_link_libraries(linsim PRIVATE Qt6::PrintSupport)
    target_compile_definitions(linsim PRIVATE LINSIM_HAS_PRINTSUPPORT=1)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    target_compile_options(linsim PRIVATE -Wall -Wextra)
endif()

set_target_properties(linsim PROPERTIES
    MACOSX_BUNDLE FALSE
)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    install(TARGETS linsim RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()
