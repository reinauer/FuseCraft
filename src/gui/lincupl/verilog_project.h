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
    // An ABEL-HDL module (.abl) that cupl translates; see doc/abel.md.
    static bool isAbel(const QString &path);
    // A GALasm (galette) source that cupl translates; see doc/galasm.md.
    // It is a .pld file whose first line that is not blank or a ';' comment
    // names the GAL, as cupl recognises it.
    static bool isGalasm(const QString &path);
    static bool isGalasmText(const QByteArray &text);
    // A PALASM, GALasm or ABEL-HDL source: cupl writes its CUPL text next to it.
    static bool isTranslated(const QString &path);
    // "PALASM", "GALasm" or "ABEL-HDL" for a translated source.
    static QString translatedLanguage(const QString &path);
    // The CUPL text cupl compiles for a design: <name>.synth for RTL and
    // ABEL-HDL sources, <name>.cupl for PALASM and GALasm, else the design itself.
    static QString cuplText(const QString &source);
    static QString companion(const QString &source, const QString &suffix);
    static VerilogProject defaults(const QString &source);
    static bool load(const QString &source, VerilogProject *project, QString *error = nullptr);
    bool validate(const QString &source, QString *error = nullptr) const;
    bool save(const QString &source, QString *error = nullptr) const;
    QStringList arguments(const QString &source) const;
    QStringList inputFiles(const QString &source) const;
};
