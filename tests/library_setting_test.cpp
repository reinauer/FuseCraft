// The device library setting: the library that comes with FuseCraft is stored
// as "default", other libraries as absolute paths, and a stored value is used
// as it is.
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

void checkInstallation(const char *path, bool expected, const char *appDir = "/usr/local/bin") {
    const bool got = LibrarySetting::isInInstallation(QString::fromUtf8(path), QString::fromUtf8(appDir));
    check(got == expected, path, got ? QStringLiteral("-> in the installation") : QStringLiteral("-> outside"));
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

    // Files of a FuseCraft installation, stored as the default marker
    checkInstallation("/Volumes/FuseCraft/FuseCraft.app/Contents/Resources/share/fusecraft/fusecraft.dl", true);
    checkInstallation("/Volumes/FuseCraft 1/FuseCraft.app/Contents/Resources/share/fusecraft/Atmel.dl", true);
    checkInstallation("/Applications/FuseCraft.app/Contents/Resources/share/fusecraft/fusecraft.dl", true);
    checkInstallation("/Users/me/Downloads/FuseCraft 2.app/Contents/Resources/share/fusecraft/Atmel.dl", true);
    checkInstallation("/Users/me/Tools.app/Contents/Resources/share/fusecraft/fusecraft.dl", true);
    checkInstallation("/Users/me/Apps/My Tools.app/Contents/Resources/custom.dl", true,
                      "/Users/me/Apps/My Tools.app/Contents/MacOS");
    checkInstallation("/usr/local/share/fusecraft/fusecraft.dl", true);
    checkInstallation("/home/me/fusecraft/build/share/fusecraft/fusecraft.dl", true);
    checkInstallation("C:\\Program Files\\FuseCraft\\share\\fusecraft\\FUSECRAFT.DL", true);
    // Libraries outside an installation, stored as their paths
    checkInstallation("/usr/local/share/fusecraft/Atmel.dl", false);
    checkInstallation("/home/me/libs/fusecraft.dl", false);
    checkInstallation("/home/me/wincupl/Atmel.dl", false);
    checkInstallation("/Volumes/Data/libs/cupl.dl", false);
    checkInstallation("/Users/me/Apps/Other.app/Contents/Resources/x.dl", false,
                      "/Users/me/Apps/My Tools.app/Contents/MacOS");
    checkInstallation("C:/WinCUPL/Shared/Atmel.dl", false);
    // LinCUPL's installations are not FuseCraft's
    checkInstallation("/Volumes/LinCUPL/LinCUPL.app/Contents/Resources/share/lincupl/lincupl.dl", false);
    checkInstallation("/Applications/LinCUPL.app/Contents/Resources/share/lincupl/Atmel.dl", false);
    checkInstallation("/usr/local/share/lincupl/lincupl.dl", false);
    checkInstallation("C:\\Program Files\\FuseCraft\\share\\fusecraft\\LINCUPL.DL", false);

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

    // A stored path is used as it is: LinCUPL's disk image is a missing
    // library like any other, and the setting is left alone.
    const QString oldImage = QStringLiteral("/Volumes/LinCUPL/LinCUPL.app/Contents/Resources/share/lincupl/lincupl.dl");
    QSettings().setValue(key, oldImage);
    check(ToolPaths::activeDeviceLibrary() == canonical, "a missing stored library uses the bundled one",
          ToolPaths::activeDeviceLibrary());
    check(ToolPaths::missingDeviceLibrary() == oldImage, "a missing stored library is reported missing",
          ToolPaths::missingDeviceLibrary());
    check(QSettings().value(key).toString() == oldImage, "a stored path is not rewritten",
          QSettings().value(key).toString());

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

    // A library the user chose is read whatever its name, also lincupl.dl
    const QString chosenCopy = QFileInfo(temp.filePath(QStringLiteral("copies/lincupl.dl"))).absoluteFilePath();
    QDir().mkpath(QFileInfo(chosenCopy).path());
    check(QFile::copy(bundled, chosenCopy), "copy the library as lincupl.dl");
    ToolPaths::setActiveDeviceLibrary(chosenCopy);
    check(QSettings().value(key).toString() == chosenCopy, "a chosen lincupl.dl is stored as its path",
          QSettings().value(key).toString());
    check(ToolPaths::activeDeviceLibrary() == QFileInfo(chosenCopy).canonicalFilePath(),
          "a chosen lincupl.dl is used", ToolPaths::activeDeviceLibrary());
    ToolPaths::setActiveDeviceLibrary(QString());

    // An installation with the library under its LinCUPL names only: they
    // are not found, FuseCraft 3.0 looks for fusecraft.dl and fusecraft.cat
    const QDir older(temp.filePath(QStringLiteral("older/share/fusecraft")));
    QDir().mkpath(older.path());
    const QString olderDl = older.filePath(QStringLiteral("lincupl.dl"));
    const QString olderCat = older.filePath(QStringLiteral("lincupl.cat"));
    check(QFile::copy(bundled, olderDl), "stage lincupl.dl alone");
    check(QFile::copy(QDir(share).filePath(QStringLiteral("fusecraft.cat")), olderCat), "stage lincupl.cat alone");
    qputenv("FUSECRAFT_SHARE", older.path().toLocal8Bit());
    check(QFileInfo(ToolPaths::activeDeviceLibrary()).fileName() != QStringLiteral("lincupl.dl"),
          "lincupl.dl is not used where there is no fusecraft.dl", ToolPaths::activeDeviceLibrary());
    check(!ToolPaths::findDeviceLibraries().contains(QFileInfo(olderDl).canonicalFilePath()),
          "lincupl.dl is not offered where there is no fusecraft.dl");
    check(ToolPaths::findDeviceCategories() != QFileInfo(olderCat).canonicalFilePath(),
          "lincupl.cat is not used where there is no fusecraft.cat", ToolPaths::findDeviceCategories());
    check(QFile::copy(bundled, older.filePath(QStringLiteral("fusecraft.dl"))), "add fusecraft.dl");
    check(ToolPaths::activeDeviceLibrary() ==
              QFileInfo(older.filePath(QStringLiteral("fusecraft.dl"))).canonicalFilePath(),
          "the fusecraft.dl of FUSECRAFT_SHARE is used", ToolPaths::activeDeviceLibrary());
    qputenv("FUSECRAFT_SHARE", share.toLocal8Bit());

    if (g_failures) {
        std::fprintf(stderr, "%d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: %d device library setting checks\n", g_checks);
    return 0;
}
