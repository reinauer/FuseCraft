// SPDX-License-Identifier: BSD-2-Clause
// File > New Project from JED/POF. jedsim --project writes the project;
// the validation runs the steps of its validate.py here, with the programs
// that come with the IDE, since the packages ship no Python: the build
// steps of project.json, jedcompare (--sequential, then --registers, then
// --sequential --max-inputs 20, then --sequential --wide, then
// --sequential --match-unknown where project.json names "unknown levels",
// then --sample 200) and jedsim --options on both maps. The result is
// recorded in project.json and the output of every command in
// validate.log, as validate.py does.

#include "recover_project.h"

#include "../common/project_access.h"
#include "device_library.h"
#include "dialogs.h"
#include "tool_paths.h"

#include <QCheckBox>
#include <QCloseEvent>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTextBrowser>
#include <QVBoxLayout>

#include <algorithm>
#ifdef Q_OS_UNIX
#include <cerrno>
#include <csignal>
#include <unistd.h>
#endif

namespace {

const char *const kStatusNames[] = {"PASS", "FAIL", "INCONCLUSIVE", "NOT RUN"};

QStringList nonemptyLines(const QString &text) {
    QStringList lines;
    for (const QString &line : text.split(QLatin1Char('\n')))
        if (!line.trimmed().isEmpty()) lines.append(line.trimmed());
    return lines;
}

QString firstLines(const QString &text, int count) {
    return nonemptyLines(text).mid(0, count).join(QStringLiteral("; "));
}

// jedsim --options: one KEY VALUE per line; the key may hold spaces.
QMap<QString, QString> parseOptions(const QString &text) {
    QMap<QString, QString> options;
    for (const QString &line : text.split(QLatin1Char('\n'))) {
        const QString trimmed = line.trimmed();
        const int space = trimmed.lastIndexOf(QLatin1Char(' '));
        if (space > 0) options.insert(trimmed.left(space), trimmed.mid(space + 1));
    }
    return options;
}

QStringList stringList(const QJsonValue &value) {
    QStringList list;
    for (const QJsonValue &item : value.toArray()) list.append(item.toString());
    return list;
}

QString jsonString(const QString &text) {
    QByteArray array = QJsonDocument(QJsonArray{text}).toJson(QJsonDocument::Compact);
    return QString::fromUtf8(array.mid(1, array.size() - 2));
}

// Stops a tool and the programs it started (cupl runs the fitters).
void killProcessTree(QProcess *process) {
    if (!process || process->state() == QProcess::NotRunning) return;
    const qint64 pid = process->processId();
#ifdef Q_OS_UNIX
    if (pid > 0) ::kill(-static_cast<pid_t>(pid), SIGKILL);
#elif defined(Q_OS_WIN)
    if (pid > 0) {
        QProcess killer;
        const QString root = qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows"));
        killer.start(QDir(root).filePath(QStringLiteral("System32/taskkill.exe")),
                     {QStringLiteral("/PID"), QString::number(pid), QStringLiteral("/T"), QStringLiteral("/F")});
        killer.waitForFinished(3000);
    }
#else
    Q_UNUSED(pid);
#endif
    process->kill();
    process->waitForFinished(3000);
}

QString escaped(const QString &text) { return text.toHtmlEscaped(); }

} // namespace

// ---------------------------------------------------------------------------
// RecoverJob
// ---------------------------------------------------------------------------

RecoverJob::RecoverJob(const RecoverRequest &request, QObject *parent)
    : QObject(parent), m_request(request) {
    m_folder = QDir::cleanPath(QFileInfo(request.folder).absoluteFilePath());
}

RecoverJob::~RecoverJob() {
    m_cancelled = true;
    if (m_process) {
        m_process->disconnect(this);
        killProcessTree(m_process);
    }
}

QString RecoverJob::folderProblem(const QString &folder) {
    if (folder.trimmed().isEmpty()) return QStringLiteral("Choose a folder for the project.");
    const QFileInfo info(folder);
    // Not a folder relative to the process's current directory, which is
    // / from the Finder and the private container in the App Sandbox.
    if (info.isRelative())
        return QStringLiteral("Choose the project folder with Browse, or enter its full path.");
    if (info.exists() && !info.isDir())
        return QStringLiteral("%1 is a file. Choose a new or empty folder.").arg(QDir::toNativeSeparators(folder));
    if (info.isDir() &&
        !QDir(folder).isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System))
        return QStringLiteral("The folder %1 is not empty. Choose a new or empty folder.")
            .arg(QDir::toNativeSeparators(folder));
    return QString();
}

QString RecoverJob::defaultFolder(const QString &fuseMap) {
    const QFileInfo info(fuseMap);
    const QDir dir = info.absoluteDir();
    const QString stem = info.completeBaseName().isEmpty() ? QStringLiteral("design") : info.completeBaseName();
    QString candidate = dir.filePath(stem + QStringLiteral("-recovered"));
    for (int n = 2; n < 100 && !folderProblem(candidate).isEmpty(); ++n)
        candidate = dir.filePath(QStringLiteral("%1-recovered-%2").arg(stem).arg(n));
    return QDir::cleanPath(candidate);
}

QStringList RecoverJob::libraryArgs() const {
    QString library = m_result.manifest.value(QStringLiteral("library")).toString();
    if (library.isEmpty()) library = m_request.library;
    return library.isEmpty() ? QStringList() : QStringList{QStringLiteral("-u"), library};
}

QStringList RecoverJob::decoderArgs() const {
    QString device = m_result.manifest.value(QStringLiteral("decoder")).toString();
    if (device.isEmpty()) device = m_request.device.trimmed();
    return device.isEmpty() ? QStringList() : QStringList{QStringLiteral("-d"), device};
}

