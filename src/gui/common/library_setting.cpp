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

// A library named lincupl.dl is LinCUPL's build of the library that comes
// with FuseCraft, which FuseCraft 3.0 renamed fusecraft.dl and no longer
// uses: the fusecraft.dl beside it if there is one, else the default
// marker.  Empty for any other library.
QString replacementForLinCuplLibrary(const QString &path) {
    const QFileInfo info(cleaned(path));
    if (info.fileName().compare(QStringLiteral("lincupl.dl"), Qt::CaseInsensitive) != 0) {
        return QString();
    }
    const QString renamed = QDir(info.path()).filePath(QStringLiteral("fusecraft.dl"));
    return QFileInfo(renamed).isFile() ? QFileInfo(renamed).absoluteFilePath() : defaultValue();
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
    // The library of an installation prefix or a build tree, also the one a
    // LinCUPL installation stored under its LinCUPL name (a stored path to
    // it becomes the default marker)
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
    const QString replacement = replacementForLinCuplLibrary(QFileInfo(value).absoluteFilePath());
    if (!replacement.isEmpty()) {
        return replacement;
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
    // A copy of the library under its LinCUPL name, lincupl.dl, is never
    // used, whether or not it is still there
    const QString replacement = replacementForLinCuplLibrary(value);
    return replacement.isEmpty() ? value : replacement;
}

} // namespace LibrarySetting
