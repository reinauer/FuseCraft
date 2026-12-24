#include "command_line_tools.h"
#include "software_update.h"
#include "mainwindow.h"
#include "selftest.h"
#include "../waveform/WaveformWindow.h"
#include "../common/app_icon.h"
#include "../common/desktop_theme.h"
#include "../common/qt_macos_accessibility.h"
#include "../common/file_open.h"
#include "../common/project_access.h"
#include "../common/settings_migration.h"
#include <QScopeGuard>

#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#ifdef FUSECRAFT_APP_STORE
#include "../common/sandbox_test.h"
#endif

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    FileOpenHandler fileOpen(&app);
    installMacAccessibilityWorkaround();
    // The settings live under FuseCraft; LinCUPL's are taken over below.
    QApplication::setOrganizationName(QStringLiteral("FuseCraft"));
    QApplication::setApplicationName(QStringLiteral("FuseCraft"));
    QApplication::setApplicationVersion(QStringLiteral(FUSECRAFT_VERSION));
    fusecraftSetAppIcon(QStringLiteral("fusecraft"));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("FuseCraft - Design, compile and simulate programmable logic."));
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption selfTestOpt(
        QStringLiteral("self-test"),
        QStringLiteral("Run automated headless self-test suite and exit."));
    parser.addOption(selfTestOpt);

    QCommandLineOption quitAfterOpt(
        QStringLiteral("quit-after"),
        QStringLiteral("Automatically exit event loop after <ms> milliseconds (for headless testing)."),
        QStringLiteral("ms"));
    parser.addOption(quitAfterOpt);

    parser.addPositionalArgument(
        QStringLiteral("files"),
        QStringLiteral("Optional CUPL, GALasm, ABEL-HDL, PALASM, Verilog, VHDL, simulation, or output files to open at startup; .wo waveform files open in the waveform editor."),
        QStringLiteral("[files...]"));

#ifdef FUSECRAFT_APP_STORE
    QCommandLineOption workflowOpt(QStringLiteral("sandbox-workflow"),
        QStringLiteral("Test a complete project workflow in an authorized test folder."), QStringLiteral("folder"));
    QCommandLineOption restoreOpt(QStringLiteral("sandbox-restore"),
        QStringLiteral("Repeat the sandbox workflow using saved folder permission."), QStringLiteral("folder"));
    parser.addOption(workflowOpt);
    parser.addOption(restoreOpt);
    QCommandLineOption fileWorkflowOpt(QStringLiteral("sandbox-file-workflow"),
        QStringLiteral("Test exact-file access using a macOS file-open event."));
    QCommandLineOption fileRestoreOpt(QStringLiteral("sandbox-file-restore"),
        QStringLiteral("Repeat the exact-file test using its saved bookmark."), QStringLiteral("file"));
    parser.addOption(fileWorkflowOpt);
    parser.addOption(fileRestoreOpt);
#endif
    parser.process(app);
    // The self-test never reads or writes the user's settings: from here on
    // every QSettings of the default format (also the appearance's) is an
    // INI file in a temporary directory.  The self-test isolates them again.
    QTemporaryDir selfTestSettings;
    if (parser.isSet(selfTestOpt)) {
        if (!selfTestSettings.isValid()) return 1;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, selfTestSettings.path());
    }
    bool sandboxTest = false;
#ifdef FUSECRAFT_APP_STORE
    sandboxTest = parser.isSet(workflowOpt) || parser.isSet(restoreOpt) ||
                  parser.isSet(fileWorkflowOpt) || parser.isSet(fileRestoreOpt);
#endif
    // FuseCraft was LinCUPL up to 2.1: take over its settings once, before
    // anything reads them.  Not for the tests, which have settings of their own.
    if (!parser.isSet(selfTestOpt) && !sandboxTest)
        SettingsMigration::importLinCuplSettings();
#ifdef FUSECRAFT_APP_STORE
    if (parser.isSet(workflowOpt) || parser.isSet(restoreOpt))
        QApplication::setApplicationName(QStringLiteral("FuseCraft Sandbox Test"));
    if (parser.isSet(fileWorkflowOpt) || parser.isSet(fileRestoreOpt))
        QApplication::setApplicationName(QStringLiteral("FuseCraft File Scope Test"));
#endif
    DesktopTheme::install(app);
    ProjectAccess::initialize();
    const auto projectScopes = qScopeGuard([] { ProjectAccess::shutdown(); });
#ifdef FUSECRAFT_APP_STORE
    if (parser.isSet(fileWorkflowOpt) || parser.isSet(fileRestoreOpt)) {
        app.setQuitOnLastWindowClosed(false);
        startSandboxTestWatchdog();
        bool running = false;
        QTimer::singleShot(0, &app, [&] {
            if (parser.isSet(fileRestoreOpt)) {
                app.exit(SelfTest::runSandboxFileWorkflow(parser.value(fileRestoreOpt)));
            } else {
                fileOpen.setHandler([&](const QString &file) {
                    if (running) return;
                    running = true;
                    app.exit(SelfTest::runSandboxFileWorkflow(file));
                });
            }
        });
        return app.exec();
    }
    if (parser.isSet(workflowOpt) || parser.isSet(restoreOpt)) {
        app.setQuitOnLastWindowClosed(false);
        startSandboxTestWatchdog();
        QTimer::singleShot(0, &app, [&] {
            const int result = SelfTest::runSandboxWorkflow(
                parser.value(parser.isSet(restoreOpt) ? restoreOpt : workflowOpt), parser.isSet(restoreOpt));
            app.exit(result);
        });
        return app.exec();
    }
#endif

    if (parser.isSet(selfTestOpt)) {
        return SelfTest::run();
    }

    // The waveform editor was the separate program linsim before; its
    // settings are taken over once.
    WaveformWindow::importLinSimSettings();

    MainWindow window;
    window.show();
    // Cocoa must finish launching before a file-open request can show a
    // permission panel. Finder events stay queued until this callback.
    QTimer::singleShot(0, &app, [&] {
        window.restoreLastProject();
        for (const QString &path : parser.positionalArguments()) window.openFile(path, true);
        fileOpen.setHandler([&window](const QString &path) {
            window.openFile(path, true);
            window.showNormal();
            window.raise();
            window.activateWindow();
        });
        // Offer the Terminal commands of the direct-download Mac app; not
        // during timed headless runs.
        if (!parser.isSet(quitAfterOpt)) {
            CommandLineTools::offerAtStartup(&window);
            // Sparkle checks for a new release on its own schedule, after
            // asking once whether to check automatically.
            SoftwareUpdate::start();
        }
    });

    if (parser.isSet(quitAfterOpt)) {
        const int ms = qMax(10, parser.value(quitAfterOpt).toInt());
        QTimer::singleShot(ms, &app, &QCoreApplication::quit);
    }

    return app.exec();
}