namespace {
// The vendor toolchains of project.json, as in validate.py: the variable
// that names the programs, the programs, the product and where the
// variable points.
struct Vendor {
    const char *toolchain, *variable;
    QSet<QString> programs;
    const char *product, *where;
};

const QList<Vendor> &vendors() {
    static const QList<Vendor> list = {
        {"quartus", "FUSECRAFT_QUARTUS",
         {QStringLiteral("quartus_sh"), QStringLiteral("quartus_map"), QStringLiteral("quartus_fit"),
          QStringLiteral("quartus_asm"), QStringLiteral("quartus_sta")},
         "Quartus", "the Quartus II bin directory"},
        {"maxplus", "FUSECRAFT_MAXPLUS", {QStringLiteral("maxplus2")}, "MAX+PLUS II",
         "the MAX+PLUS II directory"},
        {"isplever", "FUSECRAFT_ISPLEVER",
         {QStringLiteral("ahdl2blf"), QStringLiteral("iblifopt"), QStringLiteral("iblflink"),
          QStringLiteral("idiofft"), QStringLiteral("dpm")},
         "ispLEVER Classic", "a directory of its programs"},
        {"xepld", "FUSECRAFT_XEPLD", {QStringLiteral("xemake6")}, "XACT 6.0.1", "a directory holding xemake6"},
    };
    return list;
}
}  // namespace

QStringList RecoverJob::toolCommand(const QString &tool) const {
    QString setting;
    for (const Vendor &vendor : vendors())
        if (vendor.programs.contains(tool)) setting = qEnvironmentVariable(vendor.variable);
    if (setting.isEmpty()) {
        const QString path = toolPath(tool);
        return path.isEmpty() ? QStringList() : QStringList{path};
    }
    // The vendor's program directory, or a wrapper command that takes the
    // program name as its first argument.
    if (QFileInfo(setting).isDir()) {
        for (const QString &name : {tool, tool + QStringLiteral(".exe")}) {
            const QString candidate = QDir(setting).filePath(name);
            if (QFileInfo(candidate).isFile()) return {candidate};
        }
        return {};
    }
    QStringList words = QProcess::splitCommand(setting);
    if (words.isEmpty()) return {};
    const QString first = QFileInfo(words.first()).isAbsolute() && QFileInfo(words.first()).isExecutable()
        ? words.first() : QStandardPaths::findExecutable(words.first());
    if (first.isEmpty()) return {};
    words[0] = first;
    return words + QStringList{tool};
}

QString RecoverJob::toolPath(const QString &tool) const {
    QString path = ToolPaths::findExecutable(tool);
    if (path.isEmpty()) {
        // The directory of the jedsim that wrote the project.
        const QString tools = m_result.manifest.value(QStringLiteral("tools")).toString();
#ifdef Q_OS_WIN
        const QString candidate = QDir(tools).filePath(tool + QStringLiteral(".exe"));
#else
        const QString candidate = QDir(tools).filePath(tool);
#endif
        if (!tools.isEmpty() && QFileInfo(candidate).isExecutable()) path = candidate;
    }
    return path;
}

void RecoverJob::logLine(const QString &text) {
    m_log += text;
    if (!text.endsWith(QLatin1Char('\n'))) m_log += QLatin1Char('\n');
}

void RecoverJob::run(const QString &tool, const QStringList &arguments, const QString &workingDir,
                     bool merged, Next next) {
    const QStringList command = toolCommand(tool);
    if (command.isEmpty()) {
        next(-1, QString(), QStringLiteral("%1 not found").arg(tool));
        return;
    }
    const QString program = command.first();
    const QStringList args = command.mid(1) + arguments;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    if (!m_request.library.isEmpty()) env.insert(QStringLiteral("LIBCUPL"), m_request.library);
    for (const QString &key : m_stepEnvironment.keys()) env.insert(key, m_stepEnvironment.value(key));
    QString accessError;
    if (!ProjectAccess::prepareChild(env, &accessError)) {
        next(-1, QString(), accessError);
        return;
    }
    // The previous process may be the one whose finished signal called us.
    if (m_process) m_process->deleteLater();
    m_process = new QProcess(this);
    m_process->setProcessEnvironment(env);
    m_process->setWorkingDirectory(workingDir);
    m_process->setProcessChannelMode(merged ? QProcess::MergedChannels : QProcess::SeparateChannels);
#ifdef Q_OS_UNIX
    // Its own process group, so that Cancel also stops the fitters of cupl.
    m_process->setChildProcessModifier([] { (void)::setsid(); });
#endif
    QProcess *process = m_process;
    logLine(QStringLiteral("$ ") + QStringList(QStringList{program} + args).join(QLatin1Char(' ')));
    connect(process, &QProcess::errorOccurred, this, [this, process, tool, next](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || m_cancelled) return;
        process->disconnect(this);
        const QString message = QStringLiteral("cannot start %1: %2").arg(tool, process->errorString());
        logLine(message);
        next(-1, QString(), message);
    });
    connect(process, &QProcess::finished, this,
            [this, process, next](int exitCode, QProcess::ExitStatus status) {
        if (m_cancelled) return;
        process->disconnect(this);
        const QString out = QString::fromUtf8(process->readAllStandardOutput());
        const QString err = QString::fromUtf8(process->readAllStandardError());
        const int code = status == QProcess::NormalExit ? exitCode : -1;
        m_log += out + err;
        logLine(QStringLiteral("[exit %1]").arg(code));
        next(code, out, err);
    });
    process->start(program, args);
}

