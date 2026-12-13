// SPDX-License-Identifier: BSD-2-Clause
#include "verilog_project.h"
#include "../common/project_access.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

namespace {
bool fail(QString *error, const QString &message) {
    if (error) *error = message;
    return false;
}

bool portablePath(const QString &path, bool directory = false) {
    if (directory && path == QStringLiteral(".")) return true;
    if (path.isEmpty() || QDir::isAbsolutePath(path) || path.contains(QLatin1Char('\\')) ||
        path.contains(QLatin1Char(':'))) return false;
    for (const QChar c : path)
        if (c.unicode() < 32 || c.unicode() == 127) return false;
    for (const QString &part : path.split(QLatin1Char('/')))
        if (part.isEmpty() || part == QStringLiteral(".") || part == QStringLiteral(".."))
            return false;
    return true;
}

bool readStrings(const QJsonObject &object, const QString &key, QStringList *result,
                 QString *error) {
    if (!object.contains(key)) return true;
    if (!object.value(key).isArray())
        return fail(error, QStringLiteral("%1 must be an array of paths.").arg(key));
    result->clear();
    for (const auto value : object.value(key).toArray()) {
        if (!value.isString())
            return fail(error, QStringLiteral("%1 must contain only paths.").arg(key));
        result->append(value.toString());
    }
    return true;
}
} // namespace

bool VerilogProject::isSource(const QString &path) {
    const auto suffix = QFileInfo(path).suffix();
    return suffix.compare(QStringLiteral("v"), Qt::CaseInsensitive) == 0 ||
           suffix.compare(QStringLiteral("sv"), Qt::CaseInsensitive) == 0;
}

bool VerilogProject::isDesign(const QString &path) {
    return isSource(path) ||
           QFileInfo(path).suffix().compare(QStringLiteral("pld"), Qt::CaseInsensitive) == 0;
}

QString VerilogProject::companion(const QString &source, const QString &suffix) {
    const QFileInfo info(source);
    return info.dir().filePath(info.completeBaseName() + QLatin1Char('.') + suffix);
}

VerilogProject VerilogProject::defaults(const QString &source) {
    VerilogProject result;
    const QFileInfo info(source);
    result.top = info.completeBaseName();
    result.sources = {info.fileName()};
    result.pinFile = info.completeBaseName() + QStringLiteral(".pins");
    return result;
}

bool VerilogProject::load(const QString &source, VerilogProject *project, QString *error) {
    *project = defaults(source);
    QFile file(companion(source, QStringLiteral("rtl.json")));
    if (!file.exists()) return true;
    if (!file.open(QIODevice::ReadOnly)) return fail(error, file.errorString());
    if (file.size() > 1024 * 1024)
        return fail(error, QStringLiteral("Verilog project settings exceed 1 MiB."));
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(error, QStringLiteral("Invalid Verilog project settings: %1")
                    .arg(parseError.errorString()));
    const auto object = document.object();
    const QSet<QString> keys{QStringLiteral("top"), QStringLiteral("device"),
        QStringLiteral("sources"), QStringLiteral("pinFile"),
        QStringLiteral("includeDirectories"), QStringLiteral("defines")};
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!keys.contains(it.key()))
            return fail(error, QStringLiteral("Unknown Verilog project setting: %1").arg(it.key()));
    for (const QString &key : {QStringLiteral("top"), QStringLiteral("device"), QStringLiteral("pinFile")})
        if (object.contains(key) && !object.value(key).isString())
            return fail(error, QStringLiteral("%1 must be text.").arg(key));
    if (object.contains(QStringLiteral("top"))) project->top = object.value(QStringLiteral("top")).toString();
    if (object.contains(QStringLiteral("device"))) project->device = object.value(QStringLiteral("device")).toString();
    if (object.contains(QStringLiteral("pinFile"))) project->pinFile = object.value(QStringLiteral("pinFile")).toString();
    if (!readStrings(object, QStringLiteral("sources"), &project->sources, error) ||
        !readStrings(object, QStringLiteral("includeDirectories"), &project->includeDirectories, error))
        return false;
    if (object.contains(QStringLiteral("defines")) && !object.value(QStringLiteral("defines")).isObject())
        return fail(error, QStringLiteral("defines must be an object of names and values."));
    const auto defines = object.value(QStringLiteral("defines")).toObject();
    for (auto it = defines.constBegin(); it != defines.constEnd(); ++it) {
        if (!it.value().isString())
            return fail(error, QStringLiteral("The definition %1 must have a text value.").arg(it.key()));
        project->defines.insert(it.key(), it.value().toString());
    }
    return project->validate(source, error);
}

