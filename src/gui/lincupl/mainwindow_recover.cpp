// SPDX-License-Identifier: BSD-2-Clause
// File > New Project from JED/POF: a fuse map becomes an editable project
// (jedsim --project), validated in the background (recover_project.cpp),
// and its source opens as the project. File > Export Fuse Map As writes
// the logic of a map as source in one format (export_fuse_map.cpp).

#include "mainwindow.h"
#include "../common/project_access.h"

#include "code_editor.h"
#include "tool_paths.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenu>
#include <QStatusBar>
#include <QTreeWidget>

namespace {
bool isFuseMap(const QString &path) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == QStringLiteral("jed") || suffix == QStringLiteral("jedec") || suffix == QStringLiteral("pof");
}
} // namespace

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

QString MainWindow::currentFuseMap() const {
    // A map selected in the project files, the map in the editor, then the
    // map the project's build wrote.
    if (m_companionTree->hasFocus() && m_companionTree->currentItem()) {
        const QString selected = m_companionTree->currentItem()->data(0, Qt::UserRole).toString();
        if (isFuseMap(selected)) return selected;
    }
    if (CodeEditor *ed = currentEditor(); ed && isFuseMap(ed->filePath())) return ed->filePath();
    const QString design = activeDesignPldPath();
    if (design.isEmpty()) return QString();
    for (const char *ext : {"jed", "pof"}) {
        const QString found = findCompanionFile(design, QString::fromLatin1(ext));
        if (!found.isEmpty()) return found;
    }
    return QString();
}

void MainWindow::actionExportFuseMap() { startExportFuseMap(currentFuseMap()); }

ExportFuseMapDialog *MainWindow::startExportFuseMap(const QString &fuseMap) {
    auto *dialog = new ExportFuseMapDialog(&m_deviceLib, fuseMap, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    // An editor with unsaved changes to the file keeps them.
    dialog->setOutputCheck([this](const QString &path) {
        const CodeEditor *ed = editorForPath(QFileInfo(path).absoluteFilePath());
        if (!ed && QFileInfo(path).exists()) ed = editorForPath(QFileInfo(path).canonicalFilePath());
        if (ed && ed->document()->isModified())
            return QStringLiteral("%1 is open with unsaved changes. Save or close it first, or choose another file.")
                .arg(QDir::toNativeSeparators(path));
        return QString();
    });
    connect(dialog, &ExportFuseMapDialog::openRequested, this, [this](const QString &path) { openFile(path, true); });
    connect(dialog, &ExportFuseMapDialog::exportFinished, this, [this](const QString &path) {
        if (path.isEmpty()) return;
        // A file the editor shows is read again.
        if (editorForPath(QFileInfo(path).canonicalFilePath())) openFile(path, false);
        statusBar()->showMessage(QStringLiteral("Exported %1").arg(QDir::toNativeSeparators(path)), 8000);
    });
    dialog->show();
    return dialog;
}

void MainWindow::projectFilesMenu(const QPoint &pos) {
    QTreeWidgetItem *item = m_companionTree->itemAt(pos);
    if (!item) item = m_companionTree->currentItem();
    const QString path = item ? item->data(0, Qt::UserRole).toString() : QString();
    if (path.isEmpty()) return;
    QMenu menu(this);
    menu.addAction(QStringLiteral("&Open"), this, [this, path] {
        if (path.endsWith(QStringLiteral(".wo"), Qt::CaseInsensitive)) actionLaunchLinSim();
        else openFile(path, true);
    });
    if (isFuseMap(path)) {
        menu.addAction(QStringLiteral("&Export As..."), this, [this, path] { startExportFuseMap(path); });
        menu.addAction(QStringLiteral("New &Project from This Map..."), this, [this, path] {
            RecoverRequest request;
            request.fuseMap = path;
            runRecoverDialog(request);
        });
    }
    // From the keyboard (the menu key, Shift+F10) the menu opens at the item.
    const QPoint at = m_companionTree->itemAt(pos) ? pos : m_companionTree->visualItemRect(item).center();
    menu.exec(m_companionTree->viewport()->mapToGlobal(at));
}