void RecoverJob::start() {
    m_running = true;
    m_cancelled = false;
    m_result = RecoverResult();
    m_log.clear();
    const QString problem = folderProblem(m_folder);
    if (!QFileInfo(m_request.fuseMap).isFile()) {
        m_result.error = QStringLiteral("The fuse map %1 does not exist.").arg(QDir::toNativeSeparators(m_request.fuseMap));
        finish(RecoverResult::Outcome::Failed);
        return;
    }
    if (!problem.isEmpty()) {
        m_result.error = problem;
        finish(RecoverResult::Outcome::Failed);
        return;
    }
    // jedsim publishes the project by renaming a staged folder: the folder
    // must not exist, its parent must.
    if (QFileInfo(m_folder).isDir() && !QDir().rmdir(m_folder)) {
        m_result.error = QStringLiteral("Cannot use the empty folder %1.").arg(QDir::toNativeSeparators(m_folder));
        finish(RecoverResult::Outcome::Failed);
        return;
    }
    const QString parent = QFileInfo(m_folder).absolutePath();
    if (!QDir().mkpath(parent)) {
        m_result.error = QStringLiteral("Cannot create the folder %1.").arg(QDir::toNativeSeparators(parent));
        finish(RecoverResult::Outcome::Failed);
        return;
    }
    emit progress(QStringLiteral("Reading the fuse map and writing the project (jedsim --project)…"));
    const QStringList args = libraryArgs() + decoderArgs() +
        QStringList{QStringLiteral("--project"), m_folder, QFileInfo(m_request.fuseMap).absoluteFilePath()};
    run(QStringLiteral("jedsim"), args, parent, false,
        [this](int code, const QString &, const QString &errors) { projectWritten(code, errors); });
}

void RecoverJob::projectWritten(int exitCode, const QString &errors) {
    if (exitCode != 0) {
        const QString message = errors.trimmed().isEmpty()
            ? QStringLiteral("jedsim failed with exit status %1.").arg(exitCode) : errors.trimmed();
        if (exitCode < 0) {   // not found or not started
            m_result.error = message;
            finish(RecoverResult::Outcome::Failed);
        } else {
            probeHdl(message);
        }
        return;
    }
    QFile file(QDir(m_folder).filePath(QStringLiteral("project.json")));
    QJsonParseError parseError{};
    const QJsonDocument doc = file.open(QIODevice::ReadOnly)
        ? QJsonDocument::fromJson(file.readAll(), &parseError) : QJsonDocument();
    if (!doc.isObject()) {
        m_result.error = QStringLiteral("jedsim wrote no readable project.json in %1.").arg(QDir::toNativeSeparators(m_folder));
        finish(RecoverResult::Outcome::Failed);
        return;
    }
    m_result.manifest = doc.object();
    const QDir dir(m_folder);
    m_result.source = QDir::cleanPath(dir.filePath(m_result.manifest.value(QStringLiteral("source")).toString()));
    const QStringList vectors = dir.entryList({QStringLiteral("*.si"), QStringLiteral("*.SI")}, QDir::Files);
    if (!vectors.isEmpty()) m_result.vectors = dir.filePath(vectors.first());
    if (m_request.validate) validateProject();
    else finish(RecoverResult::Outcome::Project);
}

// jedsim refuses a family without a project target; when the logic of the
// map exports as portable HDL, that is offered instead.
void RecoverJob::probeHdl(const QString &jedsimError) {
    m_result.error = jedsimError;
    emit progress(QStringLiteral("No project: checking whether the logic exports as HDL…"));
    const QStringList args = libraryArgs() + decoderArgs() +
        QStringList{QStringLiteral("--equations"), QStringLiteral("--format=verilog"),
                    QStringLiteral("--profile=portable"), QFileInfo(m_request.fuseMap).absoluteFilePath()};
    run(QStringLiteral("jedsim"), args, QFileInfo(m_request.fuseMap).absolutePath(), false,
        [this](int code, const QString &output, const QString &) {
        finish(code == 0 && !output.trimmed().isEmpty() ? RecoverResult::Outcome::Refused
                                                         : RecoverResult::Outcome::Failed);
    });
}

void RecoverJob::exportHdl(bool vhdl) {
    if (m_running) return;
    m_running = true;
    m_cancelled = false;
    m_result.outcome = RecoverResult::Outcome::Running;
    const QString reason = m_result.error;
    emit progress(QStringLiteral("Exporting %1…").arg(vhdl ? QStringLiteral("VHDL") : QStringLiteral("Verilog")));
    const QStringList args = libraryArgs() + decoderArgs() +
        QStringList{QStringLiteral("--equations"),
                    vhdl ? QStringLiteral("--format=vhdl") : QStringLiteral("--format=verilog"),
                    QStringLiteral("--profile=portable"), QFileInfo(m_request.fuseMap).absoluteFilePath()};
    run(QStringLiteral("jedsim"), args, QFileInfo(m_request.fuseMap).absolutePath(), false,
        [this, vhdl, reason](int code, const QString &output, const QString &errors) {
        if (code != 0 || output.trimmed().isEmpty()) {
            m_result.error = errors.trimmed().isEmpty()
                ? QStringLiteral("jedsim wrote no HDL (exit status %1).").arg(code) : errors.trimmed();
            finish(RecoverResult::Outcome::Failed);
            return;
        }
        const QString stem = QFileInfo(m_request.fuseMap).completeBaseName();
        const QString path = QDir(m_folder).filePath(stem + (vhdl ? QStringLiteral(".vhd") : QStringLiteral(".v")));
        QString error;
        if (!QDir().mkpath(m_folder) || !ProjectAccess::writeFile(path, output.toUtf8(), &error)) {
            m_result.error = error.isEmpty() ? QStringLiteral("Cannot write %1.").arg(QDir::toNativeSeparators(path)) : error;
            finish(RecoverResult::Outcome::Failed);
            return;
        }
        m_result.error = reason;
        m_result.source = path;
        finish(RecoverResult::Outcome::Hdl);
    });
}

