// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include <QMap>
#include <QList>
#include <QString>
#include <QStringList>

struct VerilogProject {
    struct LibrarySource {
        QString library;
        QString path;
        bool operator==(const LibrarySource &other) const {
            return library == other.library && path == other.path;
        }
    };
    QString top;
    QString device;
    QStringList sources;
    QString pinFile;
    QStringList includeDirectories;
    QMap<QString, QString> defines;
    QString architecture;
    QString vhdlStandard = QStringLiteral("08");
    QString workLibrary = QStringLiteral("work");
    QMap<QString, QString> generics;
    QList<LibrarySource> librarySources;

    static bool isVhdl(const QString &path);
    static bool isSource(const QString &path);
    static bool isDesign(const QString &path);
    // A PALASM source (.pds) that cupl translates; see doc/palasm.md.
    static bool isPalasm(const QString &path);
    static QString companion(const QString &source, const QString &suffix);
    static VerilogProject defaults(const QString &source);
    static bool load(const QString &source, VerilogProject *project, QString *error = nullptr);
    bool validate(const QString &source, QString *error = nullptr) const;
    bool save(const QString &source, QString *error = nullptr) const;
    QStringList arguments(const QString &source) const;
    QStringList inputFiles(const QString &source) const;
};
