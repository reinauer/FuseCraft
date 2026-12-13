// SPDX-License-Identifier: BSD-2-Clause
#include "mainwindow.h"
#include "../common/project_access.h"
#include "code_editor.h"
#include "pin_diagram.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QTabWidget>
#include <QTextBrowser>
#include <QVBoxLayout>
#ifdef Q_OS_UNIX
#include <cerrno>
#include <csignal>
#include <unistd.h>
#endif

namespace {
QStringList nonemptyLines(const QString &text) {
    QStringList result;
    for (const QString &line : text.split(QLatin1Char('\n')))
        if (!line.trimmed().isEmpty()) result.append(line.trimmed());
    return result;
}
QString readText(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}
}

QString MainWindow::designDevice(const QString &source) const {
    if (VerilogProject::isSource(source)) {
        VerilogProject project;
        return VerilogProject::load(source, &project) ? project.device : QString();
    }
    if (auto *editor = editorForPath(source)) return extractPldDeviceMnemonic(editor->toPlainText());
    return extractPldDeviceMnemonic(readText(source));
}

bool MainWindow::configureVerilogProject(const QString &source) {
    const QString configPath = VerilogProject::companion(source, QStringLiteral("rtl.json"));
    if (auto *editor = editorForPath(configPath); editor && editor->document()->isModified())
        if (!saveTab(m_tabWidget->indexOf(editor), false)) return false;
    VerilogProject project;
    QString error;
    if (!VerilogProject::load(source, &project, &error)) {
        QMessageBox::warning(this, QStringLiteral("Verilog Project"), error);
        openFile(configPath, true);
        return false;
    }
    if (project.device.isEmpty()) project.device = QStringLiteral("g22v10");
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Verilog Project"));
    dialog.resize(620, 590);
    auto *layout = new QVBoxLayout(&dialog);
    auto *help = new QLabel(QStringLiteral("Choose the top module and target device. File and folder paths are relative to the design folder. Settings travel with the project in %1.")
                               .arg(QFileInfo(configPath).fileName()), &dialog);
    help->setWordWrap(true);
    layout->addWidget(help);
    auto *form = new QFormLayout;
    auto *top = new QLineEdit(project.top, &dialog);
    auto *device = new QComboBox(&dialog);
    device->setEditable(true);
    for (const auto &info : m_deviceLib.devices()) device->addItem(info.mnemonic);
    device->setCurrentText(project.device);
    auto *pins = new QLineEdit(project.pinFile, &dialog);
    pins->setPlaceholderText(QStringLiteral("counter.pins — one port : pin per line"));
    auto *sources = new QPlainTextEdit(project.sources.join(QLatin1Char('\n')), &dialog);
    auto *includes = new QPlainTextEdit(project.includeDirectories.join(QLatin1Char('\n')), &dialog);
    QStringList definitions;
    for (auto it = project.defines.cbegin(); it != project.defines.cend(); ++it)
        definitions.append(it.key() + QLatin1Char('=') + it.value());
    auto *defines = new QPlainTextEdit(definitions.join(QLatin1Char('\n')), &dialog);
    sources->setPlaceholderText(QStringLiteral("One .v or .sv source per line, including %1").arg(QFileInfo(source).fileName()));
    includes->setPlaceholderText(QStringLiteral("One include folder per line (optional)"));
    defines->setPlaceholderText(QStringLiteral("One NAME=value definition per line (optional)"));
    for (auto *field : {sources, includes, defines}) field->setMaximumHeight(100);
    form->addRow(QStringLiteral("Top module"), top);
    form->addRow(QStringLiteral("Device"), device);
    form->addRow(QStringLiteral("Pin constraints"), pins);
    form->addRow(QStringLiteral("Source files"), sources);
    form->addRow(QStringLiteral("Include folders"), includes);
    form->addRow(QStringLiteral("Definitions"), defines);
    layout->addLayout(form);
    auto *errorLabel = new QLabel(&dialog);
    errorLabel->setWordWrap(true);
    layout->addWidget(errorLabel);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        project.top = top->text().trimmed();
        project.device = device->currentText().trimmed();
        project.pinFile = pins->text().trimmed();
        project.sources = nonemptyLines(sources->toPlainText());
        project.includeDirectories = nonemptyLines(includes->toPlainText());
        project.defines.clear();
        for (const auto &line : nonemptyLines(defines->toPlainText())) {
            const qsizetype separator = line.indexOf(QLatin1Char('='));
            const QString name = (separator < 0 ? line : line.left(separator)).trimmed();
            if (project.defines.contains(name)) {
                errorLabel->setText(QStringLiteral("Duplicate definition: %1").arg(name));
                return;
            }
            project.defines.insert(name, separator < 0 ? QStringLiteral("1") : line.mid(separator + 1));
        }
        if (!project.validate(source, &error) || !project.save(source, &error)) {
            errorLabel->setText(error);
            return;
        }
        dialog.accept();
    });
    if (dialog.exec() != QDialog::Accepted) return false;
    if (auto *editor = editorForPath(configPath)) {
        editor->setPlainText(readText(configPath));
        editor->document()->setModified(false);
    }
    m_deviceOverride.clear();
    m_sourceDeviceMnemonic = project.device;
    m_inspectorRevision = -1;
    invalidateWorkspaceResult(true);
    updateCompanionSidebar();
    updateWindowTitleAndStatus();
    return true;
}