void RecoverJob::cancel() {
    if (!m_running) return;
    m_cancelled = true;
    if (m_process) {
        m_process->disconnect(this);
        killProcessTree(m_process);
    }
    logLine(QStringLiteral("[cancelled]"));
    finish(RecoverResult::Outcome::Cancelled);
}

void RecoverJob::finish(RecoverResult::Outcome outcome) {
    m_result.outcome = outcome;
    m_running = false;
    emit finished();
}

QStringList RecoverJob::expandStep(const QJsonArray &step) const {
    QStringList args;
    for (int i = 1; i < step.size(); ++i) {
        const QString arg = step.at(i).toString();
        if (arg == QStringLiteral("{library}")) args += libraryArgs();
        else args.append(arg);
    }
    return args;
}

void RecoverJob::validateProject() {
    m_stepEnvironment.clear();
    const QJsonObject environment = m_result.manifest.value(QStringLiteral("environment")).toObject();
    for (auto it = environment.begin(); it != environment.end(); ++it)
        m_stepEnvironment.insert(it.key(), it.value().toString());
    const QJsonArray steps = m_result.manifest.value(QStringLiteral("steps")).toArray();
    const QString tool = m_result.manifest.value(QStringLiteral("tool")).toString(QStringLiteral("FuseCraft"));
    const QString toolchain = m_result.manifest.value(QStringLiteral("toolchain")).toString();
    for (const QJsonValue &step : steps) {
        const QString program = step.toArray().at(0).toString();
        for (const Vendor &vendor : vendors()) {
            if (toolchain != QLatin1String(vendor.toolchain) || !toolCommand(program).isEmpty()) continue;
            validated(Inconclusive, QStringLiteral("%1 not available: %2 not found; set %3 to %4 or a wrapper command")
                                        .arg(QLatin1String(vendor.product), program, QLatin1String(vendor.variable),
                                             QLatin1String(vendor.where)));
            return;
        }
        if (toolCommand(program).isEmpty()) {
            validated(NotRun, QStringLiteral("%1 not found (%2); install it or put it on PATH").arg(program, tool));
            return;
        }
    }
    QFile::remove(QDir(m_folder).filePath(m_result.manifest.value(QStringLiteral("output")).toString()));
    buildStep(0);
}

void RecoverJob::buildStep(int index) {
    const QJsonArray steps = m_result.manifest.value(QStringLiteral("steps")).toArray();
    if (index >= steps.size()) {
        m_stepEnvironment.clear();
        const QString output = m_result.manifest.value(QStringLiteral("output")).toString();
        if (!QFileInfo::exists(QDir(m_folder).filePath(output))) {
            validated(Fail, QStringLiteral("the build wrote no %1").arg(output));
            return;
        }
        compare(0, QStringList(), QString());
        return;
    }
    const QJsonArray step = steps.at(index).toArray();
    const QString program = step.at(0).toString();
    const QStringList args = expandStep(step);
    emit progress(QStringLiteral("Rebuilding (step %1 of %2): %3 %4")
                      .arg(index + 1).arg(steps.size()).arg(program, args.join(QLatin1Char(' '))));
    run(program, args, m_folder, true, [this, index, program](int code, const QString &, const QString &errors) {
        if (code != 0) {
            validated(Fail, code < 0 ? errors
                      : QStringLiteral("%1 failed with exit status %2, see validate.log").arg(program).arg(code));
            return;
        }
        buildStep(index + 1);
    });
}

void RecoverJob::compare(int mode, const QStringList &tried, const QString &reason) {
    static const QList<QStringList> modes = {
        {QStringLiteral("--sequential")},
        {QStringLiteral("--registers")},
        {QStringLiteral("--sequential"), QStringLiteral("--max-inputs"), QStringLiteral("20")},
        {QStringLiteral("--sequential"), QStringLiteral("--wide")},
        {QStringLiteral("--sequential"), QStringLiteral("--match-unknown")}};
    // The three-valued comparison only where project.json names a cause.
    if (mode == modes.size() - 1 && !m_result.manifest.contains(QStringLiteral("unknown levels")))
        mode++;
    if (toolPath(QStringLiteral("jedcompare")).isEmpty()) {
        validated(NotRun, QStringLiteral("jedcompare not found"));
        return;
    }
    if (mode >= modes.size()) {
        sample(tried, reason);
        return;
    }
    const QString original = m_result.manifest.value(QStringLiteral("original")).toString();
    const QString output = m_result.manifest.value(QStringLiteral("output")).toString();
    const QStringList flags = modes.at(mode);
    emit progress(QStringLiteral("Comparing %1 with %2 (jedcompare %3)…").arg(output, original, flags.join(QLatin1Char(' '))));
    run(QStringLiteral("jedcompare"), libraryArgs() + decoderArgs() + flags + QStringList{original, output},
        m_folder, true, [this, mode, tried, reason, flags, original, output](int code, const QString &text, const QString &errors) {
        QStringList now = tried;
        now.append(flags.join(QLatin1Char(' ')));
        QString why = reason;
        // --wide has no input limit: its own reason says more
        if (flags.last() == QStringLiteral("--wide") && why.contains(QStringLiteral("combined inputs exceed the limit")))
            why.clear();
        if (why.isEmpty()) {
            // why jedcompare gave up, such as a map it cannot read
            const QStringList lines = nonemptyLines(code < 0 ? errors : text);
            for (const QString &line : lines)
                if (why.isEmpty() && line.contains(QStringLiteral("inconclusive:"))) why = line;
            if (why.isEmpty()) why = lines.value(0);
        }
        if (code == 0) {
            compareOptions(Pass, QStringLiteral("%1 is equivalent to %2 (jedcompare %3)")
                                     .arg(output, original, flags.join(QLatin1Char(' '))));
        } else if (code == 1) {
            validated(Fail, QStringLiteral("%1 differs from %2: %3").arg(output, original, firstLines(text, 3)));
        } else {
            compare(mode + 1, now, why);
        }
    });
}

