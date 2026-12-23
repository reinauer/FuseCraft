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
bool readValues(const QJsonObject &object, const QString &key,
                QMap<QString, QString> *result, QString *error) {
    if (!object.contains(key)) return true;
    if (!object.value(key).isObject())
        return fail(error, QStringLiteral("%1 must be an object of names and values.").arg(key));
    const auto values = object.value(key).toObject();
    for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
        if (!it.value().isString())
            return fail(error, QStringLiteral("The value of %1 in %2 must be text.").arg(it.key(), key));
        result->insert(it.key(), it.value().toString());
    }
    return true;
}
QJsonObject jsonValues(const QMap<QString, QString> &values) {
    QJsonObject result;
    for (auto it = values.constBegin(); it != values.constEnd(); ++it)
        result.insert(it.key(), it.value());
    return result;
}
bool oneLine(const QString &text) {
    for (const QChar c : text)
        if (c.unicode() == 0 || c == QLatin1Char('\r') || c == QLatin1Char('\n')) return false;
    return true;
}
} // namespace

bool VerilogProject::isVhdl(const QString &path) {
    const auto suffix = QFileInfo(path).suffix();
    return suffix.compare(QStringLiteral("vhd"), Qt::CaseInsensitive) == 0 ||
           suffix.compare(QStringLiteral("vhdl"), Qt::CaseInsensitive) == 0;
}

bool VerilogProject::isSource(const QString &path) {
    const auto suffix = QFileInfo(path).suffix();
    return suffix.compare(QStringLiteral("v"), Qt::CaseInsensitive) == 0 ||
           suffix.compare(QStringLiteral("sv"), Qt::CaseInsensitive) == 0 || isVhdl(path);
}

bool VerilogProject::isPalasm(const QString &path) {
    return QFileInfo(path).suffix().compare(QStringLiteral("pds"), Qt::CaseInsensitive) == 0;
}

bool VerilogProject::isAbel(const QString &path) {
    return QFileInfo(path).suffix().compare(QStringLiteral("abl"), Qt::CaseInsensitive) == 0;
}

bool VerilogProject::isGalasmText(const QByteArray &text) {
    // the rule of cupl_is_galasm_text in src/cupl/galasm.c
    static const char *const chips[] = {"GAL16V8", "GAL20V8", "GAL22V10", "GAL20RA10"};
    QByteArray rest = text.startsWith("\xEF\xBB\xBF") ? text.mid(3) : text;
    for (QByteArray line : rest.replace('\r', '\n').split('\n')) {
        const QByteArray trimmed = line.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith(';')) continue;
        const int comment = line.indexOf(';');
        const QByteArray name = (comment >= 0 ? line.left(comment) : line).trimmed();
        for (const char *chip : chips)
            if (name.compare(chip, Qt::CaseInsensitive) == 0) return true;
        return false;
    }
    return false;
}

bool VerilogProject::isGalasm(const QString &path) {
    if (QFileInfo(path).suffix().compare(QStringLiteral("pld"), Qt::CaseInsensitive) != 0) return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    return isGalasmText(file.read(65536));
}

bool VerilogProject::isTranslated(const QString &path) {
    return isPalasm(path) || isAbel(path) || isGalasm(path);
}

QString VerilogProject::translatedLanguage(const QString &path) {
    if (isAbel(path)) return QStringLiteral("ABEL-HDL");
    if (isPalasm(path)) return QStringLiteral("PALASM");
    if (isGalasm(path)) return QStringLiteral("GALasm");
    return {};
}

QString VerilogProject::cuplText(const QString &source) {
    if (isSource(source) || isAbel(source)) return companion(source, QStringLiteral("synth"));
    if (isPalasm(source) || isGalasm(source)) return companion(source, QStringLiteral("cupl"));
    return source;
}