void MainWindow::actionVerilogSettings() {
    const QString source = activeDesignPldPath();
    if (!VerilogProject::isSource(source)) {
        QMessageBox::information(this, QStringLiteral("Verilog Project"),
                                 QStringLiteral("Open a .v or .sv design to edit its synthesis settings."));
        return;
    }
    configureVerilogProject(source);
}

bool MainWindow::prepareVerilogProject(const QString &source, VerilogProject *project) {
    // Save all editable project tabs, including included headers and constraints,
    // before loading the sidecar and starting synthesis.
    const QDir directory = QFileInfo(source).dir();
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        auto *editor = editorAt(i);
        if (!editor || editor->isReadOnly() || !editor->document()->isModified()) continue;
        const QString relative = directory.relativeFilePath(editor->filePath());
        if (relative != QStringLiteral("..") && !relative.startsWith(QStringLiteral("../")))
            if (!saveTab(i, false)) return false;
    }
    if (!QFileInfo::exists(VerilogProject::companion(source, QStringLiteral("rtl.json"))) &&
        !configureVerilogProject(source)) return false;
    QString error;
    if (!VerilogProject::load(source, project, &error)) {
        QMessageBox::warning(this, QStringLiteral("Verilog Project"), error);
        return false;
    }
    for (const QString &path : project->inputFiles(source)) {
        if (!QFileInfo(path).isFile()) {
            QMessageBox::warning(this, QStringLiteral("Verilog Project"),
                                 QStringLiteral("Project input does not exist:\n%1").arg(path));
            return false;
        }
    }
    return true;
}

void MainWindow::actionNewVerilogProject() {
    QString path = QFileDialog::getSaveFileName(this, QStringLiteral("New Verilog Project"),
        QDir(m_projectPld.isEmpty() ? QDir::currentPath() : QFileInfo(m_projectPld).absolutePath()).filePath(QStringLiteral("counter.v")),
        QStringLiteral("Verilog source (*.v *.sv)"));
    if (path.isEmpty()) return;
    if (!VerilogProject::isSource(path)) path += QStringLiteral(".v");
    ProjectAccess::selectedSaveFile(path);
    if (!ProjectAccess::ensureDirectory(QFileInfo(path).absolutePath(), this)) return;
    VerilogProject project = VerilogProject::defaults(path);
    project.top = QStringLiteral("counter");
    project.device = QStringLiteral("g22v10");
    const QMap<QString, QByteArray> files = {
        {path, "module counter(input clk, input reset, output reg [3:0] count);\n"
               "    always @(posedge clk)\n"
               "        if (reset) count <= 4'b0000;\n"
               "        else count <= count + 1'b1;\n"
               "endmodule\n"},
        {VerilogProject::companion(path, QStringLiteral("pins")),
            "clk : 1\nreset : 2\ncount[0] : 23\ncount[1] : 22\ncount[2] : 21\ncount[3] : 20\n"}
    };
    QStringList outputPaths = files.keys();
    outputPaths.append(VerilogProject::companion(path, QStringLiteral("rtl.json")));
    for (const QString &file : outputPaths) {
        if (QFileInfo::exists(file)) {
            QMessageBox::warning(this, QStringLiteral("New Verilog Project"),
                QStringLiteral("Choose a new project name. This file already exists:\n%1").arg(file));
            return;
        }
    }
    QString error;
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        if (!ProjectAccess::writeFile(it.key(), it.value(), &error)) {
            QMessageBox::warning(this, QStringLiteral("New Verilog Project"), error);
            return;
        }
    }
    if (!project.save(path, &error)) {
        QMessageBox::warning(this, QStringLiteral("New Verilog Project"), error);
        return;
    }
    openProject(path);
    openFile(VerilogProject::companion(path, QStringLiteral("pins")), false);
}