void RecoverJob::sample(const QStringList &tried, const QString &reason) {
    const QString original = m_result.manifest.value(QStringLiteral("original")).toString();
    const QString output = m_result.manifest.value(QStringLiteral("output")).toString();
    emit progress(QStringLiteral("No proof yet: trying 200 random input sequences (jedcompare --sample)…"));
    run(QStringLiteral("jedcompare"),
        libraryArgs() + decoderArgs() + QStringList{QStringLiteral("--sample"), QStringLiteral("200"), original, output},
        m_folder, true, [this, tried, reason, original, output](int code, const QString &text, const QString &) {
        QString detail;
        if (code == 1) {
            validated(Fail, QStringLiteral("%1 differs from %2: %3").arg(output, original, firstLines(text, 3)));
            return;
        }
        if (code == 3)
            detail = QStringLiteral("no proof (%1: %2); 200 random input sequences found no difference, "
                                    "which is not a proof").arg(tried.join(QStringLiteral(", ")), reason);
        else
            detail = QStringLiteral("no proof (%1): %2")
                         .arg(tried.join(QStringLiteral(", ")), reason.isEmpty() ? QStringLiteral("no result") : reason);
        bool vectors = false;
        for (const QJsonValue &step : m_result.manifest.value(QStringLiteral("steps")).toArray())
            vectors = vectors || step.toArray().at(0).toString() == QStringLiteral("csim");
        if (vectors) detail += QStringLiteral("; the rebuilt map passes the test vectors (csim -f)");
        compareOptions(Inconclusive, detail);
    });
}

void RecoverJob::compareOptions(int status, const QString &detail) {
    auto combine = [this, status, detail](int optionStatus, const QString &optionDetail) {
        int result = status;
        QString text = detail;
        if (optionStatus != Pass || status == Pass) text += QStringLiteral("; ") + optionDetail;
        if (optionStatus == Fail || optionStatus == NotRun || (optionStatus == Inconclusive && status == Pass))
            result = optionStatus;
        validated(result, text);
    };
    if (toolPath(QStringLiteral("jedsim")).isEmpty()) {
        combine(NotRun, QStringLiteral("jedsim not found"));
        return;
    }
    const QString original = m_result.manifest.value(QStringLiteral("original")).toString();
    const QString output = m_result.manifest.value(QStringLiteral("output")).toString();
    emit progress(QStringLiteral("Comparing the device options (jedsim --options)…"));
    const QStringList base = libraryArgs() + decoderArgs() + QStringList{QStringLiteral("--options")};
    run(QStringLiteral("jedsim"), base + QStringList{original}, m_folder, false,
        [this, base, output, combine](int code, const QString &before, const QString &errors) {
        // Not a difference: jedcompare has given up on the same map.
        if (code != 0) {
            combine(Inconclusive, QStringLiteral("jedsim --options cannot read both maps (%1)")
                                      .arg(nonemptyLines(errors + before).value(0)));
            return;
        }
        run(QStringLiteral("jedsim"), base + QStringList{output}, m_folder, false,
            [this, before, combine](int code2, const QString &after, const QString &errors2) {
            if (code2 != 0) {
                combine(Inconclusive, QStringLiteral("jedsim --options cannot read both maps (%1)")
                                          .arg(nonemptyLines(errors2 + after).value(0)));
                return;
            }
            const QMap<QString, QString> a = parseOptions(before), b = parseOptions(after);
            const QStringList lostList = stringList(m_result.manifest.value(QStringLiteral("not carried")));
            const QSet<QString> lost(lostList.begin(), lostList.end());
            QStringList keys = a.keys() + b.keys();
            keys.removeDuplicates();
            std::sort(keys.begin(), keys.end());
            QStringList differ;
            for (const QString &key : keys) {
                if (a.value(key) == b.value(key) && a.contains(key) == b.contains(key)) continue;
                differ.append(QStringLiteral("%1 %2 became %3%4")
                                  .arg(key, a.value(key, QStringLiteral("absent")), b.value(key, QStringLiteral("absent")),
                                       lost.contains(key) ? QStringLiteral(" (the project cannot set it)") : QString()));
            }
            if (!differ.isEmpty()) combine(Fail, QStringLiteral("device options differ: ") + differ.join(QStringLiteral("; ")));
            else combine(Pass, QStringLiteral("%1 device options equal").arg(a.size()));
        });
    });
}

