#pragma once

#include "compiler_options.h"
#include "verilog_project.h"
#include "device_library.h"
#include "dialogs.h"
#include "error_catalog.h"
#include "export_fuse_map.h"
#include "font_settings.h"
#include "recover_project.h"
#include "user_tools.h"
#include "../waveform/SimDocument.h"
#include "../common/vcd_document.h"

#include <QElapsedTimer>
#include <QList>
#include <QMainWindow>
#include <QProcess>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <functional>

class CodeEditor;
class PinDiagram;
class TimingWidget;
class WaveformEditorWidget;
class TimedWaveformView;
class QComboBox;
class FindReplaceDialog;
class QAction;
class QDockWidget;
class QLabel;
class QMenu;
class QPlainTextEdit;
class QTabWidget;
class QStackedWidget;
class QToolButton;
class QTimer;
class QToolBar;
class QTextBrowser;
class QTreeWidget;
class QTreeWidgetItem;
class TimingSimulationRunner;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    // Output files the editor opens read-only (a .pds only beside a .pld).
    static bool isCompanionOutputExtension(const QString &filePath);
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // Programmatic API (used by CLI startup & --self-test)
    bool openFile(const QString &filePath, bool activateTab = true);
    void createNewTabWithContent(const QString &titleHint,
                                 const QString &content,
                                 const QString &savePath = QString());
    // Writes the design of File > New Project in its language to path and
    // opens it as the project. Verilog and VHDL designs also get their pin
    // constraints and project settings; existing files are not replaced.
    bool createNewProject(const NewDesignSpec &spec, const QString &path, QString *error = nullptr);
    // File > New Project from JED/POF (mainwindow_recover.cpp): runs
    // jedsim --project (and the validation) in the background with a report
    // window, which it returns; the project's source opens when it is done.
    RecoverReportDialog *startRecoverProject(const RecoverRequest &request);
    // File > Export Fuse Map As (mainwindow_recover.cpp): the dialog that
    // writes the map as source with jedsim, which it returns; the file opens
    // in the editor when the dialog's option says so.
    ExportFuseMapDialog *startExportFuseMap(const QString &fuseMap);
    // The fuse map Export Fuse Map As starts with: the open .jed or .pof,
    // else the one the project's build wrote.
    QString currentFuseMap() const;
    bool saveTab(int tabIndex, bool saveAs = false);
    bool saveCurrentTab();

    void startCompile(bool deviceIndependent = false);
    void startSimulate(bool deviceIndependent = false);
    bool startTimingSimulation(quint64 vectorPeriodPs, QString *error = nullptr,
                               const QString &outputPath = QString());
    void stopTimingSimulation();
    void startBackpin(const BackpinRequest &req);
    bool waitForActiveProcess(int timeoutMs = 15000);

    int lastProcessExitCode() const { return m_lastExitCode; }
    bool lastRunSucceeded() const { return m_lastRunOk; }
    QString buildLogText() const;

    const DeviceLibrary &deviceLibrary() const { return m_deviceLib; }
    DeviceLibrary &deviceLibrary() { return m_deviceLib; }
    const ErrorCatalog &errorCatalog() const { return m_errorCatalog; }
    const QList<DiagnosticItem> &currentDiagnostics() const { return m_diagnostics; }

    CodeEditor *currentEditor() const;
    CodeEditor *editorAt(int index) const;
    CodeEditor *editorForPath(const QString &filePath) const;
    int tabCount() const;
    void refreshCompanionTabs(const QString &designSourcePath, bool autoOpenGenerated = true);
    void refreshTimingWorkbench();
    bool openRecording(const QString &path, QString *error = nullptr);
    // Shows path (.si, .wo or .vcd) in a window of the waveform editor: the
    // window that already shows it, reloaded from the file unless it has
    // unsaved changes, or a new one.  An empty path shows the waveforms of
    // the current design, or an empty window when it has none.
    bool openWaveforms(const QString &path = QString(), QString *error = nullptr);
    // The file Run > Waveform Editor opens: the current design's .wo, else
    // its .si; empty when it has neither.
    QString designWaveformFile() const;
    void activateDiagnostic(int index);
    bool updateActivePldDevice(const QString &mnemonic);

    CompilerOptions &compilerOptions() { return m_compilerOpts; }
    SimulatorOptions &simulatorOptions() { return m_simulatorOpts; }

    // Fonts (Options > Font..., mainwindow_fonts.cpp)
    const FontSettings &fontSettings() const { return m_fonts; }
    void applyFontSettings(const FontSettings &fonts);

    // Projects (File > New/Open/Close Project, mainwindow_project.cpp).  A
    // project is a primary design source: Compile and Simulate
    // work on it whichever tab is active, and the sidebar lists its files.
    bool openProject(const QString &pldPath);
    bool closeProject();
    QString projectPath() const { return m_projectPld; }
    void restoreLastProject();
    static QStringList recentProjects();

    // What to do when Compile is started on a .PLD tab that is not the
    // project's design: compile that design and make it the project,
    // compile the project, or nothing.  The default asks the user.
    enum class ProjectSwitch { CompileActiveAsProject, CompileProject, Cancel };
    using ProjectSwitchPrompt = std::function<ProjectSwitch(const QString &activePld)>;
    void setProjectSwitchPrompt(ProjectSwitchPrompt prompt) { m_projectSwitchPrompt = std::move(prompt); }

    // User tools (Tools menu, mainwindow_tools.cpp)
    const QList<UserTool> &userTools() const { return m_userTools; }
    void setUserTools(const QList<UserTool> &tools);
    void runUserTool(int index);
    void stopRunningTool();
    ToolContext userToolContext() const;

    // Utilities > Float All Pins and Nodes, Assign Pins and Pinnodes,
    // Assign Pins Only: backpin -f, backpin, backpin -p on the project's
    // design (mainwindow_pins.cpp).
    enum class PinPlacement { FloatAll, AssignPinsAndNodes, AssignPinsOnly };
    struct PinPlacementPlan {
        QString error;          // why it cannot run; empty if it can
        BackpinRequest request;
        QString placementFile;  // fitter output the pins come from (assign only)
        QString generatedPlc;   // .plc to write from the fitter's .pin report
        bool stale = false;     // placementFile is older than the design
    };
    PinPlacementPlan planPinPlacement(PinPlacement mode) const;
    void startPinPlacement(PinPlacement mode);
    // True if `after` differs from `before` only in the pin and node numbers
    // of PIN, PINNODE and NODE statements and in white space: all that
    // backpin may change.  backpin stops at statements it cannot rewrite and
    // leaves the rest of the design out of the file it writes.
    static bool backpinKeptDesign(const QString &before, const QString &after);

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    // File menu
    void actionNewProject();
    void actionNewProjectFromFuseMap();
    void actionExportFuseMap();
    void projectFilesMenu(const QPoint &pos);
    void actionVerilogSettings();
    void actionOpenProject();
    void actionCloseProject();
    void actionNewEmptyPld();
    void actionNewSimulationWizard();
    void actionOpenFile();
    void actionReloadFromDisk();
    void actionSave();
    void actionSaveAs();
    void actionSaveAll();
    void actionPrint();
    void actionCloseCurrentTab();
    void closeTabAt(int index);

    // Edit menu
    void actionFind();
    void actionReplace();
    void actionGotoLine();
    void actionInsertConstruct();
    void actionTableEditor();
    void runMacroDialog(int mode);

    // Options menu
    void actionSelectDevice();
    void actionCompilerOptions();
    void actionSimulatorOptions();
    void actionEnvironmentPaths();
    void actionFont();

    // Run & Utilities menus
    void actionCompileDependent();
    void actionCompileIndependent();
    void actionSimulateDependent();
    void actionSimulateIndependent();
    void actionCompileAndSimulate();
    void actionRunTimingSimulation();
    void actionShowWaveforms();
    void actionRunBackpin();
    void actionInspectLibraryToc();

    // Tools menu
    void actionAddTool();
    void actionEditTools();

    // Help menu
    void actionErrorMessagesCatalog();
    void actionAbout();

    // Internal UI updates
    void onCurrentTabChanged(int index);
    void onDiagnosticItemClicked(QTreeWidgetItem *item, int column);
    void onDiagnosticItemDoubleClicked(QTreeWidgetItem *item, int column);
    void onCompanionItemDoubleClicked(QTreeWidgetItem *item, int column);
    void onProcessReadyRead();
    void onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void onProcessError(QProcess::ProcessError error);
    void rebuildWindowMenu();

