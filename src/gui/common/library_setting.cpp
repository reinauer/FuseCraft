#include "library_setting.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

namespace LibrarySetting {

namespace {

// For matching only: '/' separators (also for a Windows path stored on
// another system), no "." or ".." parts
QString cleaned(const QString &path) {
    QString p = path.trimmed();
    p.replace(QLatin1Char('\\'), QLatin1Char('/'));
    return QDir::cleanPath(p);
}

bool startsWithDirectory(const QString &path, const QString &directory) {
    return !directory.isEmpty() &&
           path.startsWith(directory + QLatin1Char('/'), Qt::CaseInsensitive);
}

// The .app bundle the program runs from, if it runs from one
QString runningBundle(const QString &applicationDir) {
    const QString dir = cleaned(applicationDir);
    static const QRegularExpression macos(QStringLiteral("^(.+\\.app)/Contents/MacOS$"),
                                          QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch match = macos.match(dir);
    return match.hasMatch() ? match.captured(1) : QString();
}

} // namespace

QString defaultValue() {
    return QStringLiteral("default");
}

bool isDefault(const QString &stored) {
    const QString value = stored.trimmed();
    return value.isEmpty() || value == defaultValue();
}

bool isInInstallation(const QString &path, const QString &applicationDir) {
    const QString p = cleaned(path);
    if (p.isEmpty() || p == QStringLiteral(".")) {
        return false;
    }
    // A disk image of FuseCraft, mounted as /Volumes/FuseCraft, "FuseCraft 1", ...,
    // or of LinCUPL before the rename
    static const QRegularExpression volume(QStringLiteral("^/Volumes/(FuseCraft|LinCUPL)[^/]*/"),
                                           QRegularExpression::CaseInsensitiveOption);
    if (volume.match(p).hasMatch()) {
        return true;
    }
    // A FuseCraft (or LinCUPL) application bundle wherever it is, also renamed
    static const QRegularExpression bundle(
        QStringLiteral("(^|/)[^/]*(fusecraft|lincupl)[^/]*\\.app/Contents/|"
                       "\\.app/Contents/Resources/share/(fusecraft|lincupl)/"),
        QRegularExpression::CaseInsensitiveOption);
    if (bundle.match(p).hasMatch() || startsWithDirectory(p, runningBundle(applicationDir))) {
        return true;
    }
    // The library of an installation prefix or a build tree, also under its
    // LinCUPL name
    const QFileInfo info(p);
    return (info.fileName().compare(QStringLiteral("fusecraft.dl"), Qt::CaseInsensitive) == 0 ||
            info.fileName().compare(QStringLiteral("lincupl.dl"), Qt::CaseInsensitive) == 0) &&
           (info.path().endsWith(QStringLiteral("/share/fusecraft"), Qt::CaseInsensitive) ||
            info.path().endsWith(QStringLiteral("/share/lincupl"), Qt::CaseInsensitive));
}

QString forStorage(const QString &chosen, const QString &applicationDir) {
    const QString value = chosen.trimmed();
    if (value.isEmpty()) {
        return QString();
    }
    if (value == defaultValue() || isInInstallation(QFileInfo(value).absoluteFilePath(), applicationDir)) {
        return defaultValue();
    }
    return QFileInfo(value).absoluteFilePath();
}

QString migrate(const QString &stored, const QString &applicationDir) {
    const QString value = stored.trimmed();
    if (isDefault(value)) {
        return value;
    }
    if (isInInstallation(value, applicationDir)) {
        return defaultValue();
    }
    // A copy of the library, which LinCUPL called lincupl.dl: once that is
    // gone, the fusecraft.dl beside it
    const QFileInfo info(value);
    if (info.fileName().compare(QStringLiteral("lincupl.dl"), Qt::CaseInsensitive) == 0 && !info.exists()) {
        const QString renamed = QDir(info.path()).filePath(QStringLiteral("fusecraft.dl"));
        if (QFileInfo(renamed).isFile()) {
            return renamed;
        }
    }
    return value;
}

} // namespace LibrarySetting
