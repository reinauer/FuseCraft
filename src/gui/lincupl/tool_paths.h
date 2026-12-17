#pragma once

#include <QString>
#include <QStringList>

namespace ToolPaths {

// Locate a sibling CLI/GUI executable (cupl, csim, cbld, backpin, cfitr, linsim).
// Checks QSettings custom overrides first, then <appDir>, ../bin, build/bin, and PATH.
QString findExecutable(const QString &toolName);

// Return the device libraries to offer: the saved choice, LIBCUPL and the
// lincupl.dl files found near the programs.
QStringList findDeviceLibraries();

// Return the active .dl library path (honoring QSettings override, LIBCUPL, else lincupl.dl).
QString activeDeviceLibrary();
// Store the library the user chose (paths/deviceLibrary): the library that
// comes with LinCUPL, or an empty path, as "default" (see library_setting.h),
// another library as its absolute path.
void setActiveDeviceLibrary(const QString &path);
// The library the user chose, empty for the default one.  A stored path into
// a LinCUPL application or disk image is migrated to the default first.
QString storedDeviceLibrary();
// The chosen library if it no longer exists (LinCUPL then uses the default
// library and should say so), else empty.
QString missingDeviceLibrary();

// Locate Atmel.cat device category file.
QString findAtmelCat();

// Locate the device category file of the device browser: lincupl.cat,
// generated with lincupl.dl, else WinCUPL's Atmel.cat.
QString findDeviceCategories();

// Locate CuplErr.txt compiler/simulator error catalog.
QString findCuplErrTxt();

// Locate example directory (for New/Open examples and self-test).
QString findExamplesDir();

// Locate shipped CUPL macro library directory (Macro/*.MAC).
QString findMacroDir();

// Optional custom tool directory override in QSettings.
QString customBinDir();
void setCustomBinDir(const QString &dirPath);

} // namespace ToolPaths
