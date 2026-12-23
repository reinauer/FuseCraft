#include "tool_paths.h"
#include "../common/environment.h"

#include "../common/library_setting.h"
#include "../common/source_tree.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

namespace ToolPaths {

namespace {

QStringList candidateRootDirs() {
    QStringList roots;
    auto addAncestors = [&roots](const QString &startPath) {
        if (startPath.isEmpty()) {
            return;
        }
        QDir dir(startPath);
        for (int depth = 0; depth < 6 && dir.exists(); ++depth) {
            const QString clean = QDir::cleanPath(dir.absolutePath());
            if (!roots.contains(clean)) {
                roots.append(clean);
            }
            if (!dir.cdUp()) {
                break;
            }
        }
    };

    if (QCoreApplication::instance()) {
        addAncestors(QDir(QCoreApplication::applicationDirPath())
                         .filePath(QStringLiteral("../Resources")));
        addAncestors(QCoreApplication::applicationDirPath());
    }
    addAncestors(QDir::currentPath());

    const QString envShare = fusecraftEnvironment("FUSECRAFT_SHARE");
    if (!envShare.isEmpty()) {
        addAncestors(envShare);
    }

    // Run from the build tree: the source tree and its build/ directory
    addAncestors(SourceTree::root());
    return roots;
}

bool isExecutableFile(const QString &path) {
    if (path.isEmpty()) {
        return false;
    }
    QFileInfo fi(path);
    return fi.exists() && fi.isFile() && fi.isExecutable();
}

QString findDataFile(const QStringList &relativeNames) {
    const QString envShare = fusecraftEnvironment("FUSECRAFT_SHARE");
    if (!envShare.isEmpty()) {
        for (const QString &rel : relativeNames) {
            const QString fname = QFileInfo(rel).fileName();
            QFileInfo direct(QDir(envShare).filePath(fname));
            if (direct.exists() && direct.isFile()) {
                return direct.canonicalFilePath();
            }
        }
    }

    const QStringList roots = candidateRootDirs();
    for (const QString &root : roots) {
        QDir d(root);
        for (const QString &rel : relativeNames) {
            QFileInfo fi(d.filePath(rel));
            if (fi.exists() && fi.isFile()) {
                return fi.canonicalFilePath();
            }
        }
    }
    return QString();
}

QString applicationDir() {
    return QCoreApplication::instance() ? QCoreApplication::applicationDirPath() : QString();
}

const QString kDeviceLibraryKey = QStringLiteral("paths/deviceLibrary");

} // namespace

QString storedDeviceLibrary() {
    QSettings settings;
    const QString stored = settings.value(kDeviceLibraryKey).toString().trimmed();
    const QString migrated = LibrarySetting::migrate(stored, applicationDir());
    if (migrated != stored) {
        settings.setValue(kDeviceLibraryKey, migrated);
    }
    return LibrarySetting::isDefault(migrated) ? QString() : migrated;
}

QString missingDeviceLibrary() {
    const QString stored = storedDeviceLibrary();
    return !stored.isEmpty() && !QFileInfo(stored).isFile() ? stored : QString();
}

QString customBinDir() {
    QSettings settings;
    return settings.value(QStringLiteral("paths/customBinDir")).toString().trimmed();
}

void setCustomBinDir(const QString &dirPath) {
    QSettings settings;
    settings.setValue(QStringLiteral("paths/customBinDir"), dirPath.trimmed());
}

QString findExecutable(const QString &toolName) {
#ifdef Q_OS_WIN
    const QString exeName = toolName.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)
                                ? toolName
                                : (toolName + QStringLiteral(".exe"));
#else
    const QString exeName = toolName;
#endif

#ifdef FUSECRAFT_APP_STORE
    const QString bundled = QDir(QCoreApplication::applicationDirPath()).filePath(exeName);
    return isExecutableFile(bundled) && !QFileInfo(bundled).isSymLink() ? bundled : QString();
#endif
    const QString customDir = customBinDir();
    if (!customDir.isEmpty()) {
        const QString customCandidate = QDir(customDir).filePath(exeName);
        if (isExecutableFile(customCandidate)) {
            return QFileInfo(customCandidate).canonicalFilePath();
        }
    }

