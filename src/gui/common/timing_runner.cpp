// SPDX-License-Identifier: BSD-2-Clause
#include "timing_runner.h"
#include "timing_stimulus.h"
#include "vcd_document.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>

#ifdef Q_OS_UNIX
#include <cerrno>
#include <csignal>
#include <unistd.h>
#endif

namespace {
bool fail(QString *error, const QString &text) { if (error) *error = text; return false; }

QString executable(const QString &name, const QStringList &directories = {}) {
#ifdef Q_OS_WIN
    const QString file = name.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive) ? name : name + QStringLiteral(".exe");
#else
    const QString file = name;
#endif
    for (const QString &directory : directories) {
        QFileInfo path(QDir(directory).filePath(file));
        if (path.isFile() && path.isExecutable()) return path.absoluteFilePath();
    }
    return QStandardPaths::findExecutable(file);
}

bool readFile(const QString &path, QByteArray *data, QString *error, qint64 maximum = 16 * 1024 * 1024) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return fail(error, QStringLiteral("Cannot read %1: %2").arg(path, file.errorString()));
    if (file.size() > maximum) return fail(error, QStringLiteral("%1 exceeds the timing input size limit.").arg(path));
    *data = file.read(maximum + 1);
    if (data->size() > maximum || file.error() != QFileDevice::NoError)
        return fail(error, QStringLiteral("Cannot read the complete timing input %1.").arg(path));
    return true;
}

bool writeFile(const QString &path, const QByteArray &data, QString *error) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return fail(error, QStringLiteral("Cannot create the timing workspace directory."));
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        return fail(error, QStringLiteral("Cannot write %1: %2").arg(path, file.errorString()));
    return true;
}

QString uniqueFile(const QString &directory, const QString &suffix) {
    QString found;
    const QDir dir(directory);
    for (const QString &file : dir.entryList(QDir::Files)) {
        if (!file.endsWith(suffix, Qt::CaseInsensitive)) continue;
        if (!found.isEmpty()) return {};
        found = dir.filePath(file);
    }
    return found;
}
} // namespace

QString TimingViolation::description() const {
    return QStringLiteral("%1 %2 on %3 at %4 ps: required %5 ps, observed %6 ps (vector %7)")
        .arg(registerName.isEmpty() ? instance : registerName, kind, signal).arg(timePs).arg(requiredPs).arg(observedPs).arg(vector);
}

TimingSimulationRunner::TimingSimulationRunner(QObject *parent) : QObject(parent) {
    process_.setProcessChannelMode(QProcess::MergedChannels);
#ifdef Q_OS_UNIX
    process_.setChildProcessModifier([this] {
        if (::setsid() < 0) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
            process_.failChildProcessModifier("setsid", errno);
#else
            ::_exit(127);
#endif
        }
    });
#endif
    connect(&process_, &QProcess::readyReadStandardOutput, this, &TimingSimulationRunner::consume);
    connect(&process_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, &TimingSimulationRunner::processFinished);
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart && running_) finish(false, process_.errorString());
    });
    deadline_.setSingleShot(true);
    connect(&deadline_, &QTimer::timeout, this, [this] {
        failure_ = QStringLiteral("Timing simulation exceeded the tool time limit.");
        cancelled_ = true;
        stopProcess();
    });
}

TimingSimulationRunner::~TimingSimulationRunner() {
    disconnect(&process_, nullptr, this, nullptr);
    stopProcess();
    process_.waitForFinished(3000);
}

void TimingSimulationRunner::discoverIcarus(TimingSimulationOptions *options) {
    if (!options) return;
    if (!options->iverilogProgram.isEmpty() || !options->vvpProgram.isEmpty()) {
        const QString configured = options->iverilogProgram.isEmpty() ? options->vvpProgram : options->iverilogProgram;
        const QString bin = QFileInfo(configured).absolutePath();
        if (options->iverilogProgram.isEmpty()) options->iverilogProgram = executable(QStringLiteral("iverilog"), {bin});
        if (options->vvpProgram.isEmpty()) options->vvpProgram = executable(QStringLiteral("vvp"), {bin});
        const QString base = QDir(bin).filePath(QStringLiteral("../lib/ivl"));
        if (options->iverilogBase.isEmpty() && QFileInfo(base).isDir()) options->iverilogBase = QFileInfo(base).absoluteFilePath();
        return;
    }
    const QDir app(QCoreApplication::applicationDirPath());
    const QStringList prefixes = {app.filePath(QStringLiteral("../Helpers/iverilog")),
                                  app.filePath(QStringLiteral("../share/fusecraft/iverilog")),
                                  app.filePath(QStringLiteral("../Resources/iverilog")),
                                  app.filePath(QStringLiteral("../libexec/fusecraft/iverilog")),
                                  // where LinCUPL 2.x installed it
                                  app.filePath(QStringLiteral("../share/lincupl/iverilog")),
                                  app.filePath(QStringLiteral("../libexec/lincupl/iverilog")),
                                  app.filePath(QStringLiteral("iverilog"))};
    for (const QString &prefix : prefixes) {
        const QString bin = QDir(prefix).filePath(QStringLiteral("bin"));
        const QString compiler = executable(QStringLiteral("iverilog"), {bin});
        const QString runtime = executable(QStringLiteral("vvp"), {bin});
        if (QFileInfo(compiler).absolutePath() != QDir(bin).absolutePath() ||
            QFileInfo(runtime).absolutePath() != QDir(bin).absolutePath()) continue;
        if (options->iverilogProgram.isEmpty()) options->iverilogProgram = compiler;
        if (options->vvpProgram.isEmpty()) options->vvpProgram = runtime;
        const QString base = QDir(prefix).filePath(QStringLiteral("lib/ivl"));
        if (options->iverilogBase.isEmpty() && QFileInfo(base).isDir()) options->iverilogBase = base;
        break;
    }
    if (options->iverilogProgram.isEmpty()) options->iverilogProgram = executable(QStringLiteral("iverilog"));
    if (options->vvpProgram.isEmpty()) options->vvpProgram = executable(QStringLiteral("vvp"));
}

