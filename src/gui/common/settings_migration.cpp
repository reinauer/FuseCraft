#include "settings_migration.h"

#include "environment.h"

#include <QCoreApplication>
#include <QSettings>
#include <QStringList>

namespace SettingsMigration {

namespace {
const char *const kImportedKey = "migration/importedLinCUPLSettings";
}

int importLinCuplSettings(QSettings &old, QSettings &current) {
    if (current.value(QLatin1String(kImportedKey)).toBool()) return 0;
    old.setFallbacksEnabled(false);
    current.setFallbacksEnabled(false);
    int copied = 0;
    const QStringList keys = old.allKeys();
    for (const QString &key : keys) {
        if (current.contains(key)) continue;
        current.setValue(key, old.value(key));
        ++copied;
    }
    current.setValue(QLatin1String(kImportedKey), true);
    current.sync();
    return copied;
}

void importLinCuplSettings() {
    const QString profile = fusecraftEnvironment("FUSECRAFT_SETTINGS_PROFILE");
    const QString suffix = profile.isEmpty() ? QString() : QLatin1Char('-') + profile;
    const QSettings::Format format = QSettings::defaultFormat();
    // The application's own settings; DesktopTheme::install() adds the
    // profile to the application name later.
    {
        QSettings old(format, QSettings::UserScope, QStringLiteral("LinCUPL"), QStringLiteral("LinCUPL") + suffix);
        QSettings current(format, QSettings::UserScope, QCoreApplication::organizationName(),
                          QCoreApplication::applicationName() + suffix);
        importLinCuplSettings(old, current);
    }
    // The appearance (desktop_theme.cpp)
    {
        QSettings old(format, QSettings::UserScope, QStringLiteral("LinCUPL"), QStringLiteral("Appearance") + suffix);
        QSettings current(format, QSettings::UserScope, QCoreApplication::organizationName(),
                          QStringLiteral("Appearance") + suffix);
        importLinCuplSettings(old, current);
    }
}

} // namespace SettingsMigration
