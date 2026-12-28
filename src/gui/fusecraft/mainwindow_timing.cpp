// SPDX-License-Identifier: BSD-2-Clause
#include "mainwindow.h"
#include "code_editor.h"
#include "pin_diagram.h"
#include "tool_paths.h"
#include "../common/action_icons.h"
#include "../common/timing_runner.h"
#include "../common/timing_widget.h"
#include "../common/project_access.h"
#include "../common/source_tree.h"
#include "../waveform/WaveformView.h"
#include "../waveform/TimedWaveformView.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDockWidget>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QInputDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QSettings>
#include <QStatusBar>
#include <QTabWidget>
#include <QStackedWidget>
#include <QToolBar>
#include <QTextCursor>
#include <QTextBrowser>
#include <QTreeWidget>
#include <QVBoxLayout>

void MainWindow::buildTimingWorkbench() {
    m_timingRunner = new TimingSimulationRunner(this);
    m_runTimingAction = new QAction(fusecraftIcon(QStringLiteral("simulate")),
                                   QStringLiteral("Run Timing Simulation…"), this);
    m_runTimingAction->setObjectName(QStringLiteral("RunTimingSimulation"));
    m_runTimingAction->setToolTip(QStringLiteral("Fit a saved design and simulate its Verilog netlist with SDF delays"));
    connect(m_runTimingAction, &QAction::triggered, this, &MainWindow::actionRunTimingSimulation);
    m_cancelTimingAction = new QAction(QStringLiteral("Cancel timing"), this);
    m_cancelTimingAction->setObjectName(QStringLiteral("CancelTimingSimulation"));
    m_cancelTimingAction->setEnabled(false);
    connect(m_cancelTimingAction, &QAction::triggered, this, &MainWindow::stopTimingSimulation);
    connect(m_timingRunner, &TimingSimulationRunner::output, this, [this](const QString &text) {
        QTextCursor cursor = m_buildLogEdit->textCursor();
        cursor.movePosition(QTextCursor::End);
        cursor.insertText(text);
        m_buildLogEdit->setTextCursor(cursor);
        m_buildLogEdit->ensureCursorVisible();
    });
    connect(m_timingRunner, &TimingSimulationRunner::phaseChanged, this, [this](const QString &phase) {
        setWorkspaceState(phase, QStringLiteral("running"));
        m_waveformStatus->setText(phase);
    });
    connect(m_timingRunner, &TimingSimulationRunner::finished, this,
            [this](bool succeeded, const QString &vcdPath, const QString &error) {
        m_runTimingAction->setEnabled(m_process->state() == QProcess::NotRunning);
        m_cancelTimingAction->setEnabled(false);
        m_stopToolAction->setEnabled(m_process->state() != QProcess::NotRunning);
        const auto &violations = m_timingRunner->violations();
        m_lastRunOk = succeeded && violations.isEmpty();
        m_lastExitCode = m_lastRunOk ? 0 : succeeded ? 1 : -1;
        if (!error.isEmpty()) m_buildLogEdit->appendPlainText(QStringLiteral("\n[Timing] %1").arg(error));
        QString message = m_timingCancelled ? QStringLiteral("Timing simulation stopped")
            : succeeded && !violations.isEmpty() ? QStringLiteral("Timing violations")
            : succeeded ? QStringLiteral("Timing simulation complete") : QStringLiteral("Timing simulation failed");
        if (succeeded && m_jobWorkspaceGeneration == m_workspaceGeneration) {
            QString loadError;
            if (!openRecording(vcdPath, &loadError)) {
                m_lastRunOk = false;
                m_lastExitCode = -1;
                message = QStringLiteral("Cannot open timing recording");
                m_buildLogEdit->appendPlainText(loadError);
            }
        } else if (succeeded) {
            m_buildLogEdit->appendPlainText(QStringLiteral(
                "Source or target changed during timing simulation. Recording saved to %1.").arg(vcdPath));
        }
        if (succeeded && m_jobWorkspaceGeneration == m_workspaceGeneration) {
            for (const auto &violation : violations) {
                DiagnosticItem d;
                d.code = QStringLiteral("timing-") + violation.kind;
                d.severity = QStringLiteral("Error");
                d.message = violation.description();
                d.filePath = violation.filePath;
                d.line = violation.line;
                d.vectorNumber = violation.vector;
                const int index = m_diagnostics.size();
                m_diagnostics.append(d);
                auto *item = new QTreeWidgetItem(m_diagTree);
                item->setText(0, d.severity);
                item->setText(1, d.code);
                item->setText(2, QFileInfo(d.filePath).fileName());
                item->setText(3, d.line > 0 ? QString::number(d.line) : QStringLiteral("Vec %1").arg(d.vectorNumber));
                item->setText(4, d.message);
                item->setData(0, Qt::UserRole, index);
                item->setForeground(0, QColor(210, 45, 55));
            }
            m_bottomTabs->setTabText(0, QStringLiteral("Diagnostics (%1)").arg(m_diagnostics.size()));
            applyDiagnosticsToEditors();
        }
        finishWorkspaceState(message, m_lastRunOk ? QStringLiteral("success")
                                                : m_timingCancelled ? QStringLiteral("neutral") : QStringLiteral("error"));
        statusBar()->showMessage(message, 5000);
        updateCompanionSidebar();
    });
    m_waveformPage = new QWidget(m_bottomTabs);
    auto *layout = new QVBoxLayout(m_waveformPage);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *toolbar = new QToolBar(m_waveformPage);
    m_waveformMode = new QComboBox(toolbar);
    m_waveformMode->setObjectName(QStringLiteral("WorkbenchWaveformMode"));
    m_waveformMode->setAccessibleName(QStringLiteral("Waveform mode"));
    m_waveformMode->addItems({QStringLiteral("Vectors"), QStringLiteral("VCD recording")});
    toolbar->addWidget(m_waveformMode);
    m_waveformStatus = new QLabel(m_waveformPage);
    m_waveformStatus->setTextFormat(Qt::PlainText);
    toolbar->addWidget(m_waveformStatus);
    m_waveformView = new WaveformEditorWidget(m_waveformPage);
    m_waveformView->setObjectName(QStringLiteral("WorkbenchWaveforms"));
    m_waveformView->setReadOnly(true);
    m_waveformView->setDocument(&m_waveformDocument);
    m_waveformView->setColorTheme(palette().color(QPalette::Base).lightness() < 128
        ? WaveformColorTheme::darkAnalyzer() : WaveformColorTheme::lightAnalyzer());
    m_timedWaveformView = new TimedWaveformView(m_waveformPage);
    m_timedWaveformView->setDocument(&m_recording);
    m_waveformStack = new QStackedWidget(m_waveformPage);
    m_waveformStack->addWidget(m_waveformView);
    m_waveformStack->addWidget(m_timedWaveformView);
    connect(m_waveformMode, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_waveformStack->setCurrentIndex(index);
        if (index == 1) m_waveformStatus->setText(m_recording.filePath.isEmpty()
            ? QStringLiteral("Open a VCD recording to inspect timestamps.")
            : QFileInfo(m_recording.filePath).fileName());
        else refreshTimingWorkbench();
    });
    toolbar->addAction(QStringLiteral("Open VCD…"), this, [this] {
        const QString design = activeDesignPldPath();
        const auto path = QFileDialog::getOpenFileName(this, QStringLiteral("Open VCD recording"),
            ProjectAccess::startFolder(design.isEmpty() ? QString() : QFileInfo(design).absolutePath()),
            QStringLiteral("VCD recordings (*.vcd *.VCD)"));
        if (path.isEmpty()) return;
        QString error;
        if (!openRecording(path, &error) && !error.isEmpty())
            QMessageBox::warning(this, QStringLiteral("Open VCD recording"), error);
    });
    toolbar->addAction(QStringLiteral("Zoom in"), this, [this] {
        if (m_waveformMode->currentIndex()) m_timedWaveformView->zoomIn(); else m_waveformView->zoomIn();
    });
    toolbar->addAction(QStringLiteral("Zoom out"), this, [this] {
        if (m_waveformMode->currentIndex()) m_timedWaveformView->zoomOut(); else m_waveformView->zoomOut();
    });
    toolbar->addAction(QStringLiteral("Fit"), this, [this] {
        if (m_waveformMode->currentIndex()) m_timedWaveformView->zoomFit(); else m_waveformView->zoomFit();
    });
    toolbar->addAction(QStringLiteral("Edit Vectors"), this, &MainWindow::actionShowWaveforms)
        ->setObjectName(QStringLiteral("EditVectors"));
    toolbar->addSeparator();
    toolbar->addAction(m_runTimingAction);
    toolbar->addAction(m_cancelTimingAction);
    layout->addWidget(toolbar);
    layout->addWidget(m_waveformStack, 1);
    m_bottomTabs->addTab(m_waveformPage, QStringLiteral("Waveforms"));
    m_timingWidget = new TimingWidget(m_bottomTabs);
    m_timingWidget->setObjectName(QStringLiteral("WorkbenchTiming"));
    m_bottomTabs->addTab(m_timingWidget, QStringLiteral("Timing"));
    connect(m_timingWidget, &TimingWidget::pathSelected, this,
        [this](const QStringList &names, const QStringList &pins) {
            m_pinDiagram->setHighlightedSignals(names, pins);
            m_waveformView->setHighlightedSignals(names);
            m_timedWaveformView->setSelectedSignals(names);
            m_waveformStatus->setText(names.isEmpty() ? QStringLiteral("Vector simulation")
                : QStringLiteral("Selected path: %1").arg(names.join(QStringLiteral(" → "))));
        });
    connect(m_bottomTabs, &QTabWidget::currentChanged, this, [this](int index) {
        if (m_bottomTabs->widget(index) == m_timingWidget) refreshTimingWorkbench();
    });
}

