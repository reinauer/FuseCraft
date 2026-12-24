// SPDX-License-Identifier: BSD-2-Clause
#include "../gui/fusecraft/device_library.h"
#include "../gui/fusecraft/error_catalog.h"
#include "../gui/fusecraft/verilog_project.h"
#include "../gui/waveform/SimDocument.h"
#include "../gui/common/timing_runner.h"
#include "../gui/common/user_name.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeDatabase>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringDecoder>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTcpSocket>
#include <QTextStream>
#include <QTimer>
#include <QUrlQuery>
#include <memory>
#include <cmath>
#include <csignal>

#ifdef Q_OS_UNIX
#include <cerrno>
#include <unistd.h>
#endif

namespace {
volatile std::sig_atomic_t quitRequested = 0;
void requestQuit(int) {
    quitRequested = 1;
}

constexpr qint64 maxFile = 4 * 1024 * 1024;
constexpr qint64 maxBody = 8 * maxFile;
const QStringList sourceTypes{"pld", "pds", "abl", "si", "inc", "dev", "v", "sv", "vhd", "vhdl", "vh", "svh", "pins", "json"};
const QStringList textTypes{"pld", "pds", "abl", "cupl", "si", "inc", "dev", "v", "sv", "vhd", "vhdl", "vh", "svh", "pins", "json", "synth", "rtlmap", "jed", "doc",
                            "lst", "so", "wo", "vcd", "vo", "sdo", "sim", "fit", "tal", "txt", "edf", "pla"};

qint64 fileReadLimit(const QString &path) {
    return QFileInfo(path).suffix().compare(QStringLiteral("vcd"), Qt::CaseInsensitive) == 0
        ? 64 * 1024 * 1024 : maxFile;
}

QByteArray digest(const QByteArray &data) {
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
}
QString readText(const QByteArray &data, bool *latin = nullptr) {
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString text = decoder.decode(data);
    if (latin)
        *latin = decoder.hasError();
    return decoder.hasError() ? QString::fromLatin1(data) : text;
}
QByteArray readFile(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > maxFile)
        return {};
    return f.read(maxFile + 1);
}
void reply(QTcpSocket *socket, int status, const QByteArray &body,
           const QByteArray &type = "application/json; charset=utf-8") {
    const QByteArray reason = status == 200 ? "OK" : status == 409 ? "Conflict" : "Request failed";
    socket->write("HTTP/1.1 " + QByteArray::number(status) + " " + reason +
                  "\r\n"
                  "Connection: close\r\nCache-Control: no-store\r\n"
                  "X-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n"
                  "Content-Security-Policy: default-src 'self'; script-src 'self'; "
                  "style-src 'self' 'unsafe-inline'; worker-src 'self' blob:; "
                  "img-src 'self' data:; font-src 'self' data:; connect-src 'self'; "
                  "frame-ancestors 'none'; base-uri 'none'\r\n"
                  "Content-Type: " +
                  type + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n");
    socket->write(body);
    socket->disconnectFromHost();
}
void json(QTcpSocket *socket, const QJsonObject &object, int status = 200) {
    reply(socket, status, QJsonDocument(object).toJson(QJsonDocument::Compact));
}
void error(QTcpSocket *socket, int status, const QString &message) {
    json(socket, {{"error", message}}, status);
}

class Workspace : public QObject {
  public:
    QString root, tools, library, token, origin;
    QTcpServer server;
    QProcess process;
    TimingSimulationRunner timingRunner;
    QTimer deadline;
    DeviceLibrary devices;
    ErrorCatalog catalog;
    QElapsedTimer clock;
    QString output, source, action, phase, jobId;
    QJsonArray diagnostics;
    bool running = false, cancelled = false;
    int exitCode = 0;
    qint64 duration = 0, started = 0;
    QString waveform;
    QString reference;
    QStringList compilerArguments, comparisonArguments;
    qsizetype phaseOffset = 0;

    Workspace(const QString &directory, const QString &bin, const QString &dl)
        : root(directory), tools(bin), library(dl) {
        for (int n = 0; n < 8; ++n)
            token +=
                QString::number(QRandomGenerator::system()->generate(), 16).rightJustified(8, '0');
        devices.loadLibrary(library);
        connect(&timingRunner, &TimingSimulationRunner::output, this, [this](const QString &text) {
            if (output.size() < 1024 * 1024) output += text.left(1024 * 1024 - output.size());
        });
        connect(&timingRunner, &TimingSimulationRunner::phaseChanged, this,
                [this](const QString &value) { phase = value; });
        connect(&timingRunner, &TimingSimulationRunner::finished, this,
                [this](bool succeeded, const QString &vcd, const QString &message) {
                    if (!message.isEmpty()) output += message + '\n';
                    if (succeeded && !cancelled) waveform = QDir(root).relativeFilePath(vcd);
                    collectDiagnostics();
                    for (const auto &violation : timingRunner.violations())
                        diagnostics.append(QJsonObject{{"file", QDir(root).relativeFilePath(violation.filePath)},
                            {"line", violation.line}, {"column", 0},
                            {"code", QStringLiteral("timing-") + violation.kind}, {"severity", "Error"},
                            {"message", violation.description()}, {"vector", violation.vector}});
                    finish(succeeded && timingRunner.violations().isEmpty() ? 0 : 1);
                });
        process.setProcessChannelMode(QProcess::MergedChannels);
#ifdef Q_OS_UNIX
        process.setChildProcessModifier([this] {
            // Fitters inherit this session, so cancellation stops the whole job.
            if (::setsid() < 0) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
                process.failChildProcessModifier("setsid", errno);
#else
                constexpr char message[] = "Cannot isolate tool process\n";
                (void)::write(STDERR_FILENO, message, sizeof(message) - 1);
                ::_exit(127);
#endif
            }
        });
#endif
        connect(&process, &QProcess::readyReadStandardOutput, this, [this] { consume(); });
        connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
            if (e == QProcess::FailedToStart) {
                output += process.errorString() + '\n';
                finish(-1);
            }
        });
        connect(&process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
                [this](int code, QProcess::ExitStatus status) {
                    consume();
                    if (status == QProcess::CrashExit)
                        code = -1;
                    collectDiagnostics();
                    if (code == 0 && !cancelled && phase == "compile" && action == "simulate") {
                        phase = "simulate";
                        launch();
                    } else
                        finish(code);
                });
        deadline.setSingleShot(true);
        connect(&deadline, &QTimer::timeout, this, [this] {
            output += "\nJob exceeded the three-minute time limit.\n";
            cancelled = true;
            stopProcess();
        });
        connect(&server, &QTcpServer::newConnection, this, [this] {
            while (auto *socket = server.nextPendingConnection())
                accept(socket);
        });
    }
    ~Workspace() override {
        cancelled = true;
        timingRunner.disconnect(this);
        timingRunner.cancel();
        if (process.state() != QProcess::NotRunning) {
            stopProcess();
            process.waitForFinished(3000);
        }
    }
    void stopProcess() {
        if (timingRunner.isRunning()) {
            timingRunner.cancel();
            return;
        }
        if (process.state() == QProcess::NotRunning)
            return;
        // Wait until the child has established its session before killing it.
        if (process.state() == QProcess::Starting && !process.waitForStarted(3000)) {
            process.kill();
            return;
        }
        const qint64 pid = process.processId();
        if (pid > 0) {
#ifdef Q_OS_UNIX
            ::kill(-static_cast<pid_t>(pid), SIGKILL);
#elif defined(Q_OS_WIN)
            QProcess tree;
            tree.start(qEnvironmentVariable("SystemRoot", "C:/Windows") +
                           "/System32/taskkill.exe",
                       {"/PID", QString::number(pid), "/T", "/F"});
            if (!tree.waitForFinished(3000)) {
                tree.kill();
                tree.waitForFinished(1000);
            }
            if (tree.exitStatus() != QProcess::NormalExit || tree.exitCode() != 0)
                output += "Could not terminate the tool process tree: " +
                          QString::fromLocal8Bit(tree.readAllStandardError()) + '\n';
#endif
        }
        process.kill();
    }
    QString path(const QString &relative) const {
        if (relative.isEmpty() || QDir::isAbsolutePath(relative) || relative.contains('\\'))
            return {};
        const QString clean = QDir::cleanPath(relative);
        if (clean == ".." || clean.startsWith("../") || clean.startsWith('.'))
            return {};
        const QFileInfo info(root + '/' + clean);
        const QString canonical = info.canonicalFilePath();
        if (!info.isFile() || info.isSymLink() || !canonical.startsWith(root + '/'))
            return {};
        if (!textTypes.contains(info.suffix().toLower()) || info.size() > fileReadLimit(relative))
            return {};
        return canonical;
    }
    QString destination(const QString &relative) const {
        if (relative.isEmpty() || QDir::isAbsolutePath(relative) || relative.contains('\\') ||
            relative.contains(QRegularExpression("[\\x00-\\x1f\\x7f]")))
            return {};
        const QStringList parts = relative.split('/');
        for (const auto &part : parts)
            if (part.isEmpty() || part.startsWith('.'))
                return {};
        for (int i = 0; i + 1 < parts.size(); ++i)
            if (parts[i] == "build" || parts[i] == "node_modules")
                return {};
        if (!sourceTypes.contains(QFileInfo(relative).suffix().toLower()) || parts.size() > 9)
            return {};
        QString parent = root;
        for (int i = 0; i + 1 < parts.size(); ++i) {
            parent += '/' + parts[i];
            QFileInfo info(parent);
            if (!info.exists()) {
                if (!QDir().mkdir(parent)) return {};
                info.refresh();
            }
            if (!info.isDir() || info.isSymLink() ||
                !info.canonicalFilePath().startsWith(root + '/')) return {};
        }
        return parent + '/' + parts.last();
    }
    QJsonArray files() const {
        QJsonArray result;
        QStringList dirs{root};
        while (!dirs.isEmpty() && result.size() < 3000) {
            const QString dir = dirs.takeFirst();
            const auto entries = QDir(dir).entryInfoList(
                QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name);
            for (const auto &entry : entries) {
                const QString rel = QDir(root).relativeFilePath(entry.filePath());
                if (entry.isDir()) {
                    if (rel.count('/') < 8 && entry.fileName() != "node_modules" &&
                        entry.fileName() != "build")
                        dirs.append(entry.filePath());
                } else if (textTypes.contains(entry.suffix().toLower()) &&
                           entry.size() <= fileReadLimit(rel)) {
                    result.append(
                        QJsonObject{{"path", rel},
                                    {"size", entry.size()},
                                    {"editable", sourceTypes.contains(entry.suffix().toLower())}});
                    if (result.size() >= 3000)
                        break;
                }
            }
        }
        return result;
    }
    void consume() {
        const auto bytes = process.readAllStandardOutput();
        if (output.size() < 1024 * 1024)
            output += QString::fromLatin1(bytes.left(1024 * 1024 - output.size()));
    }
    void collectDiagnostics() {
        const QFileInfo info(path(source));
        QString primary = phase == "simulate" || phase == "jedec"
                              ? info.path() + '/' + info.completeBaseName() + ".si"
                              : info.filePath();
        // Later phases report lines of the CUPL text written for RTL, ABEL-HDL and PALASM sources.
        const QString generated = VerilogProject::cuplText(info.filePath());
        if (phase == "compile" && generated != info.filePath() && QFileInfo::exists(generated))
            primary = generated;
        const auto list =
            catalog.parseToolOutput(output.mid(phaseOffset), primary, readText(readFile(primary)));
        for (const auto &d : list)
            diagnostics.append(QJsonObject{{"file", QDir(root).relativeFilePath(d.filePath)},
                                           {"line", d.line},
                                           {"column", d.column},
                                           {"code", d.code},
                                           {"severity", d.severity},
                                           {"message", d.message},
                                           {"vector", d.vectorNumber}});
    }
    // cupl --new-design or --new-simulation (File > New Project and New
    // Simulation): the spec, or the design text with fromPld, on standard
    // input; with write the files --output-dir writes, from a scratch folder.
    QJsonObject generate(const QJsonObject &request, QString *failure) {
        const QString kind = request["kind"].toString();
        const QString print = request["print"].toString();
        const bool fromPld = request["fromPld"].toBool();
        const bool write = request["write"].toBool();
        const QByteArray input = request["input"].toString().toUtf8();
        const QStringList designPrints{"", "source", "pins", "spec", "module", "unnumbered"};
        const QStringList simulationPrints{"", "si", "spec"};
        if ((kind != "design" && kind != "simulation") || !request["input"].isString() ||
            !(kind == "design" ? designPrints : simulationPrints).contains(print) ||
            (fromPld && kind != "simulation")) {
            *failure = "Unknown generator request";
            return {};
        }
        if (input.size() > maxFile) {
            *failure = "The generator input exceeds 4 MiB";
            return {};
        }
        QTemporaryDir scratch;
        if (write && !scratch.isValid()) {
            *failure = "Could not create a scratch folder";
            return {};
        }
        QStringList args{kind == "design" ? "--new-design" : "--new-simulation"};
        if (fromPld) args << "--from-pld";
        args << "-" << "-u" << library;
        if (!print.isEmpty()) args << "--print" << print;
        if (write) args << "--output-dir" << scratch.path();
#ifdef Q_OS_WIN
        const QString executable = tools + "/cupl.exe";
#else
        const QString executable = tools + "/cupl";
#endif
        QProcess generator;
        auto env = QProcessEnvironment::systemEnvironment();
        env.remove("LIBCUPL");
        generator.setProcessEnvironment(env);
        generator.start(executable, args);
        generator.write(input);
        generator.closeWriteChannel();
        if (!generator.waitForFinished(20000)) {
            generator.kill();
            generator.waitForFinished();
            *failure = "The generator did not finish";
            return {};
        }
        QJsonArray written;
        if (write)
            for (const QFileInfo &file : QDir(scratch.path()).entryInfoList(QDir::Files, QDir::Name))
                written.append(QJsonObject{{"path", file.fileName()},
                                           {"text", QString::fromUtf8(readFile(file.filePath()))}});
        return {{"status", generator.exitStatus() == QProcess::NormalExit ? generator.exitCode() : -1},
                {"output", QString::fromUtf8(generator.readAllStandardOutput())},
                {"errors", QString::fromUtf8(generator.readAllStandardError())},
                {"files", written}};
    }
    void launch() {
        const QFileInfo info(path(source));
        const QString tool = phase == "compile" ? "cupl" : phase == "compare" ? "jedcompare" : "csim";
#ifdef Q_OS_WIN
        const QString executable = tools + '/' + tool + ".exe";
#else
        const QString executable = tools + '/' + tool;
#endif
        process.setWorkingDirectory(phase == "compare" ? root : info.path());
        auto env = QProcessEnvironment::systemEnvironment();
        env.remove("LIBCUPL");
        process.setProcessEnvironment(env);
        QStringList args;
        if (phase == "compile") args = compilerArguments;
        else if (phase == "compare") args = comparisonArguments;
        else args = {phase == "jedec" ? "-flnw" : "-lnw"};
        args.prepend(library);
        args.prepend("-u");
        if (phase == "compare") args << "--" << source << reference;
        else args << "./" + info.fileName();
        phaseOffset = output.size();
        output += "\n› " + tool + ' ' + args.join(' ') + "\n\n";
        process.start(executable, args);
    }
    void finish(int code) {
        if (!running)
            return;
        deadline.stop();
        running = false;
        exitCode = cancelled ? -1 : code;
        duration = clock.elapsed();
        if (action != "timing" && (phase == "simulate" || phase == "jedec") && !cancelled) {
            QFileInfo p(path(source));
            const QString wo = p.path() + '/' + p.completeBaseName() + ".wo";
            if (QFileInfo(wo).lastModified().toMSecsSinceEpoch() >= started)
                waveform = QDir(root).relativeFilePath(wo);
        }
    }
    QJsonObject job() const {
        return {{"id", jobId},
                {"running", running},
                {"cancelled", cancelled},
                {"phase", phase},
                {"action", action},
                {"source", source},
                {"output", output},
                {"exitCode", exitCode},
                {"duration", running ? clock.elapsed() : duration},
                {"diagnostics", diagnostics},
                {"waveform", waveform}};
    }
    void accept(QTcpSocket *socket) {
        auto buffer = std::make_shared<QByteArray>();
        socket->setReadBufferSize(maxBody + 16384);
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        QTimer::singleShot(10000, socket, [socket] { socket->abort(); });
        connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer] {
            if (socket->property("handled").toBool())
                return;
            buffer->append(socket->readAll());
            auto reject = [&](int status, const QString &message) {
                socket->setProperty("handled", true);
                error(socket, status, message);
            };
            const qsizetype end = buffer->indexOf("\r\n\r\n");
            if (buffer->size() > maxBody + 16384 || (end < 0 && buffer->size() > 16384) ||
                end > 16384)
                return reject(413, "Request is too large");
            if (end < 0)
                return;
            const auto lines = buffer->left(end).split('\n');
            const auto request = lines.first().trimmed().split(' ');
            if (request.size() != 3 || !request[2].startsWith("HTTP/1."))
                return reject(400, "Invalid HTTP request");
            QMap<QByteArray, QByteArray> headers;
            for (int i = 1; i < lines.size(); ++i) {
                const auto colon = lines[i].indexOf(':');
                if (colon < 1)
                    return reject(400, "Invalid HTTP header");
                const auto key = lines[i].left(colon).trimmed().toLower();
                if (headers.contains(key))
                    return reject(400, "Duplicate HTTP header");
                headers[key] = lines[i].mid(colon + 1).trimmed();
            }
            if (headers.contains("transfer-encoding"))
                return reject(400, "Chunked requests are not supported");
            bool valid = true;
            const qint64 length = headers.contains("content-length")
                                      ? headers["content-length"].toLongLong(&valid)
                                      : 0;
            if (!valid || length < 0 || length > maxBody)
                return reject(413, "Invalid content length");
            if (buffer->size() < end + 4 + length)
                return;
            socket->setProperty("handled", true);
            if (headers.value("host") != QUrl(origin).authority().toUtf8() ||
                (headers.contains("origin") && headers["origin"] != origin.toUtf8()))
                return error(socket, 403, "Use the local FuseCraft Web address");
            const QUrl url = QUrl::fromEncoded(request[1]);
            if (!url.path().startsWith("/api/")) {
                if (request[0] != "GET")
                    return error(socket, 405, "Use GET for interface assets");
                const QString asset = url.path() == "/" ? "/index.html" : url.path();
                if (asset.contains(".."))
                    return error(socket, 404, "Asset not found");
                QFile f(":/web" + asset);
                if (!f.open(QIODevice::ReadOnly))
                    return error(socket, 404, "Asset not found");
                QByteArray mime = QMimeDatabase().mimeTypeForFile(asset).name().toUtf8();
                if (asset.endsWith(".js"))
                    mime = "text/javascript";
                return reply(socket, 200, f.readAll(), mime);
            }
            if (headers.value("authorization") != "Bearer " + token.toUtf8())
                return error(socket, 401, "Open the full launch URL to connect to this workspace");
            route(socket, request[0], url, buffer->mid(end + 4, length));
        });
    }
    void route(QTcpSocket *socket, const QByteArray &method, const QUrl &url,
               const QByteArray &body) {
        const QString endpoint = url.path();
        const QUrlQuery query(url);
        const QString queryPath = query.queryItemValue("path", QUrl::FullyDecoded);
        QJsonParseError parseError;
        QJsonObject data;
        if (method != "GET") {
            const auto document = QJsonDocument::fromJson(body, &parseError);
            if (parseError.error != QJsonParseError::NoError || !document.isObject())
                return error(socket, 400, "Expected a JSON object");
            data = document.object();
        }
        if (endpoint == "/api/workspace" && method == "GET")
            return json(socket, {{"name", QFileInfo(root).fileName()},
                                 {"root", root},
                                 {"files", files()},
                                 {"version", FUSECRAFT_VERSION},
                                 {"deviceCount", devices.devices().size()},
                                 {"library", devices.libraryName()},
                                 {"designer", defaultDesignerName()}});
        if (endpoint == "/api/devices" && method == "GET") {
            QJsonArray list;
            for (const DeviceInfo &device : devices.devices())
                list.append(QJsonObject{{"name", device.mnemonic.toLower()},
                                        {"pins", device.pins},
                                        {"package", device.packageGroup},
                                        {"fuses", int(device.fuses)},
                                        {"terms", device.productTerms}});
            return json(socket, {{"devices", list}});
        }
        if (endpoint == "/api/generate" && method == "POST") {
            const QJsonArray requests = data["requests"].toArray();
            if (requests.isEmpty() || requests.size() > 8)
                return error(socket, 400, "Send between one and eight generator requests");
            QJsonArray results;
            for (const auto &request : requests) {
                QString failure;
                const QJsonObject result = generate(request.toObject(), &failure);
                if (!failure.isEmpty()) return error(socket, 400, failure);
                results.append(result);
            }
            return json(socket, {{"results", results}});
        }
        if (endpoint == "/api/job" && method == "GET")
            return json(socket, job());
        if (endpoint == "/api/file" && method == "POST") {
            if (running) return error(socket, 409, "Wait for the current job to finish");
            if (!data["text"].isString()) return error(socket, 400, "Missing file text");
            const QByteArray bytes = data["text"].toString().toUtf8();
            if (bytes.size() > maxFile) return error(socket, 413, "File exceeds 4 MiB");
            if (files().size() >= 3000) return error(socket, 413, "The project exceeds 3000 files");
            const QString file = destination(data["path"].toString());
            if (file.isEmpty()) return error(socket, 400, "Choose a source path inside this workspace");
            QFile out(file);
            if (!out.open(QIODevice::WriteOnly | QIODevice::NewOnly))
                return error(socket, 409, "The file already exists or cannot be created");
            if (out.write(bytes) != bytes.size() || !out.flush()) {
                out.remove();
                return error(socket, 500, "Could not finish writing the new file");
            }
            return json(socket, {{"text", QString::fromUtf8(bytes)},
                                 {"revision", QString::fromLatin1(digest(bytes))},
                                 {"editable", true}, {"encoding", "UTF-8"},
                                 {"newline", bytes.contains("\r\n") ? "CRLF" : "LF"}});
        }
        if (endpoint == "/api/rename" && method == "POST") {
            if (running) return error(socket, 409, "Wait for the current job to finish");
            const QString old = path(data["path"].toString());
            if (old.isEmpty() || !sourceTypes.contains(QFileInfo(old).suffix().toLower()))
                return error(socket, 400, "Choose an editable source file to rename");
            QFile input(old);
            if (!input.open(QIODevice::ReadOnly)) return error(socket, 403, "Could not read the source file");
            const QByteArray bytes = input.read(maxFile + 1);
            if (input.error() != QFileDevice::NoError || bytes.size() > maxFile)
                return error(socket, 413, "Could not read the source within the file size limit");
            input.close();
            if (data["revision"].toString().toLatin1() != digest(bytes))
                return error(socket, 409, "The file changed on disk. Reload it before renaming.");
            const QString next = destination(data["newPath"].toString());
            if (next.isEmpty()) return error(socket, 400, "Choose a source path inside this workspace");
            if (old != next && !input.rename(next))
                return error(socket, 409, "The destination exists or the source could not be renamed");
            return json(socket, {{"revision", QString::fromLatin1(digest(bytes))}});
        }
        if (endpoint == "/api/file" && (method == "GET" || method == "PUT")) {
            const QString file = path(queryPath);
            if (file.isEmpty())
                return error(socket, 404, "File is unavailable or outside this workspace");
            QFile input(file);
            if (!input.open(QIODevice::ReadOnly))
                return error(socket, 403, "Could not read the file: " + input.errorString());
            const qint64 limit = fileReadLimit(file);
            QByteArray bytes = input.read(limit + 1);
            if (input.error() != QFileDevice::NoError || bytes.size() > limit)
                return error(socket, 413, QStringLiteral("File cannot be read within the %1 MiB limit").arg(limit / (1024 * 1024)));
            input.close();
            bool latin;
            const QString text = readText(bytes, &latin);
            if (method == "GET")
                return json(socket,
                            {{"text", text},
                             {"revision", QString::fromLatin1(digest(bytes))},
                             {"editable", sourceTypes.contains(QFileInfo(file).suffix().toLower())},
                             {"encoding", latin ? "Latin-1" : "UTF-8"},
                             {"newline", text.contains("\r\n") ? "CRLF" : "LF"}});
            if (!sourceTypes.contains(QFileInfo(file).suffix().toLower()))
                return error(socket, 403, "Generated files are read-only");
            if (running)
                return error(socket, 409, "Wait for the current job to finish before saving");
            if (data["revision"].toString().toLatin1() != digest(bytes))
                return error(socket, 409,
                             "The file changed on disk. Your edits are preserved; reload the file "
                             "to review the disk version.");
            if (!data["text"].isString())
                return error(socket, 400, "Missing file text");
            QString replacement = data["text"].toString();
            replacement.replace("\r\n", "\n");
            if (text.contains("\r\n"))
                replacement.replace("\n", "\r\n");
            if (latin)
                for (QChar ch : replacement)
                    if (ch.unicode() > 255)
                        return error(socket, 400,
                                     "This Latin-1 file cannot represent the new characters");
            bytes = latin ? replacement.toLatin1() : replacement.toUtf8();
            if (bytes.size() > maxFile)
                return error(socket, 413, "File exceeds 4 MiB");
            QSaveFile out(file);
            if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() ||
                !out.commit())
                return error(socket, 500, "Could not save the file: " + out.errorString());
            return json(socket, {{"revision", QString::fromLatin1(digest(bytes))}});
        }
        if (endpoint == "/api/run" && method == "POST") {
            if (running)
                return error(socket, 409, "A job is already running");
            const QString selected = path(data["source"].toString());
            const QString next = data["action"].toString();
            if (next != "build" && next != "simulate" && next != "jedec" && next != "compare" && next != "timing")
                return error(socket, 400, "Unknown job action");
            const bool jed = next == "jedec" || next == "compare";
            if (selected.isEmpty() || (jed ? QFileInfo(selected).suffix().toLower() != "jed" : !VerilogProject::isDesign(selected)))
                return error(socket, 400, jed ? "Select a JEDEC file" : "Select a CUPL, ABEL-HDL, PALASM, Verilog or VHDL source file to build");
            // An ABEL-HDL build writes the .si from the test vectors of the module.
            if ((next == "jedec" || (next == "simulate" && !VerilogProject::isAbel(selected))) &&
                !QFileInfo::exists(QFileInfo(selected).path() + '/' +
                                   QFileInfo(selected).completeBaseName() + ".si"))
                return error(socket, 400, "This design needs a matching .si vector file");
            if (data.contains("options") && !data["options"].isObject())
                return error(socket, 400, "Invalid tool options");
            const QJsonObject options = data["options"].toObject();
            quint64 periodPs = 100000;
            if (next == "timing" && options.contains("vectorPeriodPs")) {
                const auto value = options["vectorPeriodPs"];
                const double number = value.toDouble(-1);
                if (!value.isDouble() || !std::isfinite(number) || number != std::floor(number) ||
                    number < 4 || number > 1000000000000.0 || qint64(number) % 4)
                    return error(socket, 400, "The vector period must be a multiple of 4 ps from 4 ps to 1 second");
                periodPs = quint64(number);
            }
            if (options.contains("compiler") && !options["compiler"].isObject())
                return error(socket, 400, "Invalid compiler options");
            const QJsonObject compiler = options["compiler"].toObject();
            const QJsonValue minimization = compiler.value("minimization");
            if (!minimization.isUndefined() && (!minimization.isDouble() ||
                minimization.toDouble() != std::floor(minimization.toDouble()) ||
                minimization.toDouble() < 0 || minimization.toDouble() > 4))
                return error(socket, 400, "Select a minimization method from 0 to 4");
            QStringList compileArgs{"-jalxn", "-m" + QString::number(minimization.toInt(4))};
            const QList<QPair<QString, QString>> flags{
                {"secureDevice", "-g"}, {"oneHot", "-o"}, {"bestPolarity", "-kb"},
                {"keepXor", "-kx"}, {"shareTerms", "-ks"}, {"noSharing", "-r"},
                {"edif", "-t"}, {"pla", "-b"}, {"fusePlot", "-f"}};
            for (const auto &flag : flags) {
                if (compiler.contains(flag.first) && !compiler[flag.first].isBool())
                    return error(socket, 400, "Invalid compiler option: " + flag.first);
                if (compiler[flag.first].toBool()) compileArgs << flag.second;
            }
            if (compiler["shareTerms"].toBool() && compiler["noSharing"].toBool())
                return error(socket, 400, "Term sharing cannot be both enabled and disabled");
            QStringList compareArgs;
            QString nextReference;
            if (next == "compare") {
                const QString file = path(options["reference"].toString());
                if (file.isEmpty() || QFileInfo(file).suffix().toLower() != "jed")
                    return error(socket, 400, "Select a reference JEDEC file");
                nextReference = QDir(root).relativeFilePath(file);
                const QString device = options["device"].toString();
                if (!device.isEmpty()) {
                    if (!QRegularExpression("^[A-Za-z0-9_]+$").match(device).hasMatch())
                        return error(socket, 400, "Invalid device name");
                    compareArgs << "-d" << device;
                }
                if (options.contains("sequential") && !options["sequential"].isBool())
                    return error(socket, 400, "Invalid equivalence mode");
                const bool sequential = options["sequential"].toBool();
                if (sequential) compareArgs << "--sequential";
                struct Limit { const char *key; const char *flag; double min, max; };
                const Limit limits[] = {{"maxInputs", "--max-inputs", 0, 20},
                    {"maxStates", "--max-states", 1, 1000000},
                    {"maxTransitions", "--max-transitions", 1, 1000000000}};
                for (const auto &limit : limits) {
                    if (!options.contains(limit.key)) continue;
                    const QJsonValue value = options[limit.key];
                    const double number = value.toDouble(-1);
                    if (!value.isDouble() || number != std::floor(number) || number < limit.min || number > limit.max)
                        return error(socket, 400, "Invalid comparison limit: " + QString::fromLatin1(limit.key));
                    if (sequential || QString::fromLatin1(limit.key) == "maxInputs")
                        compareArgs << limit.flag << QString::number(qint64(number));
                }
            }
            if (!jed && VerilogProject::isSource(selected)) {
                VerilogProject rtl;
                QString failure;
                if (!VerilogProject::load(selected, &rtl, &failure) ||
                    !rtl.validate(selected, &failure))
                    return error(socket, 400, failure);
                for (const auto &input : rtl.inputFiles(selected)) {
                    const QString relative = QDir(root).relativeFilePath(input);
                    if (path(relative).isEmpty())
                        return error(socket, 400, "RTL project file is unavailable: " + relative);
                }
                for (const auto &include : rtl.includeDirectories) {
                    const QString directory = QFileInfo(selected).dir().filePath(include);
                    const QString canonical = QFileInfo(directory).canonicalFilePath();
                    if (canonical.isEmpty() || (canonical != root && !canonical.startsWith(root + '/')))
                        return error(socket, 400, "Include directory is outside this project: " + include);
                }
                compileArgs += rtl.arguments(selected);
                compileArgs << rtl.device;
            }
            compilerArguments = compileArgs;
            comparisonArguments = compareArgs;
            reference = nextReference;
            source = QDir(root).relativeFilePath(selected);
            action = next;
            phase = jed ? next : "compile";
            output.clear();
            diagnostics = {};
            waveform.clear();
            jobId = QString::number(QDateTime::currentMSecsSinceEpoch());
            started = QDateTime::currentMSecsSinceEpoch();
            running = true;
            cancelled = false;
            exitCode = 0;
            clock.start();
            deadline.start(180000);
            if (next == "timing") {
                TimingSimulationOptions timing;
                timing.sourcePath = selected;
                timing.projectDirectory = root;
                timing.simulationPath = SimDocument::findCompanionFile(selected, QStringLiteral(".si"));
#ifdef Q_OS_WIN
                timing.compilerProgram = tools + QStringLiteral("/cupl.exe");
#else
                timing.compilerProgram = tools + QStringLiteral("/cupl");
#endif
                timing.compilerArguments = compilerArguments;
                timing.libraryPath = library;
                timing.vectorPeriodPs = periodPs;
                timing.outputPath = QFileInfo(selected).dir().filePath(
                    QFileInfo(selected).completeBaseName() + QStringLiteral(".timing.vcd"));
                const QStringList cellCandidates{
                    QFileInfo(library).dir().filePath(QStringLiteral("verilog/atf150x_cells.v")),
                    QDir(tools).filePath(QStringLiteral("../share/fusecraft/verilog/atf150x_cells.v"))};
                for (const auto &candidate : cellCandidates) {
                    if (QFileInfo::exists(candidate)) { timing.cellsPath = candidate; break; }
                }
                QString failure;
                if (!timingRunner.start(timing, &failure)) {
                    output += failure + '\n';
                    finish(1);
                }
            } else launch();
            return json(socket, job());
        }
        if (endpoint == "/api/stop" && method == "POST") {
            if (running) {
                cancelled = true;
                stopProcess();
            }
            return json(socket, job());
        }
        if (endpoint == "/api/design" && method == "GET") {
            const QString file = path(queryPath);
            if (file.isEmpty())
                return error(socket, 404, "Design not found");
            SimDocument document;
            const QFileInfo sourceInfo(file);
            const QFileInfo simInfo(sourceInfo.path() + '/' + sourceInfo.completeBaseName() +
                                    ".sim");
            const bool compiled =
                simInfo.exists() && simInfo.lastModified() >= sourceInfo.lastModified();
            const QString metadata = VerilogProject::cuplText(file);
            if (compiled)
                document.loadCompanionMetadata(metadata);
            QString sourceText = readText(readFile(metadata));
            if (sourceText.isEmpty() && VerilogProject::isSource(file)) {
                VerilogProject rtl;
                if (VerilogProject::load(file, &rtl)) sourceText = "Device " + rtl.device + ';';
            }
            const auto map = QJsonDocument::fromJson(readFile(VerilogProject::companion(file, "rtlmap"))).object();
            QMap<QString, QString> labels;
            for (const auto &signal : map["signals"].toArray()) {
                const auto entry = signal.toObject();
                labels.insert(QString::number(entry["pin"].toInt()), entry["name"].toString());
            }
            sourceText.remove(
                QRegularExpression("/\\*.*?\\*/", QRegularExpression::DotMatchesEverythingOption));
            const auto match = QRegularExpression("\\bDevice\\s+(\\w+)\\s*;",
                                                  QRegularExpression::CaseInsensitiveOption)
                                   .match(sourceText);
            const auto device = devices.findDevice(match.captured(1));
            QJsonArray pins;
            for (const auto &p : document.pinMeta)
                if (!p.pinNumber.isEmpty())
                    pins.append(QJsonObject{{"number", p.pinNumber.toInt()},
                                            {"name", labels.value(p.pinNumber, p.name)},
                                            {"output", p.isOutput},
                                            {"activeLow", p.activeLowInDesign}});
            return json(socket, {{"device", match.captured(1)},
                                 {"known", device.isValid()},
                                 {"pins", device.pins},
                                 {"package", device.packageGroup},
                                 {"fuses", int(device.fuses)},
                                 {"terms", device.productTerms},
                                 {"assignments", pins},
                                 {"compiled", compiled}});
        }
        if (endpoint == "/api/waveform" && method == "GET") {
            const QString file = path(queryPath);
            if (file.isEmpty() || QFileInfo(file).suffix().toLower() != "wo")
                return error(socket, 404, "Waveform not found");
            SimDocument document;
            QString message;
            if (!document.loadFile(file, &message))
                return error(socket, 400, message);
            QJsonArray signals, errors;
            for (const auto &s : document.signalsList) {
                QJsonArray values;
                for (int i = 0; i < document.vectors.size(); ++i)
                    values.append(s.isBus() ? document.formatBusValue(s, i, BusRadix::Hex, false)
                                            : QString(document.pinState(i, s.members.value(0))));
                signals.append(QJsonObject{{"name", s.displayLabel()},
                                           {"bus", s.isBus()},
                                           {"width", s.width()},
                                           {"output", document.isSignalOutput(s)},
                                           {"values", values}});
            }
            for (int i = 0; i < document.vectors.size(); ++i)
                for (const auto &e : document.vectors[i].errors)
                    errors.append(QJsonObject{
                        {"vector", i}, {"pin", e.pinName}, {"expected", QString(e.expected)}});
            return json(socket, {{"signals", signals},
                                 {"errors", errors},
                                 {"count", document.vectors.size()},
                                 {"path", queryPath}});
        }
        error(socket, 404, "Unknown endpoint or method");
    }
};
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    std::signal(SIGINT, requestQuit);
    std::signal(SIGTERM, requestQuit);