// Records the result as validate.py does: in project.json and, with the
// output of every command, in validate.log.
void RecoverJob::validated(int status, const QString &detail) {
    m_stepEnvironment.clear();
    m_result.validationStatus = status;
    m_result.validation = QStringLiteral("%1: %2").arg(QLatin1String(kStatusNames[status]), detail);
    logLine(m_result.validation);
    const QDir dir(m_folder);
    ProjectAccess::writeFile(dir.filePath(QStringLiteral("validate.log")), m_log.toUtf8());
    const QString manifestPath = dir.filePath(QStringLiteral("project.json"));
    QFile file(manifestPath);
    if (file.open(QIODevice::ReadOnly)) {
        QString text = QString::fromUtf8(file.readAll());
        file.close();
        // Replace the value in place, keeping the layout jedsim wrote.
        static const QRegularExpression entry(QStringLiteral("(\"validation\"\\s*:\\s*)\"(?:[^\"\\\\]|\\\\.)*\""));
        const QRegularExpressionMatch match = entry.match(text);
        if (match.hasMatch()) {
            text.replace(match.capturedStart(), match.capturedLength(),
                         match.captured(1) + jsonString(m_result.validation));
        } else {
            QJsonObject object = m_result.manifest;
            object.insert(QStringLiteral("validation"), m_result.validation);
            text = QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Indented));
        }
        ProjectAccess::writeFile(manifestPath, text.toUtf8());
    }
    m_result.manifest.insert(QStringLiteral("validation"), m_result.validation);
    finish(RecoverResult::Outcome::Project);
}

// ---------------------------------------------------------------------------
// RecoverProjectDialog
// ---------------------------------------------------------------------------

RecoverProjectDialog::RecoverProjectDialog(DeviceLibrary *library, const RecoverRequest &initial, QWidget *parent)
    : QDialog(parent), m_library(library) {
    setWindowTitle(QStringLiteral("New Project from JED/POF"));
    setMinimumWidth(560);
    auto *layout = new QVBoxLayout(this);
    auto *intro = new QLabel(QStringLiteral(
        "Reads a JEDEC or POF fuse map and writes an editable project that rebuilds it: "
        "a CUPL design for GAL, PAL, ATF150x, MAX 7000 and ispMACH 4000 maps, a Xilinx ISE "
        "project for XC9500. Other families can be exported as HDL."), this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto *form = new QFormLayout;
    m_fuseMap = new QLineEdit(initial.fuseMap, this);
    m_fuseMap->setObjectName(QStringLiteral("RecoverFuseMap"));
    auto *browseMap = new QPushButton(QStringLiteral("Browse…"), this);
    auto *mapRow = new QHBoxLayout;
    mapRow->addWidget(m_fuseMap);
    mapRow->addWidget(browseMap);
    form->addRow(QStringLiteral("Fuse map"), mapRow);

    m_folder = new QLineEdit(initial.folder, this);
    m_folder->setObjectName(QStringLiteral("RecoverFolder"));
    auto *browseFolder = new QPushButton(QStringLiteral("Browse…"), this);
    auto *folderRow = new QHBoxLayout;
    folderRow->addWidget(m_folder);
    folderRow->addWidget(browseFolder);
    form->addRow(QStringLiteral("Project folder"), folderRow);

    m_device = new QLineEdit(initial.device, this);
    m_device->setObjectName(QStringLiteral("RecoverDevice"));
    m_device->setPlaceholderText(QStringLiteral("From the fuse map"));
    auto *browseDevice = new QPushButton(QStringLiteral("Choose…"), this);
    auto *deviceRow = new QHBoxLayout;
    deviceRow->addWidget(m_device);
    deviceRow->addWidget(browseDevice);
    form->addRow(QStringLiteral("Device"), deviceRow);
    auto *deviceHint = new QLabel(QStringLiteral(
        "Only for a map that does not name its device, such as a PAL map without a header."), this);
    deviceHint->setWordWrap(true);
    deviceHint->setProperty("secondary", true);
    form->addRow(QString(), deviceHint);
    layout->addLayout(form);

    m_validate = new QCheckBox(QStringLiteral("Validate: rebuild the project and prove it equal to the fuse map"), this);
    m_validate->setObjectName(QStringLiteral("RecoverValidate"));
    m_validate->setChecked(initial.validate);
    layout->addWidget(m_validate);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Create Project"));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &RecoverProjectDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    connect(browseMap, &QPushButton::clicked, this, [this] {
        const QString start = m_fuseMap->text().isEmpty() ? QString() : QFileInfo(m_fuseMap->text()).absolutePath();
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Open Fuse Map"),
            ProjectAccess::startFolder(start),
            QStringLiteral("Fuse Maps (*.jed *.JED *.jedec *.JEDEC *.pof *.POF);;All Files (*)"));
        if (!path.isEmpty()) m_fuseMap->setText(path);
    });
    connect(browseFolder, &QPushButton::clicked, this, [this] {
        const QString current = m_folder->text().trimmed();
        const QString start = current.isEmpty() ? QString() : QFileInfo(current).absolutePath();
        QString folder = QFileDialog::getExistingDirectory(this, QStringLiteral("Project Folder"),
                                                           ProjectAccess::startFolder(start));
        if (folder.isEmpty()) return;
        // A folder with files gets the project in a new folder inside it.
        if (!RecoverJob::folderProblem(folder).isEmpty()) {
            const QString stem = QFileInfo(m_fuseMap->text()).completeBaseName();
            folder = RecoverJob::defaultFolder(QDir(folder).filePath(stem.isEmpty() ? QStringLiteral("design") : stem));
        }
        m_folder->setText(QDir::toNativeSeparators(folder));
    });
    connect(browseDevice, &QPushButton::clicked, this, [this] {
        DeviceBrowserDialog dlg(m_library, m_device->text(), false, this);
        if (dlg.exec() == QDialog::Accepted && !dlg.selectedMnemonic().isEmpty())
            m_device->setText(dlg.selectedMnemonic());
    });
    m_suggestedFolder = initial.folder;
    connect(m_fuseMap, &QLineEdit::textChanged, this, &RecoverProjectDialog::fuseMapChanged);
    if (initial.folder.isEmpty()) fuseMapChanged();
}