    if (QCoreApplication::instance()) {
        const QDir appDir(QCoreApplication::applicationDirPath());
        const QStringList localRel = {
            exeName,
            QStringLiteral("../bin/") + exeName,
            QStringLiteral("../../bin/") + exeName,
        };
        for (const QString &rel : localRel) {
            const QString p = appDir.filePath(rel);
            if (isExecutableFile(p)) {
                return QFileInfo(p).canonicalFilePath();
            }
        }
    }

    const QStringList subDirs = {
        QStringLiteral("bin"),
        QStringLiteral("build/bin"),
        QStringLiteral("build"),
        QStringLiteral("src/gui/fusecraft"),
    };
    for (const QString &root : candidateRootDirs()) {
        const QDir d(root);
        if (isExecutableFile(d.filePath(exeName))) {
            return QFileInfo(d.filePath(exeName)).canonicalFilePath();
        }
        for (const QString &sub : subDirs) {
            const QString candidate = d.filePath(sub + QLatin1Char('/') + exeName);
            if (isExecutableFile(candidate)) {
                return QFileInfo(candidate).canonicalFilePath();
            }
        }
    }

    const QString fromPath = QStandardPaths::findExecutable(exeName);
    if (isExecutableFile(fromPath)) {
        return fromPath;
    }
    return QString();
}

QStringList findDeviceLibraries() {
    QStringList result;
    auto addIfValid = [&result](const QString &path) {
        if (path.isEmpty()) {
            return;
        }
        QFileInfo fi(path);
        if (fi.exists() && fi.isFile()) {
            const QString canon = fi.canonicalFilePath();
            if (!canon.isEmpty() && !result.contains(canon)) {
                result.append(canon);
            }
        }
    };

    addIfValid(storedDeviceLibrary());

    const QString envLib = qEnvironmentVariable("LIBCUPL");
    addIfValid(envLib);

    // Only FuseCraft's own library is searched for.  WinCUPL's Atmel.dl and
    // cupl.dl are not part of FuseCraft; they are listed when chosen with
    // Browse... (paths/deviceLibrary) or named by LIBCUPL.
    const QString envShare = fusecraftEnvironment("FUSECRAFT_SHARE");
    // In each place fusecraft.dl comes before lincupl.dl, its LinCUPL name.
    if (!envShare.isEmpty()) {
        addIfValid(QDir(envShare).filePath(QStringLiteral("fusecraft.dl")));
        addIfValid(QDir(envShare).filePath(QStringLiteral("lincupl.dl")));
    }

    const QStringList relCandidates = {
        QStringLiteral("fusecraft.dl"),
        QStringLiteral("lincupl.dl"),
        QStringLiteral("../share/fusecraft/fusecraft.dl"),
        QStringLiteral("../share/fusecraft/lincupl.dl"),
        QStringLiteral("share/fusecraft/fusecraft.dl"),
        QStringLiteral("share/fusecraft/lincupl.dl"),
        // where LinCUPL 2.x installed it
        QStringLiteral("../share/lincupl/lincupl.dl"),
        QStringLiteral("share/lincupl/lincupl.dl"),
    };

    for (const QString &root : candidateRootDirs()) {
        const QDir d(root);
        for (const QString &rel : relCandidates) {
            addIfValid(d.filePath(rel));
        }
    }

    return result;
}

QString activeDeviceLibrary() {
    // A chosen library that is missing falls back to the default one;
    // missingDeviceLibrary() tells the user.
    const QString saved = storedDeviceLibrary();
    if (!saved.isEmpty() && QFileInfo(saved).isFile()) {
        return QFileInfo(saved).canonicalFilePath();
    }

    const QString envLib = qEnvironmentVariable("LIBCUPL");
    if (!envLib.isEmpty() && QFileInfo::exists(envLib)) {
        return QFileInfo(envLib).canonicalFilePath();
    }

    // fusecraft.dl, compiled from devices/ when FuseCraft is built, or
    // lincupl.dl, its LinCUPL name
    const QStringList libs = findDeviceLibraries();
    for (const QString &lib : libs) {
        const QString name = QFileInfo(lib).fileName();
        if (name.compare(QStringLiteral("fusecraft.dl"), Qt::CaseInsensitive) == 0 ||
            name.compare(QStringLiteral("lincupl.dl"), Qt::CaseInsensitive) == 0) {
            return lib;
        }
    }
    return libs.isEmpty() ? QString() : libs.first();
}

