// SPDX-License-Identifier: BSD-2-Clause
// File > New Project from JED/POF: a fuse map becomes an editable project
// (jedsim --project), validated in the background (recover_project.cpp),
// and its source opens as the project.

#include "mainwindow.h"
#include "../common/project_access.h"

#include "code_editor.h"
#include "tool_paths.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QStatusBar>

void MainWindow::actionNewProjectFromFuseMap() {
    QString start = m_projectPld.isEmpty() ? QString() : QFileInfo(m_projectPld).absolutePath();
    if (start.isEmpty())
        if (CodeEditor *ed = currentEditor(); ed && !ed->filePath().isEmpty())
            start = QFileInfo(ed->filePath()).absolutePath();
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("New Project from JED/POF"), start,
        QStringLiteral("Fuse Maps (*.jed *.JED *.jedec *.JEDEC *.pof *.POF);;All Files (*)"));
    if (path.isEmpty()) return;
    RecoverRequest request;
    request.fuseMap = path;
    runRecoverDialog(request);
}

void MainWindow::runRecoverDialog(const RecoverRequest &initial) {
    RecoverProjectDialog dialog(&m_deviceLib, initial, this);
    if (dialog.exec() != QDialog::Accepted) return;
    RecoverRequest request = dialog.request();
    if (!ProjectAccess::ensureFile(request.fuseMap, this)) return;
    if (!ProjectAccess::ensureDirectory(QFileInfo(request.folder).absolutePath(), this)) return;
    startRecoverProject(request);
}

RecoverReportDialog *MainWindow::startRecoverProject(const RecoverRequest &request) {
    RecoverRequest r = request;
    if (r.library.isEmpty())
        r.library = m_deviceLib.libraryPath().isEmpty() ? ToolPaths::activeDeviceLibrary() : m_deviceLib.libraryPath();
    auto *job = new RecoverJob(r);
    auto *dialog = new RecoverReportDialog(job, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(job, &RecoverJob::finished, this, [this, job] { finishRecoverProject(job); });
    connect(dialog, &RecoverReportDialog::retryRequested, this,
            [this](const RecoverRequest &again) { runRecoverDialog(again); }, Qt::QueuedConnection);
    dialog->show();
    job->start();
    return dialog;
}

void MainWindow::finishRecoverProject(RecoverJob *job) {
    const RecoverResult &r = job->result();
    switch (r.outcome) {
    case RecoverResult::Outcome::Project: {
        // A CUPL project opens as the project, so that Compile and Simulate
        // work on it; an ISE project's HDL opens for editing.
        const bool cupl = r.manifest.value(QStringLiteral("target")).toString() == QStringLiteral("cupl");
        const bool opened = cupl ? openProject(r.source) : openFile(r.source, true);
        if (opened && !r.vectors.isEmpty()) openFile(r.vectors, false);
        if (opened && cupl) openFile(r.source, true);
        statusBar()->showMessage(QStringLiteral("Recovered project %1%2")
                                     .arg(QDir::toNativeSeparators(QFileInfo(r.source).absolutePath()),
                                          r.validation.isEmpty() ? QString()
                                              : QStringLiteral(": ") + r.validation.section(QLatin1Char(':'), 0, 0)),
                                 8000);
        break;
    }
    case RecoverResult::Outcome::Hdl:
        openFile(r.source, true);
        statusBar()->showMessage(QStringLiteral("Exported %1").arg(QDir::toNativeSeparators(r.source)), 8000);
        break;
    default:
        break;
    }
}