bool VerilogProject::isDesign(const QString &path) {
    return isSource(path) || isTranslated(path) ||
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
        return fail(error, QStringLiteral("RTL project settings exceed 1 MiB."));
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(error, QStringLiteral("Invalid RTL project settings: %1")
                    .arg(parseError.errorString()));
    const auto object = document.object();
    QSet<QString> keys{QStringLiteral("top"), QStringLiteral("device"),
        QStringLiteral("sources"), QStringLiteral("pinFile"),
        QStringLiteral("includeDirectories"), QStringLiteral("defines")};
    if (isVhdl(source)) keys.unite({QStringLiteral("architecture"), QStringLiteral("vhdlStandard"),
        QStringLiteral("workLibrary"), QStringLiteral("generics"), QStringLiteral("librarySources")});
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!keys.contains(it.key()))
            return fail(error, QStringLiteral("Unknown RTL project setting: %1").arg(it.key()));
    for (const QString &key : {QStringLiteral("top"), QStringLiteral("device"), QStringLiteral("pinFile"),
             QStringLiteral("architecture"), QStringLiteral("vhdlStandard"), QStringLiteral("workLibrary")})
        if (object.contains(key) && !object.value(key).isString())
            return fail(error, QStringLiteral("%1 must be text.").arg(key));
    if (object.contains(QStringLiteral("top"))) project->top = object.value(QStringLiteral("top")).toString();
    if (object.contains(QStringLiteral("device"))) project->device = object.value(QStringLiteral("device")).toString();
    if (object.contains(QStringLiteral("pinFile"))) project->pinFile = object.value(QStringLiteral("pinFile")).toString();
    if (object.contains(QStringLiteral("architecture"))) project->architecture = object.value(QStringLiteral("architecture")).toString();
    if (object.contains(QStringLiteral("vhdlStandard"))) project->vhdlStandard = object.value(QStringLiteral("vhdlStandard")).toString();
    if (object.contains(QStringLiteral("workLibrary"))) project->workLibrary = object.value(QStringLiteral("workLibrary")).toString();
    if (!readStrings(object, QStringLiteral("sources"), &project->sources, error) ||
        !readStrings(object, QStringLiteral("includeDirectories"), &project->includeDirectories, error))
        return false;
    if (!readValues(object, QStringLiteral("defines"), &project->defines, error) ||
        !readValues(object, QStringLiteral("generics"), &project->generics, error)) return false;
    if (object.contains(QStringLiteral("librarySources")) && !object.value(QStringLiteral("librarySources")).isArray())
        return fail(error, QStringLiteral("librarySources must be an array of library and path objects."));
    for (const auto value : object.value(QStringLiteral("librarySources")).toArray()) {
        const auto entry = value.toObject();
        if (!value.isObject() || entry.size() != 2 ||
            !entry.value(QStringLiteral("library")).isString() || !entry.value(QStringLiteral("path")).isString())
            return fail(error, QStringLiteral("Each library source needs a library name and a source path."));
        project->librarySources.append({entry.value(QStringLiteral("library")).toString(),
                                        entry.value(QStringLiteral("path")).toString()});
    }
    return project->validate(source, error);
}