bool TimingSimulationRunner::start(const TimingSimulationOptions &options, QString *errorOut) {
    SimDocument stimulus;
    if (!stimulus.loadFile(options.simulationPath, errorOut)) return false;
    return start(options, stimulus, errorOut);
}

bool TimingSimulationRunner::start(const TimingSimulationOptions &options, const SimDocument &stimulus, QString *errorOut) {
    if (running_) return fail(errorOut, QStringLiteral("A timing simulation is already running."));
    options_ = options;
    if (!options_.sourcePath.isEmpty()) options_.sourcePath = QFileInfo(options_.sourcePath).canonicalFilePath();
    if (!options_.projectDirectory.isEmpty()) options_.projectDirectory = QFileInfo(options_.projectDirectory).canonicalFilePath();
    if (!options_.libraryPath.isEmpty()) options_.libraryPath = QFileInfo(options_.libraryPath).absoluteFilePath();
    if (!options_.cellsPath.isEmpty()) options_.cellsPath = QFileInfo(options_.cellsPath).absoluteFilePath();
    discoverIcarus(&options_);
    if (options_.iverilogProgram.isEmpty() || options_.vvpProgram.isEmpty())
        return fail(errorOut, QStringLiteral("Timing simulation requires Icarus Verilog (iverilog and vvp). Install it or use a FuseCraft package that includes it."));
    if (options_.processTimeoutMs < 1 || options_.processTimeoutMs > 3600000)
        return fail(errorOut, QStringLiteral("Invalid timing simulation time limit."));
    if (options_.outputPath.isEmpty() || !options_.outputPath.endsWith(QStringLiteral(".vcd"), Qt::CaseInsensitive))
        return fail(errorOut, QStringLiteral("Timing simulation needs a .vcd output path."));
    options_.outputPath = QFileInfo(options_.outputPath).absoluteFilePath();
    if (options_.outputPath == QFileInfo(options_.sourcePath).absoluteFilePath() ||
        options_.outputPath == QFileInfo(options_.simulationPath).absoluteFilePath())
        return fail(errorOut, QStringLiteral("The waveform output must be separate from project sources."));
    workspace_ = std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/fusecraft-timing-XXXXXX"));
    if (!workspace_->isValid()) return fail(errorOut, QStringLiteral("Cannot create the temporary timing workspace."));
    stimulus_ = stimulus;
    workingDirectory_ = workspace_->path();
    dumpName_ = QFileInfo(options_.outputPath).fileName();
    log_.clear();
    violations_.clear();
    registerNames_.clear();
    simulationPending_.clear();
    simulationComplete_ = false;
    annotationFailed_ = false;
    omittedViolations_ = 0;
    failure_.clear();
    cancelled_ = false;
    netlistPath_.clear();
    sdfPath_.clear();
    if (!options_.netlistPath.isEmpty() || !options_.sdfPath.isEmpty()) {
        if (options_.netlistPath.isEmpty() || options_.sdfPath.isEmpty())
            return fail(errorOut, QStringLiteral("Timing simulation requires both the fitted .vo netlist and .sdo delay file."));
        QByteArray netlist, sdf;
        if (!readFile(options_.netlistPath, &netlist, errorOut) || !readFile(options_.sdfPath, &sdf, errorOut)) return false;
        netlistPath_ = QDir(workingDirectory_).filePath(QFileInfo(options_.netlistPath).fileName());
        sdfPath_ = QDir(workingDirectory_).filePath(QFileInfo(options_.sdfPath).fileName());
        if (!writeFile(netlistPath_, netlist, errorOut) || !writeFile(sdfPath_, sdf, errorOut)) return false;
        running_ = true;
        if (!prepareSimulation(errorOut)) { running_ = false; return false; }
    } else {
        if (options_.compilerProgram.isEmpty()) options_.compilerProgram = executable(QStringLiteral("cupl"), {QCoreApplication::applicationDirPath()});
        if (options_.compilerProgram.isEmpty()) return fail(errorOut, QStringLiteral("The CUPL compiler was not found."));
        if (!prepareProject(errorOut)) return false;
        QStringList args = options_.compilerArguments;
        if (args.isEmpty()) {
            args.append(QStringLiteral("-j"));
            if (!options_.libraryPath.isEmpty()) args << QStringLiteral("-u") << options_.libraryPath;
        }
        args.append(sourceArgument_);
        running_ = true;
        launch(Phase::Compile, options_.compilerProgram, args);
    }
    if (errorOut) errorOut->clear();
    return true;
}

