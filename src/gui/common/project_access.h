// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include <QString>
#include <QByteArray>

class QWidget;
class QProcessEnvironment;

namespace ProjectAccess {
// Grants remain active while the app and its compiler jobs use the project.
// shutdown() balances every acquired scope before QApplication is destroyed.
void initialize();
void shutdown();
bool enabled();
bool containsPath(const QString &directory, const QString &path);
bool coversPath(const QString &resource, bool directory, const QString &path);
// Call only for a path returned by the native save panel. A new file has
// no bookmark until it has been written; this records that exact selection.
void selectedSaveFile(const QString &file);
bool writeFile(const QString &file, const QByteArray &contents, QString *error = nullptr);
bool ensureDirectory(const QString &directory, QWidget *parent = nullptr,
                     QString *error = nullptr, bool interactive = true, bool writing = true);
bool ensureFile(const QString &file, QWidget *parent = nullptr,
                QString *error = nullptr, bool interactive = true,
                bool writing = false);
QString chooseDirectory(QWidget *parent, const QString &initial = QString());
bool prepareChild(QProcessEnvironment &environment, QString *error = nullptr);
}