void RecoverProjectDialog::fuseMapChanged() {
    const QString map = m_fuseMap->text().trimmed();
    if (map.isEmpty() || (!m_folder->text().isEmpty() && m_folder->text() != m_suggestedFolder)) return;
    m_suggestedFolder = QDir::toNativeSeparators(RecoverJob::defaultFolder(map));
    m_folder->setText(m_suggestedFolder);
}

RecoverRequest RecoverProjectDialog::request() const {
    RecoverRequest r;
    r.fuseMap = QDir::fromNativeSeparators(m_fuseMap->text().trimmed());
    r.folder = QDir::fromNativeSeparators(m_folder->text().trimmed());
    r.device = m_device->text().trimmed();
    r.validate = m_validate->isChecked();
    return r;
}

void RecoverProjectDialog::accept() {
    const RecoverRequest r = request();
    QString problem;
    if (!QFileInfo(r.fuseMap).isFile())
        problem = QStringLiteral("Choose a JEDEC or POF fuse map.");
    else
        problem = RecoverJob::folderProblem(r.folder);
    if (!problem.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), problem);
        return;
    }
    QDialog::accept();
}

// ---------------------------------------------------------------------------
// RecoverReportDialog
// ---------------------------------------------------------------------------

RecoverReportDialog::RecoverReportDialog(RecoverJob *job, QWidget *parent)
    : QDialog(parent), m_job(job) {
    setWindowTitle(QStringLiteral("New Project from JED/POF"));
    setObjectName(QStringLiteral("RecoverReportDialog"));
    resize(640, 460);
    job->setParent(this);
    auto *layout = new QVBoxLayout(this);
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    layout->addWidget(m_status);
    m_bar = new QProgressBar(this);
    m_bar->setRange(0, 0);
    layout->addWidget(m_bar);
    m_report = new QTextBrowser(this);
    m_report->setObjectName(QStringLiteral("RecoverReport"));
    m_report->setOpenLinks(false);
    layout->addWidget(m_report, 1);

    auto *buttons = new QHBoxLayout;
    m_verilog = new QPushButton(QStringLiteral("Export Verilog"), this);
    m_verilog->setObjectName(QStringLiteral("RecoverExportVerilog"));
    m_vhdl = new QPushButton(QStringLiteral("Export VHDL"), this);
    m_vhdl->setObjectName(QStringLiteral("RecoverExportVhdl"));
    m_retry = new QPushButton(QStringLiteral("Choose Device…"), this);
    m_retry->setObjectName(QStringLiteral("RecoverRetry"));
    m_cancel = new QPushButton(QStringLiteral("Cancel"), this);
    m_cancel->setObjectName(QStringLiteral("RecoverCancel"));
    m_close = new QPushButton(QStringLiteral("Close"), this);
    m_close->setObjectName(QStringLiteral("RecoverClose"));
    buttons->addWidget(m_verilog);
    buttons->addWidget(m_vhdl);
    buttons->addWidget(m_retry);
    buttons->addStretch(1);
    buttons->addWidget(m_cancel);
    buttons->addWidget(m_close);
    layout->addLayout(buttons);

    connect(m_cancel, &QPushButton::clicked, job, &RecoverJob::cancel);
    connect(m_close, &QPushButton::clicked, this, &QDialog::accept);
    connect(m_verilog, &QPushButton::clicked, job, [job] { job->exportHdl(false); });
    connect(m_vhdl, &QPushButton::clicked, job, [job] { job->exportHdl(true); });
    connect(m_retry, &QPushButton::clicked, this, [this] {
        if (!m_job) return;
        const RecoverRequest request = m_job->request();
        accept();
        emit retryRequested(request);
    });
    connect(job, &RecoverJob::progress, this, [this](const QString &text) {
        m_status->setText(escaped(text));
        refresh();
    });
    connect(job, &RecoverJob::finished, this, &RecoverReportDialog::refresh);
    // Closing the window stops the job.
    connect(this, &QDialog::finished, job, &RecoverJob::cancel);
    refresh();
}

QString RecoverReportDialog::reportText() const { return m_report->toPlainText(); }

void RecoverReportDialog::refresh() {
    if (!m_job) return;
    const RecoverResult &r = m_job->result();
    const bool running = m_job->isRunning();
    const auto outcome = r.outcome;
    m_bar->setVisible(running);
    m_cancel->setVisible(running);
    m_close->setVisible(!running);
    m_verilog->setVisible(!running && outcome == RecoverResult::Outcome::Refused);
    m_vhdl->setVisible(!running && outcome == RecoverResult::Outcome::Refused);
    m_retry->setVisible(!running && outcome == RecoverResult::Outcome::Failed);
    if (running) {
        if (m_status->text().isEmpty()) m_status->setText(QStringLiteral("Working…"));
        return;
    }
    switch (outcome) {
    case RecoverResult::Outcome::Project:
        m_status->setText(r.validationStatus < 0 ? QStringLiteral("Project written; validation not run.")
                          : QStringLiteral("Project written and validated: <b>%1</b>")
                                .arg(QLatin1String(kStatusNames[r.validationStatus])));
        break;
    case RecoverResult::Outcome::Refused:
        m_status->setText(QStringLiteral("No editable project for this map: export its logic as HDL instead."));
        break;
    case RecoverResult::Outcome::Hdl:
        m_status->setText(QStringLiteral("HDL exported."));
        break;
    case RecoverResult::Outcome::Failed:
        m_status->setText(QStringLiteral("No project was written."));
        break;
    case RecoverResult::Outcome::Cancelled:
        m_status->setText(QStringLiteral("Cancelled."));
        break;
    case RecoverResult::Outcome::Running:
        break;
    }
    m_report->setHtml(reportHtml(*m_job));
}

