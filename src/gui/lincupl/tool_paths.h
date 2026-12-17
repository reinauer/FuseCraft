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
void setActiveDeviceLibrary(const QString &path);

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
