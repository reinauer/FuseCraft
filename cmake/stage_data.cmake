# Optional supporting files must never replace the generated default library
# or its category file, nor add them under their LinCUPL names.
file(MAKE_DIRECTORY "${DESTINATION}")
if(IS_DIRECTORY "${SOURCE}" AND NOT SOURCE STREQUAL DESTINATION)
    file(COPY "${SOURCE}/" DESTINATION "${DESTINATION}"
         PATTERN "fusecraft.dl" EXCLUDE PATTERN "fusecraft.cat" EXCLUDE
         PATTERN "lincupl.dl" EXCLUDE PATTERN "lincupl.cat" EXCLUDE)
endif()