bool MainWindow::updateVerilogInspector(const QString &source, const QString &mnemonic) {
    if (!VerilogProject::isSource(source)) return false;
    const DeviceInfo info = m_deviceLib.findDevice(mnemonic);
    QMap<int, SourcePin> pins;
    QString html;
    const auto document = QJsonDocument::fromJson(readText(VerilogProject::companion(source, QStringLiteral("rtlmap"))).toUtf8());
    const auto map = document.object();
    const bool compiled = map.value(QStringLiteral("device")).toString().compare(mnemonic, Qt::CaseInsensitive) == 0;
    if (compiled) {
        for (const auto &entry : map.value(QStringLiteral("signals")).toArray()) {
            const auto signal = entry.toObject();
            const int pin = signal.value(QStringLiteral("pin")).toVariant().toInt();
            if (pin < 1 || pin > info.pins || signal.value(QStringLiteral("internal")).toBool()) continue;
            SourcePin assignment;
            assignment.name = signal.value(QStringLiteral("name")).toString();
            assignment.symbol = signal.value(QStringLiteral("symbol")).toString();
            assignment.output = signal.value(QStringLiteral("direction")).toString() != QStringLiteral("input");
            pins.insert(pin, assignment);
        }
    } else {
        VerilogProject project;
        if (VerilogProject::load(source, &project)) {
            static const QRegularExpression constraint(QStringLiteral(R"(^\s*(\S+)\s*:\s*(\d+)\s*(?:[#;].*)?$)"));
            for (const QString &line : readText(QFileInfo(source).dir().filePath(project.pinFile)).split(QLatin1Char('\n'))) {
                const auto match = constraint.match(line);
                if (match.hasMatch()) pins.insert(match.captured(2).toInt(), {match.captured(1), 0, false, false, {}});
            }
        }
    }
    for (auto it = pins.cbegin(); it != pins.cend(); ++it)
        html += QStringLiteral("<p><b>PIN %1</b><br>%2</p>").arg(it.key()).arg(it->name.toHtmlEscaped());
    html += compiled ? QStringLiteral("<p>Signal names from the last synthesis. Build again after editing the design or constraints.</p>")
                     : QStringLiteral("<p>Pin constraints. Build the design to resolve port directions and mapped signals.</p>");
    m_pinDiagram->setMappedDesign(mnemonic, info.pins, info.packageGroup, pins);
    m_pinBrowser->setHtml(html);
    return true;
}

void MainWindow::configureToolProcess() {
#ifdef Q_OS_UNIX
    m_process->setChildProcessModifier([this] {
        if (::setsid() < 0) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
            m_process->failChildProcessModifier("setsid", errno);
#else
            static const char message[] = "Could not create compiler process group\n";
            (void)::write(STDERR_FILENO, message, sizeof(message) - 1);
            ::_exit(127);
#endif
        }
    });
#endif
}

void MainWindow::killToolProcess() {
    if (!m_process || m_process->state() == QProcess::NotRunning) return;
    if (m_process->state() == QProcess::Starting) m_process->waitForStarted(3000);
    const qint64 pid = m_process->processId();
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
    m_process->kill();
}