void setActiveDeviceLibrary(const QString &path) {
    QSettings settings;
    const QString value = LibrarySetting::forStorage(path, applicationDir());
    if (value.isEmpty()) {
        settings.remove(kDeviceLibraryKey);
    } else {
        settings.setValue(kDeviceLibraryKey, value);
    }
}

QString findAtmelCat() {
    return findDataFile({
        QStringLiteral("Atmel.cat"),
        QStringLiteral("../share/fusecraft/Atmel.cat"),
        QStringLiteral("share/fusecraft/Atmel.cat"),
        QStringLiteral("../share/lincupl/Atmel.cat"),
        QStringLiteral("share/lincupl/Atmel.cat"),
    });
}

QString findDeviceCategories() {
    // Search every location for fusecraft.cat (in each place before
    // lincupl.cat, its LinCUPL name) before falling back to Atmel.cat
    const QString own = findDataFile({
        QStringLiteral("fusecraft.cat"),
        QStringLiteral("lincupl.cat"),
        QStringLiteral("../share/fusecraft/fusecraft.cat"),
        QStringLiteral("../share/fusecraft/lincupl.cat"),
        QStringLiteral("share/fusecraft/fusecraft.cat"),
        QStringLiteral("share/fusecraft/lincupl.cat"),
        QStringLiteral("../share/lincupl/lincupl.cat"),
        QStringLiteral("share/lincupl/lincupl.cat"),
    });
    return own.isEmpty() ? findAtmelCat() : own;
}

QString findExamplesDir() {
    // FuseCraft's example designs: share/fusecraft/help/examples when installed
    // or built, doc/help/examples in a source tree
    const QString envShare = fusecraftEnvironment("FUSECRAFT_SHARE");
    if (!envShare.isEmpty()) {
        QFileInfo fi(QDir(envShare).filePath(QStringLiteral("help/examples")));
        if (fi.isDir()) {
            return fi.canonicalFilePath();
        }
    }
    for (const QString &root : candidateRootDirs()) {
        const QDir d(root);
        const QStringList rels = {
            QStringLiteral("../share/fusecraft/help/examples"),
            QStringLiteral("share/fusecraft/help/examples"),
            QStringLiteral("../share/lincupl/help/examples"),
            QStringLiteral("share/lincupl/help/examples"),
            QStringLiteral("doc/help/examples"),
        };
        for (const QString &rel : rels) {
            QFileInfo fi(d.filePath(rel));
            if (fi.exists() && fi.isDir()) {
                return fi.canonicalFilePath();
            }
        }
    }
    return QString();
}

QString findMacroDir() {
    const QString envShare = fusecraftEnvironment("FUSECRAFT_SHARE");
    if (!envShare.isEmpty()) {
        QFileInfo fi(QDir(envShare).filePath(QStringLiteral("Macro")));
        if (fi.isDir()) {
            return fi.canonicalFilePath();
        }
    }
    for (const QString &root : candidateRootDirs()) {
        const QDir d(root);
        const QStringList rels = {
            QStringLiteral("../share/fusecraft/Macro"),
            QStringLiteral("share/fusecraft/Macro"),
            QStringLiteral("../share/lincupl/Macro"),
            QStringLiteral("share/lincupl/Macro"),
        };
        for (const QString &rel : rels) {
            QFileInfo fi(d.filePath(rel));
            if (fi.exists() && fi.isDir()) {
                return fi.canonicalFilePath();
            }
        }
    }
    return QString();
}

} // namespace ToolPaths
