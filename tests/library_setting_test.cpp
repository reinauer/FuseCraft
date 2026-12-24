// The device library setting: the library that comes with FuseCraft is stored
// as "default", other libraries as absolute paths, and paths that earlier
// versions stored into a LinCUPL application or disk image are migrated.
//
// usage: library_setting_test SHARE_DIR   (the build's share/fusecraft)
#include "library_setting.h"
#include "tool_paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>

#include <cstdio>

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool ok, const char *what, const QString &detail = QString()) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "FAIL: %s %s\n", what, detail.toUtf8().constData());
    }
}

void checkMigrate(const char *stored, const char *expected, const char *appDir = "/usr/local/bin") {
    const QString got = LibrarySetting::migrate(QString::fromUtf8(stored), QString::fromUtf8(appDir));
    check(got == QString::fromUtf8(expected), stored, QStringLiteral("-> %1").arg(got));
}

} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (argc != 2) {
        std::fprintf(stderr, "usage: library_setting_test SHARE_DIR\n");
        return 2;
    }
    const QString share = QFileInfo(QString::fromLocal8Bit(argv[1])).absoluteFilePath();
    const QString bundled = QDir(share).filePath(QStringLiteral("fusecraft.dl"));

    // Paths into a LinCUPL installation become the default marker.
    checkMigrate("/Volumes/LinCUPL/LinCUPL.app/Contents/Resources/share/lincupl/lincupl.dl", "default");
    checkMigrate("/Volumes/LinCUPL 1/LinCUPL.app/Contents/Resources/share/lincupl/Atmel.dl", "default");
    checkMigrate("/Volumes/lincupl-1.2.0/LinCUPL.app/Contents/Resources/share/lincupl/cupl.dl", "default");
    checkMigrate("/Applications/LinCUPL.app/Contents/Resources/share/lincupl/lincupl.dl", "default");
    checkMigrate("/Users/me/Downloads/LinCUPL 2.app/Contents/Resources/share/lincupl/Atmel.dl", "default");
    checkMigrate("/Users/me/Tools.app/Contents/Resources/share/lincupl/lincupl.dl", "default");
    checkMigrate("/Users/me/Apps/My Tools.app/Contents/Resources/custom.dl", "default",
                 "/Users/me/Apps/My Tools.app/Contents/MacOS");
    checkMigrate("/usr/local/lincupl/share/lincupl/lincupl.dl", "default");
    checkMigrate("/home/me/fusecraft/build/share/lincupl/lincupl.dl", "default");
    checkMigrate("C:\\Program Files\\LinCUPL\\share\\lincupl\\LINCUPL.DL", "default");
    checkMigrate("default", "default");
    checkMigrate("", "");
    // The same for FuseCraft, and for LinCUPL data installed beside it.
    checkMigrate("/Volumes/FuseCraft/FuseCraft.app/Contents/Resources/share/fusecraft/fusecraft.dl", "default");
    checkMigrate("/Volumes/FuseCraft 1/FuseCraft.app/Contents/Resources/share/fusecraft/Atmel.dl", "default");
    checkMigrate("/Applications/FuseCraft.app/Contents/Resources/share/fusecraft/fusecraft.dl", "default");
    checkMigrate("/Users/me/Downloads/FuseCraft 2.app/Contents/Resources/share/fusecraft/Atmel.dl", "default");
    checkMigrate("/usr/local/share/fusecraft/fusecraft.dl", "default");
    checkMigrate("/home/me/fusecraft/build/share/fusecraft/fusecraft.dl", "default");
    checkMigrate("C:\\Program Files\\FuseCraft\\share\\fusecraft\\LINCUPL.DL", "default");
    checkMigrate("/usr/local/share/fusecraft/Atmel.dl", "/usr/local/share/fusecraft/Atmel.dl");
    // The library under its FuseCraft name
    checkMigrate("/Applications/FuseCraft.app/Contents/Resources/share/fusecraft/fusecraft.dl", "default");
    checkMigrate("/usr/local/share/fusecraft/fusecraft.dl", "default");
    checkMigrate("/home/me/fusecraft/build/share/fusecraft/fusecraft.dl", "default");
    checkMigrate("C:\\Program Files\\FuseCraft\\share\\fusecraft\\FUSECRAFT.DL", "default");
    checkMigrate("/home/me/libs/fusecraft.dl", "/home/me/libs/fusecraft.dl");
    // Libraries outside an installation stay as they are.
    checkMigrate("/home/me/wincupl/Atmel.dl", "/home/me/wincupl/Atmel.dl");
    checkMigrate("/usr/local/share/lincupl/Atmel.dl", "/usr/local/share/lincupl/Atmel.dl");
    checkMigrate("/Volumes/Data/libs/cupl.dl", "/Volumes/Data/libs/cupl.dl");
    checkMigrate("/Users/me/Apps/Other.app/Contents/Resources/x.dl", "/Users/me/Apps/Other.app/Contents/Resources/x.dl",
                 "/Users/me/Apps/My Tools.app/Contents/MacOS");
    checkMigrate("C:/WinCUPL/Shared/Atmel.dl", "C:/WinCUPL/Shared/Atmel.dl");

    // What a choice is stored as
    const QString appDir = QCoreApplication::applicationDirPath();
    check(LibrarySetting::forStorage(QString(), appDir).isEmpty(), "forStorage(empty)");
    check(LibrarySetting::forStorage(bundled, appDir) == QStringLiteral("default"), "forStorage(bundled)", bundled);
    // An absolute path on this system: on Windows /home/... lacks a drive.
    const QString outside = QDir::rootPath() + QStringLiteral("home/me/libs/Atmel.dl");
    check(LibrarySetting::forStorage(outside, appDir) == outside, "forStorage(outside)",
          LibrarySetting::forStorage(outside, appDir));
    check(QDir::isAbsolutePath(LibrarySetting::forStorage(QStringLiteral("/home/me/libs/Atmel.dl"), appDir)),
          "forStorage(rooted) is absolute");
    check(QDir::isAbsolutePath(LibrarySetting::forStorage(QStringLiteral("libs/Atmel.dl"), appDir)),
          "forStorage(relative) is absolute");

    // ToolPaths with settings of their own
    QTemporaryDir temp;
    check(temp.isValid(), "temporary directory");
    QCoreApplication::setOrganizationName(QStringLiteral("FuseCraftTest"));
    QCoreApplication::setApplicationName(QStringLiteral("library_setting_test"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.filePath(QStringLiteral("settings")));
    qputenv("FUSECRAFT_SHARE", share.toLocal8Bit());
    qunsetenv("LIBCUPL");
    const QString key = QStringLiteral("paths/deviceLibrary");
    const QString canonical = QFileInfo(bundled).canonicalFilePath();

    QSettings().setValue(key, QStringLiteral("/Volumes/LinCUPL/LinCUPL.app/Contents/Resources/share/lincupl/lincupl.dl"));
    check(ToolPaths::activeDeviceLibrary() == canonical, "old disk-image path uses the bundled library",
          ToolPaths::activeDeviceLibrary());
    check(QSettings().value(key).toString() == QStringLiteral("default"), "old disk-image path is migrated",
          QSettings().value(key).toString());
    check(ToolPaths::missingDeviceLibrary().isEmpty(), "a migrated setting is not missing");

    ToolPaths::setActiveDeviceLibrary(bundled);
    check(QSettings().value(key).toString() == QStringLiteral("default"), "choosing fusecraft.dl stores default",
          QSettings().value(key).toString());
    check(ToolPaths::activeDeviceLibrary() == canonical, "default resolves to the bundled library");

    const QString custom = temp.filePath(QStringLiteral("libs/Atmel.dl"));
    QDir().mkpath(QFileInfo(custom).path());
    QFile::copy(bundled, custom);
    ToolPaths::setActiveDeviceLibrary(custom);
    check(QSettings().value(key).toString() == QFileInfo(custom).absoluteFilePath(),
          "a library outside the installation is stored as its path", QSettings().value(key).toString());
    check(ToolPaths::activeDeviceLibrary() == QFileInfo(custom).canonicalFilePath(), "the chosen library is used");
    check(ToolPaths::findDeviceLibraries().contains(QFileInfo(custom).canonicalFilePath()),
          "the chosen library is offered");

    QFile::remove(custom);
    check(ToolPaths::missingDeviceLibrary() == QFileInfo(custom).absoluteFilePath(),
          "a removed library is reported missing", ToolPaths::missingDeviceLibrary());
    check(ToolPaths::activeDeviceLibrary() == canonical, "a missing library falls back to the bundled one");
    check(QSettings().value(key).toString() == QFileInfo(custom).absoluteFilePath(),
          "a missing library stays chosen until the user changes it");

    ToolPaths::setActiveDeviceLibrary(QString());
    check(!QSettings().contains(key), "an empty choice removes the setting");
    check(ToolPaths::missingDeviceLibrary().isEmpty() && ToolPaths::activeDeviceLibrary() == canonical,
          "an empty choice uses the bundled library");

    // A chosen copy of the library under its LinCUPL name, lincupl.dl:
    // used while it is there; once it is gone, the fusecraft.dl beside it
    // is used and stored instead, and nothing is deleted.
    const QDir copies(temp.filePath(QStringLiteral("copies")));
    QDir().mkpath(copies.path());
    const QString oldCopy = copies.filePath(QStringLiteral("lincupl.dl"));
    const QString newCopy = copies.filePath(QStringLiteral("fusecraft.dl"));
    check(QFile::copy(bundled, oldCopy) && QFile::copy(bundled, newCopy), "copy the library twice");
    ToolPaths::setActiveDeviceLibrary(oldCopy);
    check(QSettings().value(key).toString() == QFileInfo(oldCopy).absoluteFilePath(),
          "a lincupl.dl outside the installation is stored as its path", QSettings().value(key).toString());
    check(ToolPaths::activeDeviceLibrary() == QFileInfo(oldCopy).canonicalFilePath(),
          "an existing lincupl.dl stays chosen", ToolPaths::activeDeviceLibrary());
    check(QFile::remove(oldCopy), "remove the lincupl.dl copy");
    check(ToolPaths::activeDeviceLibrary() == QFileInfo(newCopy).canonicalFilePath(),
          "a removed lincupl.dl is replaced by the fusecraft.dl beside it", ToolPaths::activeDeviceLibrary());
    check(QSettings().value(key).toString() == newCopy, "the setting now names fusecraft.dl",
          QSettings().value(key).toString());
    check(ToolPaths::missingDeviceLibrary().isEmpty(), "the replaced library is not missing");
    check(QFileInfo(newCopy).isFile() && QFileInfo(bundled).isFile(), "nothing is deleted");
    check(LibrarySetting::migrate(newCopy, appDir) == newCopy, "the stored fusecraft.dl stays as it is");
    // Without a fusecraft.dl beside it, a missing lincupl.dl is reported.
    const QString lonely = temp.filePath(QStringLiteral("lonely/lincupl.dl"));
    QSettings().setValue(key, lonely);
    check(ToolPaths::missingDeviceLibrary() == lonely, "a lone missing lincupl.dl is reported missing",
          ToolPaths::missingDeviceLibrary());
    check(QSettings().value(key).toString() == lonely, "a lone missing lincupl.dl stays stored");
    ToolPaths::setActiveDeviceLibrary(QString());

    // An installation with the library under its LinCUPL names only
    const QDir older(temp.filePath(QStringLiteral("older/share/fusecraft")));
    QDir().mkpath(older.path());
    const QString olderDl = older.filePath(QStringLiteral("lincupl.dl"));
    check(QFile::copy(bundled, olderDl), "stage lincupl.dl alone");
    check(QFile::copy(QDir(share).filePath(QStringLiteral("fusecraft.cat")),
                      older.filePath(QStringLiteral("lincupl.cat"))),
          "stage lincupl.cat alone");
    qputenv("FUSECRAFT_SHARE", older.path().toLocal8Bit());
    check(ToolPaths::activeDeviceLibrary() == QFileInfo(olderDl).canonicalFilePath(),
          "lincupl.dl is used where there is no fusecraft.dl", ToolPaths::activeDeviceLibrary());
    check(ToolPaths::findDeviceCategories() ==
              QFileInfo(older.filePath(QStringLiteral("lincupl.cat"))).canonicalFilePath(),
          "lincupl.cat is used where there is no fusecraft.cat", ToolPaths::findDeviceCategories());
    check(QFile::copy(bundled, older.filePath(QStringLiteral("fusecraft.dl"))), "add fusecraft.dl");
    check(QFileInfo(ToolPaths::activeDeviceLibrary()).fileName() == QStringLiteral("fusecraft.dl"),
          "fusecraft.dl comes before lincupl.dl", ToolPaths::activeDeviceLibrary());
    qputenv("FUSECRAFT_SHARE", share.toLocal8Bit());

    if (g_failures) {
        std::fprintf(stderr, "%d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: %d device library setting checks\n", g_checks);
    return 0;
}
