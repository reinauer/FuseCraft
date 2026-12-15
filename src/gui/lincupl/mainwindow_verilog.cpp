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
    // The device statement of a PALASM or ABEL-HDL source is in its own
    // syntax; its CUPL translation names the device the last build used.
    if (VerilogProject::isTranslated(source))
        return extractPldDeviceMnemonic(readText(VerilogProject::cuplText(source)));
    if (auto *editor = editorForPath(source)) return extractPldDeviceMnemonic(editor->toPlainText());
    return extractPldDeviceMnemonic(readText(source));
}

bool MainWindow::configureVerilogProject(const QString &source) {
    const bool vhdl = VerilogProject::isVhdl(source);
    const QString title = vhdl ? QStringLiteral("VHDL Project") : QStringLiteral("Verilog Project");
    const QString configPath = VerilogProject::companion(source, QStringLiteral("rtl.json"));
    if (auto *editor = editorForPath(configPath); editor && editor->document()->isModified())
        if (!saveTab(m_tabWidget->indexOf(editor), false)) return false;
    VerilogProject project;
    QString error;
    if (!VerilogProject::load(source, &project, &error)) {
        QMessageBox::warning(this, title, error);
        openFile(configPath, true);
        return false;
    }
    if (project.device.isEmpty()) project.device = QStringLiteral("g22v10");
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    dialog.resize(620, 590);
    auto *layout = new QVBoxLayout(&dialog);
    auto *help = new QLabel(QStringLiteral("Choose the top %1 and target device. Paths are relative to the design folder. Settings travel with the project in %2.")
                               .arg(vhdl ? QStringLiteral("entity") : QStringLiteral("module"), QFileInfo(configPath).fileName()), &dialog);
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
    sources->setPlaceholderText(QStringLiteral("One %1 source per line, including %2")
        .arg(vhdl ? QStringLiteral(".vhd or .vhdl") : QStringLiteral(".v or .sv"), QFileInfo(source).fileName()));
    includes->setPlaceholderText(QStringLiteral("One include folder per line (optional)"));
    defines->setPlaceholderText(QStringLiteral("One NAME=value definition per line (optional)"));
    for (auto *field : {sources, includes, defines}) field->setMaximumHeight(100);
    form->addRow(vhdl ? QStringLiteral("Top entity") : QStringLiteral("Top module"), top);
    form->addRow(QStringLiteral("Device"), device);
    form->addRow(QStringLiteral("Pin constraints"), pins);
    layout->addLayout(form);
    auto *tabs = new QTabWidget(&dialog);
    auto *sourceTab = new QWidget(tabs);
    auto *sourceForm = new QFormLayout(sourceTab);
    sourceForm->addRow(QStringLiteral("Source files"), sources);
    auto *libraryFiles = new QPlainTextEdit(sourceTab);
    QStringList libraries;
    for (const auto &entry : project.librarySources)
        libraries.append(entry.library + QLatin1Char('=') + entry.path);
    libraryFiles->setPlainText(libraries.join(QLatin1Char('\n')));
    libraryFiles->setPlaceholderText(QStringLiteral("One library=path.vhd per line, in analysis order"));
    libraryFiles->setMaximumHeight(100);
    if (vhdl) {
        sourceForm->addRow(QStringLiteral("Library sources"), libraryFiles);
        auto *order = new QLabel(QStringLiteral("Library sources are analyzed first, then additional source files in the listed order, then the primary source."), sourceTab);
        order->setWordWrap(true);
        sourceForm->addRow(order);
    } else libraryFiles->hide();
    auto *synthesisTab = new QWidget(tabs);
    auto *synthesisForm = new QFormLayout(synthesisTab);
    auto *architecture = new QLineEdit(project.architecture, synthesisTab);
    architecture->setPlaceholderText(QStringLiteral("Automatic (optional)"));
    auto *standard = new QComboBox(synthesisTab);
    standard->addItem(QStringLiteral("VHDL-2008"), QStringLiteral("08"));
    standard->addItem(QStringLiteral("VHDL-1993"), QStringLiteral("93"));
    standard->setCurrentIndex(standard->findData(project.vhdlStandard));
    auto *workLibrary = new QLineEdit(project.workLibrary, synthesisTab);
    QStringList genericValues;
    for (auto it = project.generics.cbegin(); it != project.generics.cend(); ++it)
        genericValues.append(it.key() + QLatin1Char('=') + it.value());
    auto *generics = new QPlainTextEdit(genericValues.join(QLatin1Char('\n')), synthesisTab);
    generics->setPlaceholderText(QStringLiteral("One NAME=value generic per line (optional)"));
    generics->setMaximumHeight(100);
    if (vhdl) {
        synthesisForm->addRow(QStringLiteral("Architecture"), architecture);
        synthesisForm->addRow(QStringLiteral("Language standard"), standard);
        synthesisForm->addRow(QStringLiteral("Work library"), workLibrary);
        synthesisForm->addRow(QStringLiteral("Generics"), generics);
        includes->hide();
        defines->hide();
    } else {
        synthesisForm->addRow(QStringLiteral("Include folders"), includes);
        synthesisForm->addRow(QStringLiteral("Definitions"), defines);
        architecture->hide();
        standard->hide();
        workLibrary->hide();
        generics->hide();
    }
    tabs->addTab(sourceTab, QStringLiteral("Sources"));
    tabs->addTab(synthesisTab, QStringLiteral("Synthesis"));
    layout->addWidget(tabs);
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
        project.includeDirectories = vhdl ? QStringList() : nonemptyLines(includes->toPlainText());
        project.defines.clear();
        project.generics.clear();
        auto &values = vhdl ? project.generics : project.defines;
        for (const auto &line : nonemptyLines(vhdl ? generics->toPlainText() : defines->toPlainText())) {
            const qsizetype separator = line.indexOf(QLatin1Char('='));
            const QString name = (separator < 0 ? line : line.left(separator)).trimmed();
            if (values.contains(name)) {
                errorLabel->setText(QStringLiteral("Duplicate name: %1").arg(name));
                return;
            }
            values.insert(name, separator < 0 ? (vhdl ? QString() : QStringLiteral("1")) : line.mid(separator + 1));
        }
        if (vhdl) {
            project.architecture = architecture->text().trimmed();
            project.vhdlStandard = standard->currentData().toString();
            project.workLibrary = workLibrary->text().trimmed();
            project.librarySources.clear();
            for (const auto &line : nonemptyLines(libraryFiles->toPlainText())) {
                const qsizetype separator = line.indexOf(QLatin1Char('='));
                if (separator < 0) {
                    errorLabel->setText(QStringLiteral("Use library=path.vhd for each library source."));
                    return;
                }
                project.librarySources.append({line.left(separator).trimmed(), line.mid(separator + 1).trimmed()});
            }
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
        QMessageBox::information(this, QStringLiteral("RTL Project"),
                                 QStringLiteral("Open a Verilog or VHDL design to edit its synthesis settings."));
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
        QMessageBox::warning(this, QStringLiteral("RTL Project"), error);
        return false;
    }
    for (const QString &path : project->inputFiles(source)) {
        if (!QFileInfo(path).isFile()) {
            QMessageBox::warning(this, QStringLiteral("RTL Project"),
                                 QStringLiteral("Project input does not exist:\n%1").arg(path));
            return false;
        }
    }
    return true;
}

