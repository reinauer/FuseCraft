#pragma once

#include <QString>
#include <QStringList>

namespace ToolPaths {

// Locate a sibling CLI/GUI executable (cupl, csim, cbld, backpin, cfitr, ...).
// Checks QSettings custom overrides first, then <appDir>, ../bin, build/bin, and PATH.
QString findExecutable(const QString &toolName);

// Return the device libraries to offer: the saved choice, LIBCUPL and the
// fusecraft.dl files found near the programs (lincupl.dl where a place
// has none: the library's LinCUPL name).
QStringList findDeviceLibraries();

// Return the active .dl library path (honoring QSettings override, LIBCUPL, else fusecraft.dl).
QString activeDeviceLibrary();
// Store the library the user chose (paths/deviceLibrary): the library that
// comes with FuseCraft, or an empty path, as "default" (see library_setting.h),
// another library as its absolute path.
void setActiveDeviceLibrary(const QString &path);
// The library the user chose, empty for the default one.  A stored path into
// a FuseCraft application or disk image is migrated to the default first.
QString storedDeviceLibrary();
// The chosen library if it no longer exists (FuseCraft then uses the default
// library and should say so), else empty.
QString missingDeviceLibrary();

// Locate Atmel.cat device category file.
QString findAtmelCat();

// Locate the device category file of the device browser: fusecraft.cat,
// generated with fusecraft.dl (or lincupl.cat, its LinCUPL name), else
// WinCUPL's Atmel.cat.
QString findDeviceCategories();

// Locate FuseCraft's example designs (where the Open dialogs start).
QString findExamplesDir();

// Locate a CUPL macro library directory (share/fusecraft/Macro); FuseCraft
// ships none, wincupl-extract-data can put WinCUPL's there.
QString findMacroDir();

// Optional custom tool directory override in QSettings.
QString customBinDir();
void setCustomBinDir(const QString &dirPath);

} // namespace ToolPaths