bool TimingSimulationRunner::prepareProject(QString *errorOut) {
    const QFileInfo source(options_.sourcePath);
    const bool verilog = source.suffix().compare(QStringLiteral("v"), Qt::CaseInsensitive) == 0 ||
                         source.suffix().compare(QStringLiteral("sv"), Qt::CaseInsensitive) == 0;
    const bool vhdl = source.suffix().compare(QStringLiteral("vhd"), Qt::CaseInsensitive) == 0 ||
                      source.suffix().compare(QStringLiteral("vhdl"), Qt::CaseInsensitive) == 0;
    const bool abel = source.suffix().compare(QStringLiteral("abl"), Qt::CaseInsensitive) == 0;
    const bool palasm = source.suffix().compare(QStringLiteral("pds"), Qt::CaseInsensitive) == 0;
    if (!source.isFile() || (!verilog && !vhdl && !abel && !palasm &&
                             source.suffix().compare(QStringLiteral("pld"), Qt::CaseInsensitive)))
        return fail(errorOut, QStringLiteral("Timing simulation requires a saved CUPL, ABEL-HDL, PALASM, Verilog or VHDL source."));
    // Copy the source and the include files it names, rather than recursively
    // copying a repository, build directory or unrelated user documents.
    QMap<QString, QByteArray> files;
    QStringList queue{source.canonicalFilePath()};
    const QString project = source.absolutePath();
    QString root = options_.projectDirectory.isEmpty() ? project : QFileInfo(options_.projectDirectory).absoluteFilePath();
    if (!QFileInfo(root).isDir()) return fail(errorOut, QStringLiteral("The timing project directory does not exist."));
    QStringList includeDirectories{project};
    if (verilog || vhdl) {
        for (int i = 0; i + 1 < options_.compilerArguments.size(); ++i) {
            const QString flag = options_.compilerArguments[i];
            if (flag != QStringLiteral("--source") && flag != QStringLiteral("--pins") &&
                flag != QStringLiteral("--include") && flag != QStringLiteral("--library-source")) continue;
            QString argument = options_.compilerArguments[++i];
            if (flag == QStringLiteral("--library-source")) argument = argument.mid(argument.indexOf(QLatin1Char('=')) + 1);
            const QString path = QDir(project).absoluteFilePath(argument);
            if (flag == QStringLiteral("--include")) includeDirectories.append(path);
            else queue.append(QFileInfo(path).absoluteFilePath());
        }
    }
    quint64 total = 0;
    static const QRegularExpression include(QStringLiteral("^\\s*\\$include\\s+(?:\"([^\"]+)\"|([^\\s;]+))"),
                                             QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression verilogInclude(QStringLiteral(R"rx(^\s*`include\s+"([^"\r\n]+)")rx"),
                                                     QRegularExpression::MultilineOption);
    // ABEL-HDL reads @include files relative to the file that names them.
    static const QRegularExpression abelInclude(QStringLiteral(R"rx(@include\s+'([^'\r\n]+)')rx"),
                                                  QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression noIncludes(QStringLiteral("(?!)"));
    const QRegularExpression &includePattern = vhdl || palasm ? noIncludes : verilog ? verilogInclude
                                               : abel ? abelInclude : include;
    const bool includeRelativeToFile = verilog || abel;
    while (!queue.isEmpty()) {
        const QString path = queue.takeFirst();
        if (files.contains(path)) continue;
        QByteArray data;
        if (!readFile(path, &data, errorOut)) return false;
        total += quint64(data.size());
        if (files.size() >= 1024 || total > 64 * 1024 * 1024)
            return fail(errorOut, QStringLiteral("Project sources exceed the timing snapshot limit (1024 files or 64 MiB)."));
        files.insert(path, data);
        while (QDir::isAbsolutePath(QDir(root).relativeFilePath(path)) ||
               QDir(root).relativeFilePath(path).startsWith(QStringLiteral("../"))) {
            const QString parent = QFileInfo(root).absolutePath();
            if (parent == root) return fail(errorOut, QStringLiteral("Timing source files must share a filesystem root."));
            root = parent;
        }
        auto matches = includePattern.globalMatch(QString::fromUtf8(data));
        while (matches.hasNext()) {
            const auto match = matches.next();
            QString name = match.captured(1).isEmpty() ? match.captured(2) : match.captured(1);
            name.replace(QLatin1Char('\\'), QLatin1Char('/'));
            const QString includeBase = includeRelativeToFile ? QFileInfo(path).absolutePath() : project;
            QFileInfo local(QDir::isAbsolutePath(name) ? name : QDir(includeBase).filePath(name));
            if (!includeRelativeToFile && !local.isFile() && !name.contains(QLatin1Char('/')))
                local = QFileInfo(QDir(source.absolutePath()).filePath(name));
            if (verilog && !local.isFile()) {
                for (const QString &directory : includeDirectories) {
                    const QFileInfo candidate(QDir(directory).filePath(name));
                    if (candidate.isFile()) { local = candidate; break; }
                }
            }
            if (local.isFile()) queue.append(local.absoluteFilePath());
            // Bare library macros are resolved by the compiler using the
            // explicitly selected library. Conditional missing includes are
            // left for the compiler to diagnose only when the branch is used.
        }
    }
    const QDir snapshot(workspace_->path() + QStringLiteral("/project"));
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        QByteArray bytes = it.value();
        QString text = QString::fromUtf8(bytes);
        auto matches = includePattern.globalMatch(text);
        QVector<QPair<QPair<qsizetype, qsizetype>, QString>> replacements;
        while (matches.hasNext()) {
            const auto match = matches.next();
            const int group = match.captured(1).isEmpty() ? 2 : 1;
            const QString name = match.captured(group);
            if (!QDir::isAbsolutePath(name) || !QFileInfo(name).isFile()) continue;
            const QString includeBase = includeRelativeToFile ? QFileInfo(it.key()).absolutePath() : project;
            const QString relative = QDir(includeBase).relativeFilePath(QFileInfo(name).absoluteFilePath());
            if (QDir::isAbsolutePath(relative)) return fail(errorOut, QStringLiteral("Timing source files must share a filesystem root."));
            replacements.append({{match.capturedStart(group), match.capturedLength(group)}, relative});
        }
        for (auto replacement = replacements.crbegin(); replacement != replacements.crend(); ++replacement)
            text.replace(replacement->first.first, replacement->first.second, replacement->second);
        if (!replacements.isEmpty()) bytes = text.toUtf8();
        if (!writeFile(snapshot.filePath(QDir(root).relativeFilePath(it.key())), bytes, errorOut)) return false;
    }
    workingDirectory_ = snapshot.filePath(QDir(root).relativeFilePath(project));
    sourceArgument_ = QDir(project).relativeFilePath(source.absoluteFilePath());
    if (sourceArgument_.startsWith(QLatin1Char('-'))) sourceArgument_.prepend(QStringLiteral("./"));
    // Selected compiler options can request a functional simulation as well;
    // it sees the same unsaved vector snapshot as the timing run.
    const QString siName = source.completeBaseName() + QStringLiteral(".si");
    return writeFile(QDir(workingDirectory_).filePath(siName), stimulus_.serializeSi().toUtf8(), errorOut);
}

void TimingSimulationRunner::appendLog(const QString &text) {
    constexpr qsizetype maximum = 4 * 1024 * 1024;
    if (text.isEmpty()) return;
    const QString bounded = text.left(std::max<qsizetype>(0, maximum - log_.size()));
    log_ += bounded;
    if (!bounded.isEmpty()) Q_EMIT output(bounded);
}

void TimingSimulationRunner::launch(Phase phase, const QString &program, const QStringList &arguments) {
    phase_ = phase;
    simulationPending_.clear();
    simulationComplete_ = false;
    annotationFailed_ = false;
    omittedViolations_ = 0;
    QProcessEnvironment env = options_.environment;
    if (!options_.libraryPath.isEmpty()) {
        env.insert(QStringLiteral("LIBCUPL"), options_.libraryPath);
        env.insert(QStringLiteral("FUSECRAFT_SHARE"), QFileInfo(options_.libraryPath).absolutePath());
    }
    if (!options_.compilerProgram.isEmpty()) {
#ifdef Q_OS_WIN
        const QChar separator = QLatin1Char(';');
#else
        const QChar separator = QLatin1Char(':');
#endif
        env.insert(QStringLiteral("PATH"), QFileInfo(options_.compilerProgram).absolutePath() + separator + env.value(QStringLiteral("PATH")));
    }
    process_.setWorkingDirectory(workingDirectory_);
    process_.setProcessEnvironment(env);
    const QString label = phase == Phase::Compile ? QStringLiteral("Compiling design") :
                          phase == Phase::Fit ? QStringLiteral("Generating timing netlist") :
                          phase == Phase::Prepare ? QStringLiteral("Preparing timing simulation") : QStringLiteral("Simulating timing");
    appendLog(QStringLiteral("\n%1\n").arg(label));
    Q_EMIT phaseChanged(label);
    if (!running_ || cancelled_) return;
    deadline_.start(options_.processTimeoutMs);
    process_.start(program, arguments);
}

void TimingSimulationRunner::consume() {
    const QString text = QString::fromLocal8Bit(process_.readAllStandardOutput());
    appendLog(text);
    if (phase_ != Phase::Simulate) return;
    simulationPending_ += text;
    qsizetype start = 0, end;
    while ((end = simulationPending_.indexOf(QLatin1Char('\n'), start)) >= 0) {
        consumeSimulationLine(simulationPending_.mid(start, end - start).trimmed());
        start = end + 1;
    }
    simulationPending_.remove(0, start);
    if (simulationPending_.size() > 65536) {
        failure_ = QStringLiteral("The simulator returned an oversized diagnostic line.");
        simulationPending_.clear();
    }
}

void TimingSimulationRunner::consumeSimulationLine(const QString &line) {
    static const QRegularExpression problem(QStringLiteral("^\\s*(?:ERROR:|FATAL:|SDF WARNING:|SDF ERROR:)|Unable to (?:open|match)|Invalid SDF"),
                                             QRegularExpression::CaseInsensitiveOption);
    if (!(line.startsWith(QStringLiteral("SDF WARNING:")) && line.contains(QStringLiteral("TIMINGCHECK not supported."))) &&
        problem.match(line).hasMatch()) annotationFailed_ = true;
    if (line == QStringLiteral("FUSECRAFT_TIMING_COMPLETE")) simulationComplete_ = true;
    if (!line.startsWith(QStringLiteral("FUSECRAFT_TIMING_VIOLATION\t"))) return;
    const auto fields = line.split(QLatin1Char('\t'));
    bool timeOk = false, requiredOk = false, observedOk = false;
    TimingViolation violation;
    if (fields.size() != 7) {
        failure_ = QStringLiteral("Malformed timing violation diagnostic.");
        return;
    }
    violation.timePs = fields[1].toULongLong(&timeOk);
    violation.instance = fields[2]; violation.kind = fields[3]; violation.signal = fields[4];
    violation.requiredPs = fields[5].toULongLong(&requiredOk);
    violation.observedPs = fields[6].toULongLong(&observedOk);
    if (!timeOk || !requiredOk || !observedOk ||
        (violation.kind != QStringLiteral("setup") && violation.kind != QStringLiteral("hold")) ||
        (violation.signal != QStringLiteral("d") && violation.signal != QStringLiteral("t") && violation.signal != QStringLiteral("ce"))) {
        failure_ = QStringLiteral("Malformed timing violation diagnostic.");
        return;
    }
    violation.vector = int(std::min<quint64>(violation.timePs / options_.vectorPeriodPs + 1,
                                           quint64(stimulus_.vectors.size())));
    violation.filePath = options_.simulationPath;
    if (!stimulus_.modified && violation.vector > 0)
        violation.line = stimulus_.vectors[violation.vector - 1].sourceLine;
    QString instance = violation.instance;
    instance.remove(QRegularExpression(QStringLiteral("\\.checked\\.timing_checks$")));
    instance = instance.section(QLatin1Char('.'), -1);
    violation.registerName = registerNames_.value(instance, instance);
    if (violations_.size() < 10000) violations_.append(violation);
    else ++omittedViolations_;
}

bool TimingSimulationRunner::prepareFitter(QString *errorOut) {
    const QString reportPath = uniqueFile(workingDirectory_, QStringLiteral(".fit"));
    QByteArray report;
    if (reportPath.isEmpty() || !readFile(reportPath, &report, errorOut))
        return fail(errorOut, QStringLiteral("No single fitter report was produced. Timing simulation requires an ATF150x, XC9500XL, XC9500 or ispMACH 4000 design."));
    QString reportText = QString::fromLocal8Bit(report);
    reportText.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    QString input, fitterName;
    QStringList arguments;
    static const QRegularExpression lc4kReport(QStringLiteral("^Design .+ fitted to (l[ac]4[0-9]+[a-z]*-[a-z0-9]+)"),
                                               QRegularExpression::CaseInsensitiveOption);
    if (lc4kReport.match(reportText).hasMatch()) {
        // cupl names the report of an ispMACH 4000 fit after the PLA that
        // machfitr fitted, and passes the timing options of the design's
        // PROPERTY lattice statement, which the PLA keeps, on the command line.
        const QString file = QFileInfo(reportPath).completeBaseName() + QStringLiteral(".pla");
        input = QDir(workingDirectory_).filePath(file);
        QByteArray pla;
        if (!QFileInfo(input).isFile() || !readFile(input, &pla, errorOut))
            return fail(errorOut, QStringLiteral("The machfitr input is missing."));
        fitterName = QStringLiteral("machfitr");
        arguments = {QStringLiteral("./") + file};
        static const QStringList passed = {QStringLiteral("tPD"), QStringLiteral("tpd_target"), QStringLiteral("tco_target"),
            QStringLiteral("tsu_target"), QStringLiteral("fmax_target"), QStringLiteral("timing_driven")};
        static const QRegularExpression property(QStringLiteral("^#\\$ PROPERTY\\s+lattice\\s+([^\\s=]+)\\s*=\\s*(.*?)[;\\s]*$"),
                                                 QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
        QMap<QString, QString> options;
        for (auto it = property.globalMatch(QString::fromLatin1(pla).remove(QLatin1Char('\r'))); it.hasNext();) {
            const auto match = it.next();
            for (const QString &name : passed)
                if (!match.captured(2).isEmpty() && match.captured(1).compare(name, Qt::CaseInsensitive) == 0)
                    options.insert(name, match.captured(2));
        }
        for (auto it = options.cbegin(); it != options.cend(); ++it)
            arguments << QStringLiteral("-str") << it.key() << it.value();
    } else if (reportText.startsWith(QStringLiteral("xc95fit fit report"))) {
        const auto flags = QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption;
        const auto design = QRegularExpression(QStringLiteral("^Design:\\s+([^\\r\\n]+)$"), flags).match(reportText);
        const auto device = QRegularExpression(QStringLiteral("^Device:\\s+(xc95[0-9]+(?:xl)?[-a-z0-9]*)\\s*$"), flags).match(reportText);
        if (!design.hasMatch() || !device.hasMatch())
            return fail(errorOut, QStringLiteral("The xc95fit report has no valid design and package."));
        const QString file = QFileInfo(design.captured(1).trimmed()).fileName();
        input = QDir(workingDirectory_).filePath(file);
        if (!QFileInfo(input).isFile() ||
            (QFileInfo(file).suffix().compare(QStringLiteral("pla"), Qt::CaseInsensitive) &&
             QFileInfo(file).suffix().compare(QStringLiteral("tt2"), Qt::CaseInsensitive)))
            return fail(errorOut, QStringLiteral("The xc95fit input is missing."));
        fitterName = QStringLiteral("xc95fit");
        arguments = {QStringLiteral("./") + file, QStringLiteral("-p"), device.captured(1)};
    } else {
        input = uniqueFile(workingDirectory_, QStringLiteral(".tt2"));
        static const QRegularExpression command(QStringLiteral("^fit(1502|1504|1508)(?:\\.exe)?\\s+[^\\r\\n]+"),
                                                 QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
        const auto match = command.match(reportText);
        if (input.isEmpty() || !match.hasMatch())
            return fail(errorOut, QStringLiteral("Timing simulation requires an ATF150x, XC9500XL, XC9500 or ispMACH 4000 fitted netlist."));
        fitterName = QStringLiteral("fit") + match.captured(1);
        arguments = QProcess::splitCommand(match.captured(0));
        arguments.removeFirst();
        const QSet<QString> outputOptions = {QStringLiteral("-o"), QStringLiteral("-jedec_file"), QStringLiteral("-vector_file"),
            QStringLiteral("-verilog_file"), QStringLiteral("-time_file"), QStringLiteral("-log_file"), QStringLiteral("-err_file")};
        for (int i = 0; i < arguments.size(); ++i) {
            const QString option = arguments[i].toLower();
            if (option == QStringLiteral("-verilog_sim") || option == QStringLiteral("-timing_netlist") ||
                option == QStringLiteral("-timing_report")) {
                if (i + 1 >= arguments.size()) return fail(errorOut, QStringLiteral("Incomplete fitter timing option."));
                arguments.removeAt(i);
                arguments.removeAt(i);
                --i;
            } else if (option == QStringLiteral("-i")) {
                if (++i >= arguments.size()) return fail(errorOut, QStringLiteral("Incomplete fitter input option."));
                arguments[i] = QFileInfo(input).fileName();
            } else if (outputOptions.contains(option)) {
                if (++i >= arguments.size()) return fail(errorOut, QStringLiteral("Incomplete fitter output option."));
                arguments[i] = QFileInfo(arguments[i]).fileName();
            }
        }
    }
    const QString stem = QFileInfo(input).completeBaseName();
    arguments << QStringLiteral("-str") << QStringLiteral("Verilog_sim") << QStringLiteral("sdf")
              << QStringLiteral("-str") << QStringLiteral("timing_report") << QStringLiteral("on");
    const QString fitter = executable(fitterName, {QFileInfo(options_.compilerProgram).absolutePath()});
    if (fitter.isEmpty()) return fail(errorOut, QStringLiteral("The %1 fitter was not found.").arg(fitterName));
    netlistPath_ = QDir(workingDirectory_).filePath(stem + QStringLiteral(".vo"));
    sdfPath_ = QDir(workingDirectory_).filePath(stem + QStringLiteral(".sdo"));
    // Do not accept timing files left by the first compiler invocation if a
    // technology or fitting option prevents this run from generating them.
    QFile::remove(netlistPath_);
    QFile::remove(sdfPath_);
    launch(Phase::Fit, fitter, arguments);
    return true;
}

bool TimingSimulationRunner::prepareSimulation(QString *errorOut) {
    QByteArray netlist, sdf, cells;
    if (!QFileInfo(sdfPath_).isFile())
        return fail(errorOut, QStringLiteral("No SDF delay data was generated for the selected device and speed grade. A functional-only netlist cannot be used for timing simulation."));
    if (!readFile(netlistPath_, &netlist, errorOut) || !readFile(sdfPath_, &sdf, errorOut)) return false;
    if (!sdf.contains("(IOPATH") || !sdf.contains("(DELAYFILE"))
        return fail(errorOut, QStringLiteral("The delay file does not contain SDF path delays."));
    QString netlistText = QString::fromUtf8(netlist);
    const bool xc95 = QRegularExpression(QStringLiteral("^[ \\t]*xc95xl_[a-zA-Z0-9_]+\\s"), QRegularExpression::MultilineOption).match(netlistText).hasMatch();
    const bool lc4k = QRegularExpression(QStringLiteral("^[ \\t]*lc4k_[a-zA-Z0-9_]+\\s"), QRegularExpression::MultilineOption).match(netlistText).hasMatch();
    if (lc4k) {
        const QString preloaded = addLc4kPreload(netlistText);
        if (preloaded != netlistText) {
            netlistText = preloaded;
            if (!writeFile(netlistPath_, netlistText.toUtf8(), errorOut)) return false;
        }
    }
    const QString cellName = xc95 ? QStringLiteral("xc95xl_cells.v")
                             : lc4k ? QStringLiteral("lc4k_cells.v") : QStringLiteral("atf150x_cells.v");
    const QDir app(QCoreApplication::applicationDirPath());
    QStringList candidates;
    if (!options_.cellsPath.isEmpty()) {
        candidates << QFileInfo(options_.cellsPath).dir().filePath(cellName);
        if (!xc95 && !lc4k) candidates << options_.cellsPath;
    }
    if (!options_.libraryPath.isEmpty())
        candidates << QFileInfo(options_.libraryPath).dir().filePath(QStringLiteral("verilog/") + cellName);
    candidates << app.filePath(QStringLiteral("../Resources/share/fusecraft/verilog/") + cellName)
               << app.filePath(QStringLiteral("../share/fusecraft/verilog/") + cellName);
    QString cellPath;
    for (const QString &candidate : candidates)
        if (QFileInfo(candidate).isFile()) { cellPath = candidate; break; }
    if (cellPath.isEmpty() || !readFile(cellPath, &cells, errorOut))
        return fail(errorOut, QStringLiteral("The simulation cell library %1 was not found.").arg(cellName));
    QByteArray checks;
    QString checksPath = QFileInfo(cellPath).dir().filePath(QStringLiteral("fusecraft_timing_checks.v"));
    if (!QFileInfo(checksPath).isFile() && !options_.libraryPath.isEmpty())
        checksPath = QFileInfo(options_.libraryPath).dir().filePath(QStringLiteral("verilog/fusecraft_timing_checks.v"));
    if (!readFile(checksPath, &checks, errorOut) ||
        !writeFile(QDir(workingDirectory_).filePath(QStringLiteral("fusecraft_timing_checks.v")), checks, errorOut)) return false;
    const QRegularExpression annotation(QStringLiteral("\\$sdf_annotate\\s*\\(\\s*\"([^\"]+)\"\\s*\\)"));
    const auto annotate = annotation.match(netlistText);
    if (!annotate.hasMatch() || annotate.captured(1) != QFileInfo(sdfPath_).fileName() ||
        !netlistText.contains(QStringLiteral("FUSECRAFT_SDF_ANNOTATE")))
        return fail(errorOut, QStringLiteral("The fitted netlist and SDF file do not have matching self-annotation metadata."));
    if (!sourceArgument_.isEmpty())
        stimulus_.loadCompanionMetadata(QDir(workingDirectory_).filePath(sourceArgument_));
    if (!stimulus_.resolvePhysicalPinNames(errorOut)) return false;
    TimingNetlist interface;
    TimingStimulus generated;
    if (!parseTimingNetlist(netlistText, &interface, errorOut) ||
        !makeTimingStimulus(stimulus_, interface, {options_.vectorPeriodPs, dumpName_}, &generated, errorOut)) return false;
    registerNames_ = interface.registers;
    for (const QString &note : generated.notes) appendLog(note + QLatin1Char('\n'));
    if (!writeFile(QDir(workingDirectory_).filePath(QStringLiteral("fusecraft_tb.v")), generated.verilog.toUtf8(), errorOut) ||
        !writeFile(QDir(workingDirectory_).filePath(cellName), cells, errorOut)) return false;
    QStringList arguments{QStringLiteral("-g2012"), QStringLiteral("-gspecify"), QStringLiteral("-DFUSECRAFT_SDF_ANNOTATE"),
                           QStringLiteral("-DFUSECRAFT_TIMING_CHECKS"), QStringLiteral("-I"), QStringLiteral("."),
                           QStringLiteral("-s"), QStringLiteral("fusecraft_tb"), QStringLiteral("-o"), QStringLiteral("fusecraft_timing.vvp")};
    if (!options_.iverilogBase.isEmpty()) arguments << QStringLiteral("-B") << options_.iverilogBase;
    arguments << QStringLiteral("fusecraft_tb.v") << QFileInfo(netlistPath_).fileName() << cellName;
    launch(Phase::Prepare, options_.iverilogProgram, arguments);
    return true;
}

void TimingSimulationRunner::processFinished(int code, QProcess::ExitStatus status) {
    if (!running_) return;
    deadline_.stop();
    consume();
    if (cancelled_) { finish(false, failure_.isEmpty() ? QStringLiteral("Timing simulation cancelled.") : failure_); return; }
    if (status != QProcess::NormalExit || code != 0) {
        finish(false, QStringLiteral("%1 failed (exit %2). See the simulation output.").arg(QFileInfo(process_.program()).fileName()).arg(code));
        return;
    }
    QString error;
    if (phase_ == Phase::Compile) {
        if (!prepareFitter(&error)) finish(false, error);
    } else if (phase_ == Phase::Fit) {
        if (!prepareSimulation(&error)) finish(false, error);
    } else if (phase_ == Phase::Prepare) {
        QStringList arguments{QStringLiteral("-n")};
        if (!options_.iverilogBase.isEmpty()) arguments << QStringLiteral("-M") << options_.iverilogBase;
        arguments.append(QStringLiteral("fusecraft_timing.vvp"));
        launch(Phase::Simulate, options_.vvpProgram, arguments);
    } else if (publishRecording(&error)) finish(true);
    else finish(false, error);
}

bool TimingSimulationRunner::publishRecording(QString *errorOut) {
    if (!simulationPending_.isEmpty()) consumeSimulationLine(simulationPending_.trimmed());
    simulationPending_.clear();
    if (!failure_.isEmpty()) return fail(errorOut, failure_);
    if (!simulationComplete_ || annotationFailed_)
        return fail(errorOut, QStringLiteral("The simulator did not complete with valid SDF annotation. See the simulation output."));
    const QString path = QDir(workingDirectory_).filePath(dumpName_);
    VcdDocument recording;
    if (!recording.loadFile(path, errorOut)) return false;
    if (!recording.hasTimescale || !recording.eventCount || recording.endTime == 0)
        return fail(errorOut, QStringLiteral("The simulator produced an empty or untimed recording."));
    QByteArray bytes;
    if (!readFile(path, &bytes, errorOut, 64 * 1024 * 1024)) return false;
    if (!writeFile(options_.outputPath, bytes, errorOut)) return false;
    if (!violations_.isEmpty())
        appendLog(QStringLiteral("%1 setup/hold violation(s); the timing recording is available for inspection.\n").arg(violations_.size()));
    if (omittedViolations_) appendLog(QStringLiteral("%1 additional timing violations omitted from the diagnostic list.\n").arg(omittedViolations_));
    return true;
}

void TimingSimulationRunner::stopProcess() {
    if (process_.state() == QProcess::NotRunning) return;
    if (process_.state() == QProcess::Starting && !process_.waitForStarted(3000)) { process_.kill(); return; }
    const qint64 pid = process_.processId();
    if (pid > 0) {
#ifdef Q_OS_UNIX
        ::kill(-static_cast<pid_t>(pid), SIGKILL);
#elif defined(Q_OS_WIN)
        QProcess tree;
        tree.start(qEnvironmentVariable("SystemRoot", "C:/Windows") + QStringLiteral("/System32/taskkill.exe"),
                   {QStringLiteral("/PID"), QString::number(pid), QStringLiteral("/T"), QStringLiteral("/F")});
        if (!tree.waitForFinished(3000)) { tree.kill(); tree.waitForFinished(1000); }
#endif
    }
    process_.kill();
}

void TimingSimulationRunner::cancel() {
    if (!running_) return;
    cancelled_ = true;
    stopProcess();
    if (process_.state() == QProcess::NotRunning) finish(false, QStringLiteral("Timing simulation cancelled."));
}

void TimingSimulationRunner::finish(bool succeeded, const QString &error) {
    if (!running_) return;
    deadline_.stop();
    running_ = false;
    if (!error.isEmpty()) appendLog(error + QLatin1Char('\n'));
    const QString path = succeeded ? options_.outputPath : QString();
    workspace_.reset();
    Q_EMIT finished(succeeded, path, error);
}
