# Sets FUSECRAFT_VERSION to the project version in the top-level CMakeLists.txt,
# so the GUIs report the same version as the command line programs also when
# they are configured on their own.
if(NOT DEFINED FUSECRAFT_VERSION)
    file(READ "${CMAKE_CURRENT_LIST_DIR}/../../../CMakeLists.txt" _fusecraft_top)
    string(REGEX MATCH "project\\(fusecraft[ \t\r\n]+VERSION[ \t\r\n]+([0-9.]+)" _fusecraft_match "${_fusecraft_top}")
    if(NOT CMAKE_MATCH_1)
        message(FATAL_ERROR "no project(fusecraft VERSION ...) in the top-level CMakeLists.txt")
    endif()
    set(FUSECRAFT_VERSION "${CMAKE_MATCH_1}")
endif()