bool VerilogProject::validate(const QString &source, QString *error) const {
    static const QRegularExpression identifier(QStringLiteral("^[A-Za-z_][A-Za-z0-9_$]*$"));
    static const QRegularExpression macro(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*$"));
    static const QRegularExpression mnemonic(QStringLiteral("^[A-Za-z0-9_]+$"));
    if (!identifier.match(top).hasMatch())
        return fail(error, QStringLiteral("Enter the name of the top-level Verilog module."));
    if (!mnemonic.match(device).hasMatch())
        return fail(error, QStringLiteral("Choose a device from the device library."));
    if (!portablePath(pinFile))
        return fail(error, QStringLiteral("Choose a pin file inside the source folder."));
    if (sources.isEmpty() || !sources.contains(QFileInfo(source).fileName()))
        return fail(error, QStringLiteral("Source files must include %1.").arg(QFileInfo(source).fileName()));
    if (sources.size() > 65 || includeDirectories.size() > 64 || defines.size() > 64)
        return fail(error, QStringLiteral("A project supports up to 65 source files, 64 include folders and 64 definitions."));
    QSet<QString> seen;
    for (const auto &path : sources) {
        if (!portablePath(path) || !isSource(path))
            return fail(error, QStringLiteral("Source paths must be .v or .sv files inside the source folder: %1").arg(path));
        if (seen.contains(path)) return fail(error, QStringLiteral("Source is listed twice: %1").arg(path));
        seen.insert(path);
    }
    for (const auto &path : includeDirectories)
        if (!portablePath(path, true))
            return fail(error, QStringLiteral("Include folders must be inside the source folder: %1").arg(path));
    for (auto it = defines.constBegin(); it != defines.constEnd(); ++it) {
        if (!macro.match(it.key()).hasMatch())
            return fail(error, QStringLiteral("Invalid definition name: %1").arg(it.key()));
        for (const QChar c : it.value())
            if (c.unicode() == 0 || c == QLatin1Char('\r') || c == QLatin1Char('\n'))
                return fail(error, QStringLiteral("Definition values must fit on one line."));
    }
    return true;
}

bool VerilogProject::save(const QString &source, QString *error) const {
    if (!validate(source, error)) return false;
    QJsonObject definitions;
    for (auto it = defines.constBegin(); it != defines.constEnd(); ++it)
        definitions.insert(it.key(), it.value());
    const QJsonObject object{{QStringLiteral("top"), top}, {QStringLiteral("device"), device},
        {QStringLiteral("sources"), QJsonArray::fromStringList(sources)},
        {QStringLiteral("pinFile"), pinFile},
        {QStringLiteral("includeDirectories"), QJsonArray::fromStringList(includeDirectories)},
        {QStringLiteral("defines"), definitions}};
    return ProjectAccess::writeFile(companion(source, QStringLiteral("rtl.json")),
                                   QJsonDocument(object).toJson(QJsonDocument::Indented), error);
}

QStringList VerilogProject::arguments(const QString &source) const {
    QStringList args{QStringLiteral("--top"), top, QStringLiteral("--pins"), pinFile};
    for (const auto &file : sources)
        if (file != QFileInfo(source).fileName()) args << QStringLiteral("--source") << file;
    for (const auto &path : includeDirectories) args << QStringLiteral("--include") << path;
    for (auto it = defines.constBegin(); it != defines.constEnd(); ++it)
        args << QStringLiteral("--define") << (it.key() + QLatin1Char('=') + it.value());
    return args;
}

QStringList VerilogProject::inputFiles(const QString &source) const {
    const QDir directory = QFileInfo(source).dir();
    QStringList files{companion(source, QStringLiteral("rtl.json")), directory.filePath(pinFile)};
    for (const auto &path : sources) files << directory.filePath(path);
    files.removeDuplicates();
    return files;
}