void MainWindow::refreshTimingWorkbench() {
    if (!m_timingWidget) return;
    const QString design = activeDesignPldPath();
    CodeEditor *source = editorForPath(design);
    const QString device = !m_deviceOverride.isEmpty() ? m_deviceOverride
        : designDevice(design);
    m_timingWidget->setDeviceContext(device);
    TimingReport report;
    QString reportError;
    for (const auto &ext : {QStringLiteral("fit"), QStringLiteral("tal")}) {
        const QString path = design.isEmpty() ? QString() : findCompanionFile(design, ext);
        if (path.isEmpty() || !ProjectAccess::ensureFile(path, this, nullptr, false)) continue;
        report = TimingReport::load(path, &reportError);
        if (!report.recognized()) continue;
        if ((source && source->document()->isModified()) ||
            QFileInfo(path).lastModified() < QFileInfo(design).lastModified())
            report.notes.prepend(QStringLiteral("The design has changed since this report. Recompile to refresh timing."));
        break;
    }
    if (report.recognized()) m_timingWidget->setReport(report);
    else m_timingWidget->clear(reportError.isEmpty()
        ? QStringLiteral("No timing report is available. Compile with the fitter's timing report option enabled.")
        : reportError);

    const QString base = design.isEmpty() ? activeDesignSiPath() : design;
    QString wavePath = base.isEmpty() ? QString() : findCompanionFile(base, QStringLiteral("wo"));
    if (wavePath.isEmpty() && !base.isEmpty()) wavePath = findCompanionFile(base, QStringLiteral("si"));
    SimDocument loaded;
    QString error;
    if (!wavePath.isEmpty() && ProjectAccess::ensureFile(wavePath, this, nullptr, false) &&
        loaded.loadFile(wavePath, &error)) {
        m_waveformDocument = std::move(loaded);
        m_waveformStatus->setText(QFileInfo(wavePath).suffix().compare(QStringLiteral("wo"), Qt::CaseInsensitive) == 0
            ? QStringLiteral("Vector simulation · %1").arg(QFileInfo(wavePath).fileName())
            : QStringLiteral("Test vectors · %1").arg(QFileInfo(wavePath).fileName()));
    } else {
        m_waveformDocument = SimDocument();
        m_waveformStatus->setText(error.isEmpty()
            ? QStringLiteral("Run simulation or add test vectors to view waveforms.") : error);
    }
    m_waveformView->rebuildRows();
    if (m_waveformMode->currentIndex() == 1 && !m_recording.filePath.isEmpty())
        m_waveformStatus->setText(QFileInfo(m_recording.filePath).fileName());
}