QString RecoverReportDialog::reportHtml(const RecoverJob &job) {
    const RecoverResult &r = job.result();
    const RecoverRequest &q = job.request();
    QString html;
    auto row = [&html](const QString &key, const QString &value) {
        if (!value.isEmpty())
            html += QStringLiteral("<tr><td><b>%1</b></td><td>%2</td></tr>").arg(escaped(key), value);
    };
    html += QStringLiteral("<table cellspacing=4>");
    row(QStringLiteral("Fuse map"), escaped(QDir::toNativeSeparators(q.fuseMap)));
    row(QStringLiteral("Folder"), escaped(QDir::toNativeSeparators(QFileInfo(q.folder).absoluteFilePath())));
    const QJsonObject &m = r.manifest;
    if (r.outcome == RecoverResult::Outcome::Project) {
        QString device = escaped(m.value(QStringLiteral("device")).toString());
        const QString part = m.value(QStringLiteral("part")).toString();
        if (!part.isEmpty()) device += QStringLiteral(" (%1)").arg(escaped(part));
        const QString family = m.value(QStringLiteral("family")).toString();
        if (!family.isEmpty()) device += QStringLiteral(", family %1").arg(escaped(family));
        if (!m.value(QStringLiteral("decoder")).toString().isEmpty())
            device += QStringLiteral(", read as %1").arg(escaped(m.value(QStringLiteral("decoder")).toString()));
        row(QStringLiteral("Device"), device);
        row(QStringLiteral("Target"), escaped(m.value(QStringLiteral("tool")).toString()) +
            QStringLiteral(": <code>%1</code>").arg(escaped(m.value(QStringLiteral("command")).toString())));
        row(QStringLiteral("Source"), escaped(m.value(QStringLiteral("source")).toString()));
        row(QStringLiteral("Constraints"), escaped(m.value(QStringLiteral("constraints")).toString()));
        if (!r.vectors.isEmpty())
            row(QStringLiteral("Test vectors"), escaped(QFileInfo(r.vectors).fileName()) +
                QStringLiteral(" (Run &gt; Simulate checks them; Run &gt; Waveform Editor shows them)"));
        row(QStringLiteral("Carried over"), escaped(stringList(m.value(QStringLiteral("preserved"))).join(QStringLiteral(", "))));
        const QJsonObject options = m.value(QStringLiteral("options")).toObject();
        QStringList lost;
        for (const QString &key : stringList(m.value(QStringLiteral("not carried"))))
            lost.append(escaped(key + QLatin1Char(' ') + options.value(key).toString()));
        row(QStringLiteral("Not carried over"), lost.isEmpty()
            ? QStringLiteral("none: every device option of the map is set in the project") : lost.join(QStringLiteral("<br>")));
        QStringList warnings;
        for (const QString &w : stringList(m.value(QStringLiteral("warnings")))) warnings.append(escaped(w));
        row(QStringLiteral("Notes"), warnings.join(QStringLiteral("<br>")));
        html += QStringLiteral("</table>");
        if (r.validationStatus >= 0) {
            static const char *const colors[] = {"#1a7f37", "#cf222e", "#9a6700", "#6e7781"};
            const QString text = r.validation;
            const int colon = text.indexOf(QLatin1Char(':'));
            html += QStringLiteral("<h3>Validation: <span style=\"color:%1\">%2</span></h3><p>%3</p>")
                        .arg(QLatin1String(colors[r.validationStatus]), QLatin1String(kStatusNames[r.validationStatus]),
                             escaped(colon >= 0 ? text.mid(colon + 1).trimmed() : text));
            html += QStringLiteral("<p>The output of every command is in validate.log; the result is also in project.json.</p>");
        } else {
            html += QStringLiteral("<h3>Validation: not run</h3><p>Run <code>python3 validate.py</code> in the "
                                   "folder, or create the project again with validation on.</p>");
        }
        return html;
    }
    html += QStringLiteral("</table>");
    switch (r.outcome) {
    case RecoverResult::Outcome::Refused:
        html += QStringLiteral("<p>jedsim cannot write an editable project for this map:</p><pre>%1</pre>"
                               "<p>Its logic can be exported as portable HDL (Verilog or VHDL) into the folder. "
                               "The HDL models the device functionally; it is not a fitter project.</p>")
                    .arg(escaped(r.error));
        break;
    case RecoverResult::Outcome::Hdl:
        html += QStringLiteral("<p>Exported <b>%1</b>. There is no editable project for this map:</p><pre>%2</pre>")
                    .arg(escaped(QDir::toNativeSeparators(r.source)), escaped(r.error));
        break;
    case RecoverResult::Outcome::Failed:
        html += QStringLiteral("<pre>%1</pre>").arg(escaped(r.error));
        if (q.device.isEmpty())
            html += QStringLiteral("<p>If the fuse map does not name its device (a PAL map without a header), "
                                   "choose the device and try again.</p>");
        break;
    case RecoverResult::Outcome::Cancelled:
        html += QStringLiteral("<p>Cancelled.</p>");
        break;
    default:
        break;
    }
    return html;
}