private:
    enum class JobKind {
        None,
        Compile,
        CompileThenSimulate,
        Simulate,
        Backpin,
        CbldToc,
        UserTool
    };

    void setupDataFiles();
    // Lets the waveform windows open a design here and show the About box.
    void installWaveformHooks();
    void showAboutDialog(QWidget *parent);
    void buildUi();
    void buildTimingWorkbench();
    void buildMenusAndToolbars();
    void updateWindowTitleAndStatus();
    void updateTabTitle(int index);
    bool maybeSaveAllBeforeClose();
    bool ensureActiveSourceSaved(const QStringList &allowedExts, QString *resolvedPathOut);
    QString activeDesignPldPath() const;
    // The folder a file dialog for a new file starts in: the project's,
    // else the current file's, else ProjectAccess::startFolder().  Never
    // the process's current directory or the examples shipped in the app.
    QString documentFolder() const;
    QString activeDesignSiPath() const;
    QString extractPldDeviceMnemonic(const QString &text) const;
    QString extractPldHeaderName(const QString &text) const;
    QString findCompanionFile(const QString &baseSourcePath, const QString &extWithoutDot) const;
    void updateCompanionSidebar();
    void updateDeviceInspector(const QString &mnemonic, CodeEditor *source);
    bool configureVerilogProject(const QString &source);
    bool prepareVerilogProject(const QString &source, VerilogProject *project);
    bool updateVerilogInspector(const QString &source, const QString &mnemonic);
    QString designDevice(const QString &source) const;
    void configureToolProcess();
    void killToolProcess();
    void setWorkspaceState(const QString &text, const QString &state);
    void finishWorkspaceState(const QString &text, const QString &state);
    void invalidateWorkspaceResult(bool edited);
    void sourceEdited(CodeEditor *editor);
    void refreshWelcomeRecentProjects();
    void addRecentFile(const QString &path);
    void rebuildRecentFilesMenu();
    void addRecentProject(const QString &path);
    void runRecoverDialog(const RecoverRequest &initial);
    void finishRecoverProject(RecoverJob *job);
    bool confirmCompileTarget();
    void rememberProjectDeviceOverride();
    QString projectName() const;
    void buildToolsMenu();
    void rebuildUserToolActions();
    void finishUserTool(int exitCode, QProcess::ExitStatus exitStatus);
    void finishBackpin();
    void reloadEditorKeepingUndo(const QString &path);
    void applyDiagnosticsToEditors();
    void showErrorExplanation(const DiagnosticItem &diag);
    void runToolCommand(JobKind kind,
                        const QString &program,
                        const QStringList &args,
                        const QString &workingDir,
                        const QString &primarySourcePath);


    DeviceLibrary m_deviceLib;
    ErrorCatalog m_errorCatalog;
    CompilerOptions m_compilerOpts;
    SimulatorOptions m_simulatorOpts;
    FontSettings m_fonts;
    QString m_deviceOverride;
    QString m_projectPld;
    ProjectSwitchPrompt m_projectSwitchPrompt;

    QTabWidget *m_tabWidget = nullptr;
    QStackedWidget *m_workspaceStack = nullptr;
    QWidget *m_welcome = nullptr;
    QWidget *m_welcomeRecent = nullptr;
    QStringList m_welcomeRecentPaths;
    QStringList m_workspaceContext;
    quint64 m_workspaceGeneration = 0;
    quint64 m_jobWorkspaceGeneration = 0;
    bool m_workspaceEdited = false;
    QLabel *m_workspaceTitle = nullptr;
    QLabel *m_workspaceSubtitle = nullptr;
    QLabel *m_workspaceState = nullptr;
    QToolButton *m_deviceButton = nullptr;
    QDockWidget *m_deviceDock = nullptr;
    QLabel *m_deviceSummary = nullptr;
    PinDiagram *m_pinDiagram = nullptr;
    QTextBrowser *m_pinBrowser = nullptr;
    QTimer *m_contextTimer = nullptr;
    QPointer<CodeEditor> m_inspectorEditor;
    int m_inspectorRevision = -1;
    QString m_sourceDeviceMnemonic;
    QString m_inspectorLibrary;
    QString m_inspectorPath;
    QString m_inspectorMnemonic;
    QWidget *m_explainPane = nullptr;
    bool m_outputAutoShown = false;
    QDockWidget *m_companionDock = nullptr;
    QTreeWidget *m_companionTree = nullptr;
    QDockWidget *m_bottomDock = nullptr;
    QTabWidget *m_bottomTabs = nullptr;
    QTreeWidget *m_diagTree = nullptr;
    QTextBrowser *m_errorExplainBrowser = nullptr;
    QPlainTextEdit *m_buildLogEdit = nullptr;
    TimingWidget *m_timingWidget = nullptr;
    WaveformEditorWidget *m_waveformView = nullptr;
    QWidget *m_waveformPage = nullptr;
    QLabel *m_waveformStatus = nullptr;
    SimDocument m_waveformDocument;
    VcdDocument m_recording;
    TimedWaveformView *m_timedWaveformView = nullptr;
    QStackedWidget *m_waveformStack = nullptr;
    QComboBox *m_waveformMode = nullptr;
    TimingSimulationRunner *m_timingRunner = nullptr;
    QAction *m_runTimingAction = nullptr;
    QAction *m_cancelTimingAction = nullptr;
    bool m_timingCancelled = false;

    QMenu *m_recentMenu = nullptr;
    QMenu *m_windowMenu = nullptr;
    QLabel *m_statusProjectLabel = nullptr;
    QAction *m_closeProjectAction = nullptr;
    QMenu *m_toolsMenu = nullptr;
    QToolBar *m_userToolBar = nullptr;
    QAction *m_stopToolAction = nullptr;
    QList<UserTool> m_userTools;
    bool m_stopRequested = false;
    QString m_generatedPlcPath;
    QByteArray m_backpinSourceBefore;   // the design as it was when backpin started
    bool m_backpinHaveSource = false;
    QLabel *m_statusDeviceLabel = nullptr;
    QLabel *m_statusCursorLabel = nullptr;
    QLabel *m_statusLibLabel = nullptr;
    FindReplaceDialog *m_findDialog = nullptr;

    QProcess *m_process = nullptr;
    JobKind m_activeJob = JobKind::None;
    bool m_activeJobDeviceIndependent = false;
    QString m_activeJobSourcePath;
    QString m_accumulatedOutput;
    QElapsedTimer m_jobTimer;
    int m_lastExitCode = 0;
    bool m_lastRunOk = true;
    QList<DiagnosticItem> m_diagnostics;
};