bool MainWindow::openRecording(const QString &path, QString *error) {
    if (!ProjectAccess::ensureFile(path, this, error)) return false;
    if (!m_recording.loadFile(path, error)) return false;
    m_timedWaveformView->setDocument(&m_recording);
    m_waveformMode->setCurrentIndex(1);
    m_waveformStatus->setText(QFileInfo(path).fileName());
    m_bottomTabs->setCurrentWidget(m_waveformPage);
    m_bottomDock->show();
    m_outputAutoShown = false;
    return true;
}

void MainWindow::actionRunTimingSimulation() {
    if (!confirmCompileTarget()) return;
    QSettings settings;
    bool accepted = false;
    const double nanoseconds = QInputDialog::getDouble(this, QStringLiteral("Run Timing Simulation"),
        QStringLiteral("Time between stimulus vectors (ns).\nUse a multiple of 0.004 ns (4 ps)."),
        settings.value(QStringLiteral("timing/vectorPeriodNs"), 100.0).toDouble(),
        0.004, 1000000000.0, 3, &accepted);
    if (!accepted) return;
    const quint64 period = static_cast<quint64>(qRound64(nanoseconds * 1000.0));
    QString error;
    if (!startTimingSimulation(period, &error)) {
        if (!error.isEmpty()) QMessageBox::warning(this, QStringLiteral("Timing Simulation"), error);
        return;
    }
    settings.setValue(QStringLiteral("timing/vectorPeriodNs"), nanoseconds);
}

