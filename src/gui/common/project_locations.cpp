// SPDX-License-Identifier: BSD-2-Clause
// Where file dialogs start and where new files are saved: never in the
// process's current directory, which in the App Sandbox is the app's
// private container (App Review guideline 2.4.5).
#include "project_access.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QSettings>

#ifdef Q_OS_MACOS
#include <pwd.h>
#include <unistd.h>
#endif

namespace ProjectAccess {
namespace {
const char *const kLastFolder = "dialogs/lastFolder";

bool usableFolder(const QString &folder) {
    if (folder.isEmpty()) return false;
    const QFileInfo info(QDir::fromNativeSeparators(folder));
    const QString container = privateFolder();
    return info.isAbsolute() && info.isDir() &&
           (container.isEmpty() || !containsPath(container, info.absoluteFilePath()));
}
}

QString homeFolder() {
#ifdef Q_OS_MACOS
    if (enabled()) {
        const struct passwd *account = getpwuid(getuid());
        if (account && account->pw_dir && *account->pw_dir)
            return QDir::cleanPath(QFile::decodeName(account->pw_dir));
    }
#endif
    return QDir::cleanPath(QDir::homePath());
}

QString privateFolder() { return enabled() ? QDir::cleanPath(QDir::homePath()) : QString(); }

QString startFolder(const QString &preferred) {
    if (usableFolder(preferred))
        return QDir::cleanPath(QFileInfo(QDir::fromNativeSeparators(preferred)).absoluteFilePath());
    const QString last = QSettings().value(QLatin1String(kLastFolder)).toString();
    if (usableFolder(last)) return QDir::cleanPath(last);
    return homeFolder();
}

QString startPath(const QString &path, const QString &folder) {
    const QFileInfo file(QDir::fromNativeSeparators(path.trimmed()));
    if (file.isAbsolute() && usableFolder(file.absolutePath()))
        return QDir::cleanPath(file.absoluteFilePath());
    const QString start = startFolder(folder);
    return file.fileName().isEmpty() ? start : QDir(start).filePath(file.fileName());
}

void rememberFolder(const QString &path) {
    if (path.isEmpty()) return;
    const QFileInfo info(QDir::fromNativeSeparators(path));
    const QString folder = info.isDir() ? info.absoluteFilePath() : info.absolutePath();
    // The examples inside the app are opened, but nothing is saved there.
    const QString program = QCoreApplication::instance() ? QCoreApplication::applicationDirPath() : QString();
    const bool inBundle = program.endsWith(QStringLiteral(".app/Contents/MacOS")) &&
                          containsPath(QDir::cleanPath(program + QStringLiteral("/../..")), folder);
    if (!inBundle && usableFolder(folder)) QSettings().setValue(QLatin1String(kLastFolder), QDir::cleanPath(folder));
}

QString saveLocation(QWidget *parent, const QString &title, const QString &typed,
                     const QString &chosen, const QString &folder, const QString &filter,
                     bool confirmOverwrite) {
    const QString path = QDir::fromNativeSeparators(typed.trimmed());
    if (!path.isEmpty() && QFileInfo(path).isAbsolute()) {
        const QString clean = QDir::cleanPath(path);
        if (!enabled() || (!chosen.isEmpty() && clean == QDir::cleanPath(QDir::fromNativeSeparators(chosen))) ||
            ensureFile(clean, parent, nullptr, false, true))
            return clean;
    }
    QFileDialog::Options options;
    if (!confirmOverwrite) options |= QFileDialog::DontConfirmOverwrite;
    const QString selected = QFileDialog::getSaveFileName(parent, title, startPath(path, folder), filter,
                                                          nullptr, options);
    if (selected.isEmpty()) return QString();
    selectedSaveFile(selected);
    rememberFolder(selected);
    return selected;
}
}
