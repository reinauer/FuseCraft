#include "MainWindow.h"
#include "SelfTest.h"
#include "../common/app_icon.h"
#include "../common/desktop_theme.h"
#include "../common/qt_macos_accessibility.h"
#include "../common/file_open.h"
#include "../common/project_access.h"
#include <QScopeGuard>

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QStatusBar>
#include <QTimer>
#ifdef LINCUPL_APP_STORE
#include "../common/sandbox_test.h"
#endif

#include <cstdio>
#include <QFileInfo>
#include <QFile>
#include <QDir>

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    FileOpenHandler fileOpen(&app);
    installMacAccessibilityWorkaround();
    QApplication::setApplicationName(QStringLiteral("linsim"));
    QApplication::setApplicationDisplayName(QStringLiteral("LinSim"));
    QApplication::setOrganizationName(QStringLiteral("LinCUPL"));
    QApplication::setApplicationVersion(QStringLiteral(LINCUPL_VERSION));
    lincuplSetAppIcon(QStringLiteral("linsim"));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("LinSim — CUPL simulation, test vectors and timed waveforms (.SI / .WO / .VCD)"));
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption selfTestOpt(
        QStringLiteral("self-test"),
        QStringLiteral("Run headless parser, CSIM simulation, round-trip, and offscreen rendering self-tests."));
    parser.addOption(selfTestOpt);

    QCommandLineOption quitAfterOpt(
        QStringLiteral("quit-after"),
        QStringLiteral("Automatically close window after <ms> milliseconds (for automated smoke tests)."),
        QStringLiteral("ms"));
    parser.addOption(quitAfterOpt);

    parser.addPositionalArgument(
        QStringLiteral("file"),
        QStringLiteral("Optional simulation input (.si), waveform output (.wo) or timed recording (.vcd) to open."),
        QStringLiteral("[file.si|file.wo|file.vcd]"));

#ifdef LINCUPL_APP_STORE
    QCommandLineOption workflowOpt(QStringLiteral("sandbox-workflow"),
        QStringLiteral("Test a sandboxed simulation and waveform export."), QStringLiteral("file"));
    parser.addOption(workflowOpt);
    QCommandLineOption fileWorkflowOpt(QStringLiteral("sandbox-file-workflow"),
        QStringLiteral("Test reading and saving one authorized file without sibling access."), QStringLiteral("file"));
    QCommandLineOption fileRestoreOpt(QStringLiteral("sandbox-file-restore"),
        QStringLiteral("Repeat the exact-file test using its saved bookmark."), QStringLiteral("file"));
    parser.addOption(fileWorkflowOpt);
    parser.addOption(fileRestoreOpt);
#endif
    parser.process(app);
#ifdef LINCUPL_APP_STORE
    if (parser.isSet(fileWorkflowOpt) || parser.isSet(fileRestoreOpt))
        QApplication::setApplicationName(QStringLiteral("LinSIM File Scope Test"));
#endif
    DesktopTheme::install(app);
    ProjectAccess::initialize();
    const auto projectScopes = qScopeGuard([] { ProjectAccess::shutdown(); });
#ifdef LINCUPL_APP_STORE
    if (parser.isSet(workflowOpt) || parser.isSet(fileWorkflowOpt) || parser.isSet(fileRestoreOpt)) {
        app.setQuitOnLastWindowClosed(false);
        startSandboxTestWatchdog();
        QTimer::singleShot(0, &app, [&] {
            int result = 1;
            const bool fileOnly = parser.isSet(fileWorkflowOpt) || parser.isSet(fileRestoreOpt);
            const QString file = parser.value(fileOnly
                ? (parser.isSet(fileRestoreOpt) ? fileRestoreOpt : fileWorkflowOpt) : workflowOpt);
            QString error;
            if (ProjectAccess::enabled() && ProjectAccess::ensureFile(file, nullptr, &error, false, true)) {
                MainWindow window;
                QString log;
                bool ok;
                if (fileOnly) {
                    const QString folder = QFileInfo(file).absolutePath();
                    QFile neighbor(QDir(folder).filePath(QStringLiteral("permission-probe")));
                    if (ProjectAccess::ensureDirectory(folder, nullptr, nullptr, false)) {
                        ok = false;
                        error = QStringLiteral("The exact-file grant also authorizes its containing folder.");
                    } else if (neighbor.open(QIODevice::ReadOnly)) {
                        ok = false;
                        error = QStringLiteral("A neighboring file is readable before saving the selected file.");
                    } else if (!window.openDocument(file, &error) || !window.saveDocument(&error)) {
                        ok = false;
                    } else if (neighbor.open(QIODevice::ReadOnly)) {
                        ok = false;
                        error = QStringLiteral("A neighboring file became readable after saving the selected file.");
                    } else {
                        ok = true;
                    }
                    if (ok) log = QStringLiteral("File opened and saved atomically; neighboring files remain inaccessible.");
                } else {
                    const QString image = QFileInfo(file).dir().filePath(QStringLiteral("workflow.png"));
                    ok = window.openDocument(file, &error) && window.runSimulation(true, false, &log) &&
                         window.waveformEditor()->exportPng(image, &error);
                }
                std::fprintf(ok ? stdout : stderr, "%s\n%s\n", log.toUtf8().constData(), error.toUtf8().constData());
                result = ok ? 0 : 1;
            } else {
                if (error.isEmpty()) error = QStringLiteral("The file test requires a signed sandbox executable.");
                std::fprintf(stderr, "%s\n", error.toUtf8().constData());
            }
            app.exit(result);
        });
        return app.exec();
    }
#endif

    if (parser.isSet(selfTestOpt)) {
        return runLinSimSelfTest();
    }

    // Each file opens in a window of its own; the program ends when the last
    // window is closed.
    MainWindow *win = MainWindow::newWindow();
    QTimer::singleShot(0, &app, [&] {
        for (const QString &path : parser.positionalArguments()) {
            QString error;
            if (!MainWindow::openInWindow(path, win, &error)) {
                std::fprintf(stderr, "linsim: warning: %s\n", error.toUtf8().constData());
                win->statusBar()->showMessage(error, 8000);
            }
        }
        fileOpen.setHandler([](const QString &path) {
            QString error;
            if (!MainWindow::openInWindow(path, nullptr, &error))
                std::fprintf(stderr, "linsim: warning: %s\n", error.toUtf8().constData());
        });
    });

    if (parser.isSet(quitAfterOpt)) {
        bool ok = false;
        const int ms = parser.value(quitAfterOpt).toInt(&ok);
        if (ok && ms >= 0) {
            QTimer::singleShot(ms, &app, &QCoreApplication::quit);
        }
    }

    return app.exec();
}