bool VerilogProject::validate(const QString &source, QString *error) const {
    const bool vhdl = isVhdl(source);
    static const QRegularExpression identifier(QStringLiteral("^[A-Za-z_][A-Za-z0-9_$]*$"));
    static const QRegularExpression vhdlIdentifier(QStringLiteral("^[A-Za-z][A-Za-z0-9]*(?:_[A-Za-z0-9]+)*$"));
    static const QRegularExpression macro(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*$"));
    static const QRegularExpression mnemonic(QStringLiteral("^[A-Za-z0-9_]+$"));
    if (!(vhdl ? vhdlIdentifier : identifier).match(top).hasMatch())
        return fail(error, vhdl ? QStringLiteral("Enter the name of the top-level VHDL entity.")
                                : QStringLiteral("Enter the name of the top-level Verilog module."));
    if (!mnemonic.match(device).hasMatch())
        return fail(error, QStringLiteral("Choose a device from the device library."));
    if (!portablePath(pinFile))
        return fail(error, QStringLiteral("Choose a pin file inside the source folder."));
    if (sources.isEmpty() || !sources.contains(QFileInfo(source).fileName()))
        return fail(error, QStringLiteral("Source files must include %1.").arg(QFileInfo(source).fileName()));
    if (sources.size() > 65 || includeDirectories.size() > 64 || defines.size() > 64 ||
        generics.size() > 64 || librarySources.size() > 64)
        return fail(error, QStringLiteral("A project supports up to 65 source files and 64 entries in each synthesis option list."));
    if (vhdl) {
        if (!includeDirectories.isEmpty() || !defines.isEmpty())
            return fail(error, QStringLiteral("VHDL projects use libraries and generics instead of include folders and definitions."));
        if (vhdlStandard != QStringLiteral("93") && vhdlStandard != QStringLiteral("08"))
            return fail(error, QStringLiteral("Choose VHDL-1993 or VHDL-2008."));
        if (!vhdlIdentifier.match(workLibrary).hasMatch() ||
            (!architecture.isEmpty() && !vhdlIdentifier.match(architecture).hasMatch()))
            return fail(error, QStringLiteral("Enter valid VHDL work-library and architecture names."));
    } else if (!architecture.isEmpty() || vhdlStandard != QStringLiteral("08") ||
               workLibrary != QStringLiteral("work") || !generics.isEmpty() || !librarySources.isEmpty()) {
        return fail(error, QStringLiteral("VHDL synthesis settings require a .vhd or .vhdl primary source."));
    }
    QSet<QString> seen;
    for (const auto &path : sources) {
        if (!portablePath(path) || !isSource(path) || isVhdl(path) != vhdl)
            return fail(error, QStringLiteral("Source paths must be %1 files inside the source folder: %2")
                        .arg(vhdl ? QStringLiteral(".vhd or .vhdl") : QStringLiteral(".v or .sv"), path));
        if (seen.contains(path)) return fail(error, QStringLiteral("Source is listed twice: %1").arg(path));
        seen.insert(path);
    }
    for (const auto &path : includeDirectories)
        if (!portablePath(path, true))
            return fail(error, QStringLiteral("Include folders must be inside the source folder: %1").arg(path));
    for (auto it = defines.constBegin(); it != defines.constEnd(); ++it) {
        if (!macro.match(it.key()).hasMatch())
            return fail(error, QStringLiteral("Invalid definition name: %1").arg(it.key()));
        if (!oneLine(it.value())) return fail(error, QStringLiteral("Definition values must fit on one line."));
    }
    seen.clear();
    for (auto it = generics.constBegin(); it != generics.constEnd(); ++it) {
        if (!vhdlIdentifier.match(it.key()).hasMatch() || seen.contains(it.key().toLower()))
            return fail(error, QStringLiteral("Invalid or duplicate generic name: %1").arg(it.key()));
        if (it.value().isEmpty() || !oneLine(it.value()))
            return fail(error, QStringLiteral("Generic values must be nonempty and fit on one line."));
        seen.insert(it.key().toLower());
    }
    seen.clear();
    for (const auto &entry : librarySources) {
        if (!vhdlIdentifier.match(entry.library).hasMatch() || !portablePath(entry.path) || !isVhdl(entry.path))
            return fail(error, QStringLiteral("Library sources need a VHDL library name and a .vhd or .vhdl project path."));
        const QString key = entry.library.toLower() + QLatin1Char('/') + entry.path;
        if (seen.contains(key)) return fail(error, QStringLiteral("Library source is listed twice: %1").arg(entry.path));
        seen.insert(key);
    }
    return true;
}

bool VerilogProject::save(const QString &source, QString *error) const {
    if (!validate(source, error)) return false;
    QJsonObject object{{QStringLiteral("top"), top}, {QStringLiteral("device"), device},
        {QStringLiteral("sources"), QJsonArray::fromStringList(sources)},
        {QStringLiteral("pinFile"), pinFile}};
    if (isVhdl(source)) {
        object.insert(QStringLiteral("architecture"), architecture);
        object.insert(QStringLiteral("vhdlStandard"), vhdlStandard);
        object.insert(QStringLiteral("workLibrary"), workLibrary);
        object.insert(QStringLiteral("generics"), jsonValues(generics));
        QJsonArray libraries;
        for (const auto &entry : librarySources)
            libraries.append(QJsonObject{{QStringLiteral("library"), entry.library}, {QStringLiteral("path"), entry.path}});
        object.insert(QStringLiteral("librarySources"), libraries);
    } else {
        object.insert(QStringLiteral("includeDirectories"), QJsonArray::fromStringList(includeDirectories));
        object.insert(QStringLiteral("defines"), jsonValues(defines));
    }
    return ProjectAccess::writeFile(companion(source, QStringLiteral("rtl.json")),
                                   QJsonDocument(object).toJson(QJsonDocument::Indented), error);
}

QStringList VerilogProject::arguments(const QString &source) const {
    QStringList args{QStringLiteral("--top"), top, QStringLiteral("--pins"), pinFile};
    for (const auto &file : sources)
        if (file != QFileInfo(source).fileName()) args << QStringLiteral("--source") << file;
    if (isVhdl(source)) {
        args << QStringLiteral("--vhdl-standard") << vhdlStandard << QStringLiteral("--work-library") << workLibrary;
        if (!architecture.isEmpty()) args << QStringLiteral("--architecture") << architecture;
        for (auto it = generics.constBegin(); it != generics.constEnd(); ++it)
            args << QStringLiteral("--generic") << (it.key() + QLatin1Char('=') + it.value());
        for (const auto &entry : librarySources)
            args << QStringLiteral("--library-source") << (entry.library + QLatin1Char('=') + entry.path);
        return args;
    }
    for (const auto &path : includeDirectories) args << QStringLiteral("--include") << path;
    for (auto it = defines.constBegin(); it != defines.constEnd(); ++it)
        args << QStringLiteral("--define") << (it.key() + QLatin1Char('=') + it.value());
    return args;
}

QStringList VerilogProject::inputFiles(const QString &source) const {
    const QDir directory = QFileInfo(source).dir();
    QStringList files{companion(source, QStringLiteral("rtl.json")), directory.filePath(pinFile)};
    for (const auto &path : sources) files << directory.filePath(path);
    for (const auto &entry : librarySources) files << directory.filePath(entry.path);
    files.removeDuplicates();
    return files;
}
