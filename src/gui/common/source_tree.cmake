# Source tree of a GUI program run from its build tree.
#
# fusecraft_source_tree_file(<target>) writes the path of the source tree to
# <program>.source-tree beside the program in the build tree.  Run from
# there, the program also looks in the source tree: for the self-test
# designs (tests/gui_designs) and for the tools and data of a build/
# directory in it (source_tree.h).  The path is not compiled into the
# program, and no install rule or packaging script copies the file, so an
# installed or packaged program neither holds the build machine's path nor
# looks there.

get_filename_component(_fusecraft_source_tree_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

function(fusecraft_source_tree_file target)
    file(GENERATE
        OUTPUT "$<TARGET_FILE_DIR:${target}>/$<TARGET_FILE_BASE_NAME:${target}>.source-tree"
        CONTENT "${_fusecraft_source_tree_root}\n")
endfunction()
