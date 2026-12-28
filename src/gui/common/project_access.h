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

// The user's home folder.  In the App Sandbox HOME, QDir::homePath() and
// the current directory all name the app's private container, which users
// do not see; this is the account's real home folder, for file dialogs to
// start in.
QString homeFolder();
// The app's private container in the App Sandbox, else an empty string.
// It is for settings and caches: no user file is written there.
QString privateFolder();
// The folder a file dialog starts in: preferred when that is an existing
// folder outside privateFolder(), else the folder last chosen in a file
// dialog, else homeFolder().  Never the process's current directory.
QString startFolder(const QString &preferred = QString());
// The initial selection of a file dialog: path when its folder is a
// startFolder(), else its file name in startFolder(folder).
QString startPath(const QString &path, const QString &folder = QString());
// Remembers the folder of a file or folder chosen in a file dialog.
void rememberFolder(const QString &path);
// The file to write a new document to, for a path entered in a dialog
// field; chosen is what a Save panel returned for that field, if anything.
// A typed path only suggests the file: the Save panel opens with it when it
// is relative, and in the App Sandbox also when it was not chosen there and
// is not in a folder the user granted.  Empty when the user cancels.
// confirmOverwrite = false for a file that is appended to.
QString saveLocation(QWidget *parent, const QString &title, const QString &typed,
                     const QString &chosen, const QString &folder, const QString &filter,
                     bool confirmOverwrite = true);
bool prepareChild(QProcessEnvironment &environment, QString *error = nullptr);
}
