// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include <QMap>
#include <QString>
#include <QStringList>

struct VerilogProject {
    QString top;
    QString device;
    QStringList sources;
    QString pinFile;
    QStringList includeDirectories;
    QMap<QString, QString> defines;

    static bool isSource(const QString &path);
    static bool isDesign(const QString &path);
    static QString companion(const QString &source, const QString &suffix);
    static VerilogProject defaults(const QString &source);
    static bool load(const QString &source, VerilogProject *project, QString *error = nullptr);
    bool validate(const QString &source, QString *error = nullptr) const;
    bool save(const QString &source, QString *error = nullptr) const;
    QStringList arguments(const QString &source) const;
    QStringList inputFiles(const QString &source) const;
};
