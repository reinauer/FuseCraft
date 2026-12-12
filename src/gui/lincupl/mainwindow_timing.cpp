// SPDX-License-Identifier: BSD-2-Clause
#include "mainwindow.h"
#include "code_editor.h"
#include "pin_diagram.h"
#include "../common/timing_widget.h"
#include "../common/project_access.h"
#include "../linsim/WaveformView.h"
#include "../linsim/TimedWaveformView.h"

#include <QComboBox>
#include <QDateTime>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTabWidget>
#include <QStackedWidget>
#include <QToolBar>
#include <QVBoxLayout>

void MainWindow::buildTimingWorkbench() {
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
        const auto path = QFileDialog::getOpenFileName(this, QStringLiteral("Open VCD recording"),
            QFileInfo(activeDesignPldPath()).absolutePath(), QStringLiteral("VCD recordings (*.vcd *.VCD)"));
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
    toolbar->addAction(QStringLiteral("Edit vectors in LinSIM"), this, &MainWindow::actionLaunchLinSim);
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
        : source ? extractPldDeviceMnemonic(source->toPlainText()) : QString();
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
