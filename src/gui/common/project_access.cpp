// SPDX-License-Identifier: BSD-2-Clause
#include "project_access.h"
#include <QDir>
#include <QFileDialog>

namespace ProjectAccess {
void selectedSaveFile(const QString &) {}
void initialize() {}
void shutdown() {}
bool enabled() { return false; }
bool ensureDirectory(const QString &, QWidget *, QString *, bool, bool) { return true; }
bool ensureFile(const QString &, QWidget *, QString *, bool, bool) { return true; }
QString chooseDirectory(QWidget *parent, const QString &initial) {
    const QString folder = QFileDialog::getExistingDirectory(parent, QStringLiteral("Open Project Folder"),
                                                             startFolder(initial));
    rememberFolder(folder);
    return folder;
}
bool prepareChild(QProcessEnvironment &, QString *) { return true; }
}