void MainWindow::actionNewVerilogProject() {
    newRtlProject(false);
}

void MainWindow::actionNewVhdlProject() {
    newRtlProject(true);
}

void MainWindow::newRtlProject(bool vhdl) {
    const QString title = vhdl ? QStringLiteral("New VHDL Project") : QStringLiteral("New Verilog Project");
    QString path = QFileDialog::getSaveFileName(this, title,
        QDir(m_projectPld.isEmpty() ? QDir::currentPath() : QFileInfo(m_projectPld).absolutePath())
            .filePath(vhdl ? QStringLiteral("counter.vhd") : QStringLiteral("counter.v")),
        vhdl ? QStringLiteral("VHDL source (*.vhd *.vhdl)") : QStringLiteral("Verilog source (*.v *.sv)"));
    if (path.isEmpty()) return;
    if (vhdl ? !VerilogProject::isVhdl(path) :
               (!VerilogProject::isSource(path) || VerilogProject::isVhdl(path)))
        path += vhdl ? QStringLiteral(".vhd") : QStringLiteral(".v");
    ProjectAccess::selectedSaveFile(path);
    if (!ProjectAccess::ensureDirectory(QFileInfo(path).absolutePath(), this)) return;
    VerilogProject project = VerilogProject::defaults(path);
    project.top = QStringLiteral("counter");
    project.device = QStringLiteral("g22v10");
    const QByteArray verilogSource = "module counter(input clk, input reset, output reg [3:0] count);\n"
               "    always @(posedge clk)\n"
               "        if (reset) count <= 4'b0000;\n"
               "        else count <= count + 1'b1;\n"
               "endmodule\n";
    const QByteArray vhdlSource = "library ieee;\nuse ieee.std_logic_1164.all;\nuse ieee.numeric_std.all;\n\n"
        "entity counter is\n"
        "    port (clk, reset : in std_logic; count : out std_logic_vector(3 downto 0));\n"
        "end entity;\n\n"
        "architecture rtl of counter is\n"
        "    signal value : unsigned(3 downto 0);\n"
        "begin\n"
        "    count <= std_logic_vector(value);\n"
        "    process (clk)\n"
        "    begin\n"
        "        if rising_edge(clk) then\n"
        "            if reset = '1' then value <= (others => '0');\n"
        "            else value <= value + 1;\n"
        "            end if;\n"
        "        end if;\n"
        "    end process;\n"
        "end architecture;\n";
    const QMap<QString, QByteArray> files = {
        {path, vhdl ? vhdlSource : verilogSource},
        {VerilogProject::companion(path, QStringLiteral("pins")),
            "clk : 1\nreset : 2\ncount[0] : 23\ncount[1] : 22\ncount[2] : 21\ncount[3] : 20\n"}
    };
    QStringList outputPaths = files.keys();
    outputPaths.append(VerilogProject::companion(path, QStringLiteral("rtl.json")));
    for (const QString &file : outputPaths) {
        if (QFileInfo::exists(file)) {
            QMessageBox::warning(this, title,
                QStringLiteral("Choose a new project name. This file already exists:\n%1").arg(file));
            return;
        }
    }
    QString error;
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        if (!ProjectAccess::writeFile(it.key(), it.value(), &error)) {
            QMessageBox::warning(this, title, error);
            return;
        }
    }
    if (!project.save(path, &error)) {
        QMessageBox::warning(this, title, error);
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