bool MainWindow::startTimingSimulation(quint64 vectorPeriodPs, QString *error,
                                       const QString &outputPath) {
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return false;
    };
    if (error) error->clear();
    if (vectorPeriodPs < 4 || vectorPeriodPs % 4)
        return fail(QStringLiteral("The vector period must be at least 4 ps and divisible by 4 ps."));
    if (m_process->state() != QProcess::NotRunning || m_timingRunner->isRunning())
        return fail(QStringLiteral("A compiler or simulator is already running."));
    QString sourcePath = activeDesignPldPath(), simulationPath;
    if (sourcePath.isEmpty() && !ensureActiveSourceSaved({QStringLiteral("pld")}, &sourcePath))
        return fail(QStringLiteral("Open and save a CUPL, Verilog or VHDL design before running timing simulation."));
    simulationPath = findCompanionFile(sourcePath, QStringLiteral("si"));
    if (simulationPath.isEmpty())
        return fail(QStringLiteral("A companion .SI file is needed to drive the timing simulation."));
    for (const QString &path : {sourcePath, simulationPath}) {
        if (CodeEditor *editor = editorForPath(path)) {
            if (editor->document()->isModified() && !saveTab(m_tabWidget->indexOf(editor), false))
                return fail(QStringLiteral("Save the design and test vectors before running timing simulation."));
        }
        if (!ProjectAccess::ensureFile(path, this, error)) return false;
    }

    TimingSimulationOptions options;
    options.sourcePath = sourcePath;
    options.simulationPath = simulationPath;
    options.projectDirectory = QFileInfo(sourcePath).absolutePath();
    options.compilerProgram = ToolPaths::findExecutable(QStringLiteral("cupl"));
    if (options.compilerProgram.isEmpty())
        return fail(QStringLiteral("Could not find the CUPL compiler."));
    CompilerOptions timingOptions = m_compilerOpts;
    timingOptions.jedec = true; // Fitting is needed even when normal builds omit JEDEC output.
    options.compilerArguments = timingOptions.buildFlagArgs(false);
    options.libraryPath = m_deviceLib.libraryPath().isEmpty()
        ? ToolPaths::activeDeviceLibrary() : m_deviceLib.libraryPath();
    if (!options.libraryPath.isEmpty()) {
        if (!ProjectAccess::ensureFile(options.libraryPath, this, error)) return false;
        options.compilerArguments << QStringLiteral("-u") << options.libraryPath;
    }
    if (VerilogProject::isSource(sourcePath)) {
        VerilogProject project;
        if (!prepareVerilogProject(sourcePath, &project)) return fail(QStringLiteral("Check the RTL project settings."));
        options.compilerArguments << project.arguments(sourcePath) << project.device;
    } else if (!m_deviceOverride.isEmpty()) options.compilerArguments << m_deviceOverride;
    const QDir application(QCoreApplication::applicationDirPath());
    QStringList cellLibraries = {
        application.filePath(QStringLiteral("../Resources/share/fusecraft/verilog/atf150x_cells.v")),
        application.filePath(QStringLiteral("../share/fusecraft/verilog/atf150x_cells.v")),
        QDir(QFileInfo(options.libraryPath).absolutePath()).filePath(QStringLiteral("verilog/atf150x_cells.v"))
    };
