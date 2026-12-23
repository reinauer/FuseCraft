#pragma once

class QSettings;

// FuseCraft was called LinCUPL up to version 2.1. Its settings were kept
// under the organization LinCUPL (~/.config/LinCUPL on Linux,
// HKCU\Software\LinCUPL on Windows, com.lincupl.*.plist on macOS) and are
// kept under FuseCraft now. The first start copies them over.
namespace SettingsMigration {

// Copies every value of `old` that `current` does not have yet, once:
// afterwards `current` remembers that it took them over. The old settings
// are only read, never changed or removed, so an older version installed
// beside this one keeps them. Returns the number of values copied.
int importLinCuplSettings(QSettings &old, QSettings &current);

// Takes over the settings of LinCUPL in the application's settings format:
// those of the application and of its appearance, for the settings profile
// of FUSECRAFT_SETTINGS_PROFILE. Call it after the organization and the
// application name are set and before anything reads the settings.
void importLinCuplSettings();

} // namespace SettingsMigration