#ifdef Q_OS_WIN
    std::signal(SIGBREAK, requestQuit);
#endif
#ifdef Q_OS_UNIX
    std::signal(SIGHUP, requestQuit);
#endif
    QTimer shutdown;
    QObject::connect(&shutdown, &QTimer::timeout, &app, [&app] {
        if (quitRequested)
            app.quit();
    });
    shutdown.start(100);
    QCoreApplication::setApplicationName("webcupl");
    QCoreApplication::setApplicationVersion(FUSECRAFT_VERSION);
    // The library installed beside the program.  LinCUPL called it
    // lincupl.dl, and LinCUPL 2.x put it in share/lincupl.
    QString defaultLibrary = QCoreApplication::applicationDirPath() + "/../share/fusecraft/fusecraft.dl";
    for (const char *older : {"/../share/fusecraft/lincupl.dl", "/../share/lincupl/lincupl.dl"}) {
        if (QFileInfo::exists(defaultLibrary))
            break;
        if (QFileInfo::exists(QCoreApplication::applicationDirPath() + older))
            defaultLibrary = QCoreApplication::applicationDirPath() + older;
    }
    QCommandLineParser parser;
    parser.setApplicationDescription("FuseCraft Web local logic workspace");
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument("directory", "Project directory", "[directory]");
    parser.addOptions({{{"p", "port"}, "Local port (0 chooses a free port)", "port", "0"},
                       {"no-browser", "Print the address without opening a browser"},
                       {"demo", "Create a persistent example project in the temporary directory"},
                       {"tools", "Directory containing cupl and csim", "directory",
                        QCoreApplication::applicationDirPath()},
                       {"library", "Device library", "file", defaultLibrary}});
    parser.process(app);
    bool validPort;
    const uint port = parser.value("port").toUInt(&validPort);
    if (!validPort || port > 65535 || parser.positionalArguments().size() > 1 ||
        (parser.isSet("demo") && !parser.positionalArguments().isEmpty()))
        parser.showHelp(1);
    QString root = parser.positionalArguments().value(0, QDir::currentPath());
    if (parser.isSet("demo")) {
        root = QDir::tempPath() + "/webcupl-demo-" +
               QString::number(QDateTime::currentMSecsSinceEpoch()) + "/counter";
        if (!QDir().mkpath(root))
            return 1;
        for (const QString &name : {QString("counter.pld"), QString("counter.si")}) {
            const QString destination = root + '/' + name;
            if (!QFile::copy(":/examples/" + name, destination))
                return 1;
            QFile::setPermissions(destination, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        }
    }
    root = QFileInfo(root).canonicalFilePath();
    const QString tools = QFileInfo(parser.value("tools")).canonicalFilePath();
    const QString library = QFileInfo(parser.value("library")).canonicalFilePath();
    if (!QFileInfo(root).isDir() || !QFileInfo(tools).isDir() || library.isEmpty()) {
        QTextStream(stderr)
            << "A project directory, tool directory and device library are required.\n";
        return 1;
    }
    Workspace workspace(root, tools, library);
    if (!workspace.server.listen(QHostAddress::LocalHost, quint16(port))) {
        QTextStream(stderr) << workspace.server.errorString() << '\n';
        return 1;
    }
    workspace.origin = "http://127.0.0.1:" + QString::number(workspace.server.serverPort());
    const QString url = workspace.origin + "/#token=" + workspace.token;
    QTextStream(stdout) << "FuseCraft Web\nWorkspace: " << root << "\n" << url << Qt::endl;
    if (!parser.isSet("no-browser")) {
#ifdef Q_OS_MACOS
        QProcess::startDetached("/usr/bin/open", {url});
#elif defined(Q_OS_WIN)
        QProcess::startDetached("rundll32", {"url.dll,FileProtocolHandler", url});
#else
        QProcess::startDetached("xdg-open", {url});
#endif
    }
    return app.exec();
}
