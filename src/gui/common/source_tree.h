#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>

// The source tree of a program run from its build tree, where the build
// writes its path to <program>.source-tree beside the program
// (source_tree.cmake).  Empty for an installed or packaged program: it has
// no such file, and the path is never compiled in.
namespace SourceTree {

inline QString root() {
    if (!QCoreApplication::instance()) {
        return QString();
    }
    const QFileInfo program(QCoreApplication::applicationFilePath());
    QFile file(program.dir().filePath(program.completeBaseName() + QStringLiteral(".source-tree")));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return QString();
    }
    const QString path = QString::fromUtf8(file.readLine()).trimmed();
    return !path.isEmpty() && QFileInfo(path).isDir() ? QDir::cleanPath(path) : QString();
}

} // namespace SourceTree