#ifndef FUSECRAFT_APP_STORE
    if (!SourceTree::root().isEmpty())
        cellLibraries << QDir(SourceTree::root()).filePath(QStringLiteral("src/fit150x/atf150x_cells.v"));
#endif
    for (const QString &path : cellLibraries) {
        if (QFileInfo(path).isFile()) {
            options.cellsPath = QFileInfo(path).canonicalFilePath();
            break;
        }
    }
    options.vectorPeriodPs = vectorPeriodPs;
    options.outputPath = outputPath;
    if (options.outputPath.isEmpty()) {
        const QDir directory(options.projectDirectory);
        const QString stem = QFileInfo(sourcePath).completeBaseName() + QStringLiteral("-timing");
        options.outputPath = directory.filePath(stem + QStringLiteral(".vcd"));
        int suffix = 2;
        while (QFileInfo::exists(options.outputPath))
            options.outputPath = directory.filePath(stem + QStringLiteral("-%1.vcd").arg(suffix++));
    } else if (QFileInfo::exists(options.outputPath)) {
        return fail(QStringLiteral("Choose a new VCD output path; this file already exists."));
    }
    if (!ProjectAccess::ensureFile(options.outputPath, this, error, true, true)) return false;
    if (!ProjectAccess::prepareChild(options.environment, error)) return false;

    m_buildLogEdit->clear();
    m_diagnostics.clear();
    m_diagTree->clear();
    m_errorExplainBrowser->clear();
    m_explainPane->hide();
    m_bottomTabs->setTabText(0, QStringLiteral("Diagnostics (0)"));
    applyDiagnosticsToEditors();
    m_bottomTabs->setCurrentWidget(m_buildLogEdit);
    m_bottomDock->show();
    m_outputAutoShown = false;
    m_jobWorkspaceGeneration = m_workspaceGeneration;
    m_workspaceEdited = false;
    m_timingCancelled = false;
    m_lastRunOk = false;
    m_lastExitCode = -1;
    if (!m_timingRunner->start(options, error)) {
        if (error && !error->isEmpty()) m_buildLogEdit->appendPlainText(*error);
        finishWorkspaceState(QStringLiteral("Cannot start timing simulation"), QStringLiteral("error"));
        return false;
    }
    m_runTimingAction->setEnabled(false);
    m_cancelTimingAction->setEnabled(true);
    m_stopToolAction->setEnabled(true);
    return true;
}

void MainWindow::stopTimingSimulation() {
    if (!m_timingRunner || !m_timingRunner->isRunning()) return;
    m_timingCancelled = true;
    m_timingRunner->cancel();
}
