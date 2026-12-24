#ifndef FUSECRAFT_BANNER_H
#define FUSECRAFT_BANNER_H

/* Name, version and copyright that every FuseCraft program prints in its
 * banner and writes into the headers of its output files.  FUSECRAFT_VERSION
 * is the project version from CMakeLists.txt, passed on the compiler
 * command line. */

#ifndef FUSECRAFT_VERSION
#error "FUSECRAFT_VERSION is not defined (it comes from project(VERSION) in CMakeLists.txt)"
#endif

#define PROGRAM_NAME      "FuseCraft"
#define PROGRAM_VERSION   FUSECRAFT_VERSION
#define PROGRAM_COPYRIGHT "Copyright (c) 2026 FuseCraft team"

#endif /* FUSECRAFT_BANNER_H */
