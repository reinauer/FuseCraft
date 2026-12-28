#include "mainwindow.h"
#include "../common/timing_runner.h"
#include "command_line_tools.h"
#include "software_update.h"
#include "../common/project_access.h"

#include "../common/action_icons.h"
#include "../common/about_dialog.h"
#include "../common/help_window.h"
#include "../common/desktop_theme.h"
#include "code_editor.h"
#include "pin_diagram.h"
#include "dialogs.h"
#include "tool_paths.h"
#include "../waveform/WaveformWindow.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDateTime>
#include <QDir>
#include <QDockWidget>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalBlocker>
#include <QScrollArea>
#include <QSplitter>
#include <QStatusBar>
#include <QStackedWidget>
#include <QStyle>
#include <QTabWidget>
#include <QTabBar>
#include <QTextBrowser>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#ifdef FUSECRAFT_HAS_PRINTSUPPORT
#include <QPrintDialog>
#include <QPrinter>
#endif

#ifdef FUSECRAFT_HAS_ABSDUMP
#include <cstdlib>
#include "absdump.h"
#endif

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("FuseCraft"));
    resize(1280, 840);

    m_compilerOpts.loadFromSettings();
    m_simulatorOpts.loadFromSettings();
    setupDataFiles();
    buildUi();
    buildMenusAndToolbars();
    m_fonts.loadFromSettings();
    applyFontSettings(m_fonts);
    installWaveformHooks();

    m_process = new QProcess(this);
    m_process->setProcessChannelMode(QProcess::MergedChannels);
    configureToolProcess();
    connect(m_process, &QProcess::readyReadStandardOutput, this, &MainWindow::onProcessReadyRead);
    connect(m_process, &QProcess::finished, this, &MainWindow::onProcessFinished);
    connect(m_process, &QProcess::errorOccurred, this, &MainWindow::onProcessError);
    connect(m_process, &QProcess::stateChanged, this, [this](QProcess::ProcessState state) {
        m_stopToolAction->setEnabled(state != QProcess::NotRunning || m_timingRunner->isRunning());
        m_runTimingAction->setEnabled(state == QProcess::NotRunning && !m_timingRunner->isRunning());
    });
    connect(m_stopToolAction, &QAction::triggered, this, &MainWindow::stopTimingSimulation);

    m_findDialog = new FindReplaceDialog([this]() { return currentEditor(); }, this);

    QSettings settings;
    restoreGeometry(settings.value(QStringLiteral("ui/geometry")).toByteArray());
    restoreState(settings.value(QStringLiteral("ui/workspaceState")).toByteArray());

    updateWindowTitleAndStatus();

    // A chosen device library that is gone (a removed file, an unmounted
    // disk): FuseCraft uses the default library, and says so.
    const QString missingLibrary = ToolPaths::missingDeviceLibrary();
    if (!missingLibrary.isEmpty()) {
        QTimer::singleShot(0, this, [this, missingLibrary]() {
            auto *box = new QMessageBox(QMessageBox::Warning, QStringLiteral("Device Library Missing"),
                QStringLiteral("The device library chosen in Options > Environment & Tool Paths "
                               "does not exist:\n\n%1\n\nFuseCraft uses %2 instead. Choose the "
                               "library again, or clear the field to use the default library.")
                    .arg(QDir::toNativeSeparators(missingLibrary),
                         m_deviceLib.libraryPath().isEmpty()
                             ? QStringLiteral("no library")
                             : QDir::toNativeSeparators(m_deviceLib.libraryPath())),
                QMessageBox::Ok, this);
            box->setObjectName(QStringLiteral("missingLibraryMessage"));
            box->setAttribute(Qt::WA_DeleteOnClose);
            box->open();
        });
    }
}

namespace {
// The main windows the waveform windows come back to: the latest one.
QList<MainWindow *> &waveformHosts() {
    static QList<MainWindow *> hosts;
    return hosts;
}
} // namespace

void MainWindow::installWaveformHooks() {
    waveformHosts().append(this);
    WaveformWindow::Hooks hooks;
    hooks.openInEditor = [](const QString &design) {
        if (waveformHosts().isEmpty()) return;
        MainWindow *host = waveformHosts().last();
        if (!design.isEmpty()) host->openFile(design, true);
        if (host->isMinimized()) host->showNormal();
        host->show();
        host->raise();
        host->activateWindow();
    };
    hooks.showAbout = [](QWidget *parent) {
        if (!waveformHosts().isEmpty()) waveformHosts().last()->showAboutDialog(parent);
    };
    WaveformWindow::setHooks(hooks);
}

MainWindow::~MainWindow() {
    waveformHosts().removeAll(this);
    if (waveformHosts().isEmpty()) WaveformWindow::setHooks({});
    if (m_timingRunner) {
        disconnect(m_timingRunner, nullptr, this, nullptr);
        m_timingRunner->cancel();
    }
    if (m_process && m_process->state() != QProcess::NotRunning) {
        killToolProcess();
        m_process->waitForFinished(1000);
    }
}

void MainWindow::setupDataFiles() {
    const QString dlPath = ToolPaths::activeDeviceLibrary();
    if (!dlPath.isEmpty()) {
        m_deviceLib.loadLibrary(dlPath);
    }
    const QString catPath = ToolPaths::findDeviceCategories();
    if (!catPath.isEmpty()) {
        m_deviceLib.loadCategories(catPath);
    }
    m_errorCatalog.loadBuiltinCatalog();
}

void MainWindow::buildUi() {
    m_contextTimer = new QTimer(this);
    m_contextTimer->setSingleShot(true);
    m_contextTimer->setInterval(180);
    connect(m_contextTimer, &QTimer::timeout, this, &MainWindow::updateWindowTitleAndStatus);
    m_tabWidget = new QTabWidget(this);
    m_tabWidget->setTabsClosable(false);
    m_tabWidget->setMovable(true);
    m_tabWidget->setDocumentMode(true);
    connect(m_tabWidget, &QTabWidget::tabCloseRequested, this, &MainWindow::closeTabAt);
    connect(m_tabWidget, &QTabWidget::currentChanged, this, &MainWindow::onCurrentTabChanged);
    auto *workspace = new QWidget(this);
    auto *workspaceLayout = new QVBoxLayout(workspace);
    workspaceLayout->setContentsMargins(0, 0, 0, 0);
    workspaceLayout->setSpacing(0);
    auto *header = new QFrame(workspace);
    header->setObjectName(QStringLiteral("WorkspaceHeader"));
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(18, 12, 18, 12);
    auto *headings = new QVBoxLayout;
    headings->setSpacing(3);
    m_workspaceTitle = new QLabel(QStringLiteral("FuseCraft"), header);
    m_workspaceTitle->setObjectName(QStringLiteral("WorkspaceTitle"));
    m_workspaceTitle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_workspaceSubtitle = new QLabel(QStringLiteral("Design workspace"), header);
    m_workspaceSubtitle->setObjectName(QStringLiteral("WorkspaceSubtitle"));
    m_workspaceSubtitle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    headings->addWidget(m_workspaceTitle);
    headings->addWidget(m_workspaceSubtitle);
    headerLayout->addLayout(headings, 1);
    m_deviceButton = new QToolButton(header);
    m_deviceButton->setIcon(fusecraftIcon(QStringLiteral("devices")));
    m_deviceButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_deviceButton->setToolTip(QStringLiteral("Inspect the target device and source pin assignments"));
    headerLayout->addWidget(m_deviceButton);
    m_workspaceState = new QLabel(QStringLiteral("Ready"), header);
    m_workspaceState->setObjectName(QStringLiteral("StatusBadge"));
    m_workspaceState->setAccessibleName(QStringLiteral("Build and simulation status"));
    headerLayout->addWidget(m_workspaceState);
    workspaceLayout->addWidget(header);

    m_workspaceStack = new QStackedWidget(workspace);
    auto *welcomeScroll = new QScrollArea(m_workspaceStack);
    welcomeScroll->setWidgetResizable(true);
    welcomeScroll->setFrameShape(QFrame::NoFrame);
    m_welcome = welcomeScroll;
    m_welcome->setObjectName(QStringLiteral("WelcomePage"));
    auto *welcomeContents = new QWidget(welcomeScroll);
    auto *welcomeLayout = new QVBoxLayout(welcomeContents);
    welcomeLayout->setContentsMargins(36, 36, 36, 36);
    welcomeLayout->addStretch();
    auto *card = new QFrame(welcomeContents);
    card->setObjectName(QStringLiteral("WelcomeCard"));
    card->setMaximumWidth(640);
    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(32, 32, 32, 32);
    cardLayout->setSpacing(16);
    auto *eyebrow = new QLabel(QStringLiteral("PROGRAMMABLE LOGIC"), card);
    eyebrow->setObjectName(QStringLiteral("WorkspaceSubtitle"));
    cardLayout->addWidget(eyebrow);
    auto *title = new QLabel(QStringLiteral("Make your logic work."), card);
    QFont titleFont = title->font();
    titleFont.setPointSize(27);
    titleFont.setWeight(QFont::DemiBold);
    title->setFont(titleFont);
    cardLayout->addWidget(title);
    auto *description = new QLabel(QStringLiteral(
        "Write equations, choose your device and test your design. "
        "Your source, generated files and simulation stay together."), card);
    description->setWordWrap(true);
    description->setObjectName(QStringLiteral("WorkspaceSubtitle"));
    cardLayout->addWidget(description);
    auto *welcomeActions = new QHBoxLayout;
    auto *newProject = new QPushButton(fusecraftIcon(QStringLiteral("new")), QStringLiteral("New project"), card);
    newProject->setProperty("primary", true);
    auto *openProjectButton = new QPushButton(fusecraftIcon(QStringLiteral("open")), QStringLiteral("Open project…"), card);
    welcomeActions->addWidget(newProject);
    welcomeActions->addWidget(openProjectButton);
    welcomeActions->addStretch();
    connect(newProject, &QPushButton::clicked, this, &MainWindow::actionNewProject);
    connect(openProjectButton, &QPushButton::clicked, this, &MainWindow::actionOpenProject);
    cardLayout->addLayout(welcomeActions);
    m_welcomeRecent = new QWidget(card);
    m_welcomeRecent->setObjectName(QStringLiteral("WelcomeRecentProjects"));
    auto *recentLayout = new QVBoxLayout(m_welcomeRecent);
    recentLayout->setContentsMargins(0, 0, 0, 0);
    recentLayout->setSpacing(8);
    cardLayout->addWidget(m_welcomeRecent);
    refreshWelcomeRecentProjects();
    // Measure wrapped text at the card's width, not the wider page width.
    auto *cardRow = new QHBoxLayout;
    cardRow->addStretch();
    cardRow->addWidget(card);
    cardRow->addStretch();
    welcomeLayout->addLayout(cardRow);
    welcomeLayout->addStretch();
    welcomeScroll->setWidget(welcomeContents);
    m_workspaceStack->addWidget(m_welcome);
    m_workspaceStack->addWidget(m_tabWidget);
    workspaceLayout->addWidget(m_workspaceStack, 1);
    setCentralWidget(workspace);

    // Left Dock: Project & Companion Output Files
    m_companionDock = new QDockWidget(QStringLiteral("Project files"), this);
    m_companionDock->setObjectName(QStringLiteral("CompanionFilesDock"));
    m_companionTree = new QTreeWidget(m_companionDock);
    m_companionTree->setObjectName(QStringLiteral("ProjectFiles"));
    m_companionTree->setRootIsDecorated(true);
    m_companionTree->setAlternatingRowColors(false);
    m_companionTree->setIndentation(14);
    m_companionTree->setHeaderHidden(true);
    m_companionTree->setUniformRowHeights(true);
    m_companionTree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_companionTree->setHeaderLabels({QStringLiteral("File"), QStringLiteral("Role"), QStringLiteral("Status")});
    m_companionTree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_companionTree->setColumnHidden(1, true);
    m_companionTree->setColumnHidden(2, true);
    connect(m_companionTree, &QTreeWidget::itemDoubleClicked,
            this, &MainWindow::onCompanionItemDoubleClicked);
    m_companionTree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_companionTree, &QWidget::customContextMenuRequested, this, &MainWindow::projectFilesMenu);
    m_companionDock->setWidget(m_companionTree);
    addDockWidget(Qt::LeftDockWidgetArea, m_companionDock);
    resizeDocks({m_companionDock}, {240}, Qt::Horizontal);

    m_deviceDock = new QDockWidget(QStringLiteral("Device inspector"), this);
    m_deviceDock->setObjectName(QStringLiteral("DeviceInspectorDock"));
    auto *devicePanel = new QWidget(m_deviceDock);
    auto *deviceLayout = new QVBoxLayout(devicePanel);
    deviceLayout->setContentsMargins(14, 14, 14, 14);
    deviceLayout->setSpacing(12);
    m_deviceSummary = new QLabel(devicePanel);
    m_deviceSummary->setWordWrap(true);
    m_deviceSummary->setTextFormat(Qt::RichText);
    deviceLayout->addWidget(m_deviceSummary);
    auto *chooseDevice = new QPushButton(QStringLiteral("Change device…"), devicePanel);
    connect(chooseDevice, &QPushButton::clicked, this, &MainWindow::actionSelectDevice);
    deviceLayout->addWidget(chooseDevice);
    m_pinDiagram = new PinDiagram(devicePanel);
    deviceLayout->addWidget(m_pinDiagram);
    connect(m_pinDiagram, &PinDiagram::sourceLineActivated, this, [this](int line) {
        if (m_inspectorPath.isEmpty() || openFile(m_inspectorPath, true)) {
            if (CodeEditor *source = currentEditor()) {
                source->gotoLineColumn(line, 1);
                source->setFocus();
            }
        }
    });
    auto *pinCaption = new QLabel(QStringLiteral("SOURCE PIN DECLARATIONS"), devicePanel);
    pinCaption->setObjectName(QStringLiteral("WorkspaceSubtitle"));
    deviceLayout->addWidget(pinCaption);
    m_pinBrowser = new QTextBrowser(devicePanel);
    m_pinBrowser->setObjectName(QStringLiteral("PinDeclarations"));
    m_pinBrowser->setOpenLinks(false);
    m_pinBrowser->setFrameShape(QFrame::NoFrame);
    m_pinBrowser->setMinimumHeight(120);
    m_pinBrowser->setMaximumHeight(190);
    connect(m_pinBrowser, &QTextBrowser::anchorClicked, this, [this](const QUrl &url) {
        bool ok = false;
        const int line = url.path().toInt(&ok);
        if (url.scheme() != QStringLiteral("line") || !ok) return;
        if (m_inspectorPath.isEmpty() || openFile(m_inspectorPath, true)) {
            if (CodeEditor *source = currentEditor()) source->gotoLineColumn(line, 1);
        }
    });
    deviceLayout->addWidget(m_pinBrowser, 1);
    auto *placement = new QPushButton(QStringLiteral("Pin placement…"), devicePanel);
    connect(placement, &QPushButton::clicked, this, &MainWindow::actionRunBackpin);
    deviceLayout->addWidget(placement);
    deviceLayout->addStretch();
    auto *deviceScroll = new QScrollArea(m_deviceDock);
    deviceScroll->setWidgetResizable(true);
    deviceScroll->setFrameShape(QFrame::NoFrame);
    deviceScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    deviceScroll->setWidget(devicePanel);
    m_deviceDock->setWidget(deviceScroll);
    addDockWidget(Qt::RightDockWidgetArea, m_deviceDock);
    resizeDocks({m_deviceDock}, {330}, Qt::Horizontal);
    connect(m_deviceButton, &QToolButton::clicked, this, [this] {
        m_deviceDock->setVisible(!m_deviceDock->isVisible());
    });

    // Bottom Dock: Diagnostics + catalog explanation + Live Build Log
    m_bottomDock = new QDockWidget(QStringLiteral("Build output"), this);
    m_bottomDock->setObjectName(QStringLiteral("BuildDiagnosticsDock"));
    m_bottomTabs = new QTabWidget(m_bottomDock);
    m_bottomTabs->setDocumentMode(true);

    auto *diagContainer = new QWidget(m_bottomTabs);
    auto *diagLayout = new QVBoxLayout(diagContainer);
    diagLayout->setContentsMargins(4, 4, 4, 4);
    auto *diagSplitter = new QSplitter(Qt::Horizontal, diagContainer);

    m_diagTree = new QTreeWidget(diagSplitter);
    m_diagTree->setObjectName(QStringLiteral("BuildDiagnostics"));
    m_diagTree->setRootIsDecorated(false);
    m_diagTree->setAlternatingRowColors(false);
    m_diagTree->setHeaderLabels({
        QStringLiteral("Severity"),
        QStringLiteral("Code"),
        QStringLiteral("File"),
        QStringLiteral("Line"),
        QStringLiteral("Message")
    });
    m_diagTree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_diagTree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_diagTree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_diagTree->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    connect(m_diagTree, &QTreeWidget::itemClicked, this, &MainWindow::onDiagnosticItemClicked);
    connect(m_diagTree, &QTreeWidget::itemDoubleClicked, this, &MainWindow::onDiagnosticItemDoubleClicked);

    m_explainPane = new QWidget(diagSplitter);
    auto *explainPane = m_explainPane;
    auto *explainVBox = new QVBoxLayout(explainPane);
    explainVBox->setContentsMargins(0, 0, 0, 0);
    auto *explainHdr = new QHBoxLayout();
    explainHdr->addWidget(new QLabel(QStringLiteral("<b>Diagnostic details</b>"), explainPane));
    explainHdr->addStretch();
    auto *openCatalogBtn = new QPushButton(QStringLiteral("Reference…"), explainPane);
    connect(openCatalogBtn, &QPushButton::clicked, this, &MainWindow::actionErrorMessagesCatalog);
    explainHdr->addWidget(openCatalogBtn);
    explainVBox->addLayout(explainHdr);

    m_errorExplainBrowser = new QTextBrowser(explainPane);
    m_errorExplainBrowser->setPlaceholderText(
        QStringLiteral("Click any compiler or simulator diagnostic on the left to jump to its source line and view its explanation from the error message catalog here."));
    explainVBox->addWidget(m_errorExplainBrowser, 1);
    m_explainPane->hide();

    diagSplitter->setStretchFactor(0, 3);
    diagSplitter->setStretchFactor(1, 2);
    diagLayout->addWidget(diagSplitter);
    m_bottomTabs->addTab(diagContainer, QStringLiteral("Diagnostics (0)"));

    m_buildLogEdit = new QPlainTextEdit(m_bottomTabs);
    m_buildLogEdit->setObjectName(QStringLiteral("BuildLog"));
    m_buildLogEdit->setReadOnly(true);
    m_buildLogEdit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_bottomTabs->addTab(m_buildLogEdit, QStringLiteral("Output"));
    buildTimingWorkbench();

    m_bottomDock->setWidget(m_bottomTabs);
    addDockWidget(Qt::BottomDockWidgetArea, m_bottomDock);
    resizeDocks({m_bottomDock}, {190}, Qt::Vertical);
    m_bottomDock->hide();

    // Status bar widgets
    m_statusProjectLabel = new QLabel(this);
    statusBar()->addWidget(m_statusProjectLabel, 1);
    auto *outputButton = new QToolButton(this);
    outputButton->setText(QStringLiteral("Build output"));
    outputButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
    connect(outputButton, &QToolButton::clicked, this, [this] {
        m_bottomDock->setVisible(!m_bottomDock->isVisible());
        m_outputAutoShown = false;
    });
    statusBar()->addPermanentWidget(outputButton);
    m_statusDeviceLabel = new QLabel(this);
    m_statusLibLabel = new QLabel(this);
    m_statusCursorLabel = new QLabel(this);
    statusBar()->addPermanentWidget(m_statusDeviceLabel);
    statusBar()->addPermanentWidget(m_statusLibLabel);
    statusBar()->addPermanentWidget(m_statusCursorLabel);
}

void MainWindow::buildMenusAndToolbars() {
    auto *tb = addToolBar(QStringLiteral("Main Toolbar"));
    tb->setObjectName(QStringLiteral("WorkspaceToolbar"));
    tb->setMovable(false);
    tb->setIconSize(QSize(18, 18));
    tb->setToolButtonStyle(Qt::ToolButtonIconOnly);

    // --- File Menu ---
    QMenu *fileMenu = menuBar()->addMenu(QStringLiteral("&File"));
    QAction *actNewWiz = fileMenu->addAction(
        fusecraftIcon(QStringLiteral("new")),
        QStringLiteral("&New Project..."), QKeySequence::New,
        this, &MainWindow::actionNewProject);
    fileMenu->addAction(QStringLiteral("New Project from &JED/POF..."), this,
                        &MainWindow::actionNewProjectFromFuseMap);
    fileMenu->addAction(QStringLiteral("New &Empty PLD"), this, &MainWindow::actionNewEmptyPld);
    QAction *actNewSi = fileMenu->addAction(
        fusecraftIcon(QStringLiteral("new-si")),
        QStringLiteral("New &Simulation (.SI)..."), QKeySequence(QStringLiteral("Ctrl+Shift+N")),
        this, &MainWindow::actionNewSimulationWizard);
    fileMenu->addSeparator();

    QAction *actOpen = fileMenu->addAction(
        fusecraftIcon(QStringLiteral("open")),
        QStringLiteral("&Open..."), QKeySequence::Open,
        this, &MainWindow::actionOpenFile);
    fileMenu->addAction(fusecraftIcon(QStringLiteral("project")), QStringLiteral("Open Pro&ject..."),
                        QKeySequence(QStringLiteral("Ctrl+Shift+O")),
                        this, &MainWindow::actionOpenProject);
    // .si, .wo and .vcd files in a window of the waveform editor.
    fileMenu->addAction(fusecraftIcon(QStringLiteral("waveforms")), QStringLiteral("Open &Waveforms..."), this, [this] {
        QString startDir;
        const QString current = designWaveformFile();
        if (!current.isEmpty()) startDir = QFileInfo(current).absolutePath();
        else if (CodeEditor *ed = currentEditor(); ed && !ed->filePath().isEmpty())
            startDir = QFileInfo(ed->filePath()).absolutePath();
        const QStringList files = QFileDialog::getOpenFileNames(
            this, QStringLiteral("Open Simulation or Waveform File"), ProjectAccess::startFolder(startDir),
            QStringLiteral("Simulation & Waveform Files (*.si *.SI *.wo *.WO *.vcd *.VCD);;"
                           "Simulation Input (*.si *.SI);;Waveform Output (*.wo *.WO);;"
                           "Timed Recording (*.vcd *.VCD);;All Files (*)"));
        if (!files.isEmpty()) ProjectAccess::rememberFolder(files.first());
        for (const QString &file : files) {
            QString error;
            if (!openWaveforms(file, &error) && !error.isEmpty())
                QMessageBox::warning(this, QStringLiteral("Open Waveforms"), error);
        }
    })->setObjectName(QStringLiteral("OpenWaveforms"));
#ifdef FUSECRAFT_APP_STORE
    fileMenu->addAction(QStringLiteral("Open Project Folder..."), this, [this] {
        const QString folder = ProjectAccess::chooseDirectory(this,
            m_projectPld.isEmpty() ? QString() : QFileInfo(m_projectPld).absolutePath());
        if (folder.isEmpty()) return;
        const QString design = QFileDialog::getOpenFileName(this, QStringLiteral("Open Project"),
            folder, QStringLiteral("Logic Designs (*.pld *.PLD *.pds *.PDS *.abl *.ABL *.v *.sv *.vhd *.vhdl);;All Files (*)"));
        if (!design.isEmpty()) openProject(design);
    });
    fileMenu->addAction(QStringLiteral("Allow Include Folder..."), this, [this] {
        ProjectAccess::chooseDirectory(this);
    });
#endif
    m_recentMenu = fileMenu->addMenu(QStringLiteral("Open &Recent"));
    rebuildRecentFilesMenu();
    fileMenu->addAction(QStringLiteral("&Reload from Disk"), QKeySequence::Refresh,
                        this, &MainWindow::actionReloadFromDisk);
    fileMenu->addSeparator();

    QAction *actSave = fileMenu->addAction(
        fusecraftIcon(QStringLiteral("save")),
        QStringLiteral("&Save"), QKeySequence::Save,
        this, &MainWindow::actionSave);
    fileMenu->addAction(QStringLiteral("Save &As..."), QKeySequence::SaveAs,
                        this, &MainWindow::actionSaveAs);
    fileMenu->addAction(QStringLiteral("Save A&ll"), QKeySequence(QStringLiteral("Ctrl+Alt+S")),
                        this, &MainWindow::actionSaveAll);
    fileMenu->addAction(QStringLiteral("Export &Fuse Map As..."), this, &MainWindow::actionExportFuseMap);
    fileMenu->addSeparator();

    QAction *actPrint = fileMenu->addAction(
        fusecraftIcon(QStringLiteral("print")), QStringLiteral("&Print..."), QKeySequence::Print,
        this, &MainWindow::actionPrint);
    fileMenu->addSeparator();
    fileMenu->addAction(QStringLiteral("&Close Tab"), QKeySequence::Close,
                        this, &MainWindow::actionCloseCurrentTab);
    m_closeProjectAction = fileMenu->addAction(QStringLiteral("Close Projec&t"),
                                               this, &MainWindow::actionCloseProject);
    m_closeProjectAction->setEnabled(false);
    fileMenu->addAction(QStringLiteral("E&xit"), QKeySequence::Quit,
                        this, &QWidget::close);

    // --- Edit Menu ---
    QMenu *editMenu = menuBar()->addMenu(QStringLiteral("&Edit"));
    editMenu->addAction(QStringLiteral("&Undo"), QKeySequence::Undo, this, [this]() {
        if (auto *e = currentEditor()) e->undo();
    });
    editMenu->addAction(QStringLiteral("&Redo"), QKeySequence::Redo, this, [this]() {
        if (auto *e = currentEditor()) e->redo();
    });
    editMenu->addSeparator();
    QAction *actCut = editMenu->addAction(fusecraftIcon(QStringLiteral("cut")),
                                          QStringLiteral("Cu&t"), QKeySequence::Cut, this, [this]() {
        if (auto *e = currentEditor()) e->cut();
    });
    QAction *actCopy = editMenu->addAction(fusecraftIcon(QStringLiteral("copy")),
                                           QStringLiteral("&Copy"), QKeySequence::Copy, this, [this]() {
        if (auto *e = currentEditor()) e->copy();
    });
    QAction *actPaste = editMenu->addAction(fusecraftIcon(QStringLiteral("paste")),
                                            QStringLiteral("&Paste"), QKeySequence::Paste, this, [this]() {
        if (auto *e = currentEditor()) e->paste();
    });
    editMenu->addAction(QStringLiteral("Select &All"), QKeySequence::SelectAll, this, [this]() {
        if (auto *e = currentEditor()) e->selectAll();
    });
    editMenu->addSeparator();
    editMenu->addAction(QStringLiteral("&Find..."), QKeySequence::Find,
                        this, &MainWindow::actionFind);
    editMenu->addAction(QStringLiteral("&Replace..."), QKeySequence(QStringLiteral("Ctrl+H")),
                        this, &MainWindow::actionReplace);
    editMenu->addAction(QStringLiteral("&Go to Line..."), QKeySequence(QStringLiteral("Ctrl+G")),
                        this, &MainWindow::actionGotoLine);
    editMenu->addSeparator();
    editMenu->addAction(QStringLiteral("Insert CUPL &Construct..."),
                        this, &MainWindow::actionInsertConstruct);
    editMenu->addAction(QStringLiteral("&Binary Table Editor..."),
                        this, &MainWindow::actionTableEditor);
    QMenu *macroMenu = editMenu->addMenu(QStringLiteral("CUPL &Macros"));
    macroMenu->addAction(QStringLiteral("&Define Macro..."), this, [this]() {
        runMacroDialog(static_cast<int>(MacroDialog::Mode::Define));
    });
    macroMenu->addAction(QStringLiteral("&Create Macro in Library..."), this, [this]() {
        runMacroDialog(static_cast<int>(MacroDialog::Mode::Create));
    });
    macroMenu->addAction(QStringLiteral("&Reference Macro..."), this, [this]() {
        runMacroDialog(static_cast<int>(MacroDialog::Mode::Reference));
    });

    // --- View Menu ---
    QMenu *viewMenu = menuBar()->addMenu(QStringLiteral("&View"));
    viewMenu->addAction(m_companionDock->toggleViewAction());
    viewMenu->addAction(m_bottomDock->toggleViewAction());
    viewMenu->addAction(m_deviceDock->toggleViewAction());
    DesktopTheme::addAppearanceMenu(viewMenu);
    viewMenu->addSeparator();
    viewMenu->addAction(QStringLiteral("Refresh &Companion Output Tabs"),
                        QKeySequence(QStringLiteral("Shift+F5")), this, [this]() {
                            const QString pld = activeDesignPldPath();
                            if (!pld.isEmpty()) refreshCompanionTabs(pld, true);
                        });
    viewMenu->addSeparator();
    viewMenu->addAction(QStringLiteral("Zoom &In"), QKeySequence::ZoomIn, this, [this]() {
        if (auto *e = currentEditor()) e->zoomBy(1);
    });
    viewMenu->addAction(QStringLiteral("Zoom &Out"), QKeySequence::ZoomOut, this, [this]() {
        if (auto *e = currentEditor()) e->zoomBy(-1);
    });

    // --- Options Menu ---
    QMenu *optionsMenu = menuBar()->addMenu(QStringLiteral("&Options"));
    QAction *actDevices = optionsMenu->addAction(
        fusecraftIcon(QStringLiteral("devices")),
        QStringLiteral("&Devices..."), this, &MainWindow::actionSelectDevice);
    QAction *actCompOpts = optionsMenu->addAction(
        fusecraftIcon(QStringLiteral("options")),
        QStringLiteral("&Compiler Options..."), this, &MainWindow::actionCompilerOptions);
    optionsMenu->addAction(QStringLiteral("RTL Project..."), this, &MainWindow::actionVerilogSettings);
    optionsMenu->addAction(QStringLiteral("&Simulator Options..."),
                           this, &MainWindow::actionSimulatorOptions);
    optionsMenu->addSeparator();
    optionsMenu->addAction(fusecraftIcon(QStringLiteral("font")), QStringLiteral("&Font..."),
                           this, &MainWindow::actionFont);
    optionsMenu->addAction(QStringLiteral("&Environment && Tool Paths..."),
                           this, &MainWindow::actionEnvironmentPaths);
    QAction *actReopen = optionsMenu->addAction(QStringLiteral("&Reopen Last Project at Startup"));
    actReopen->setCheckable(true);
    actReopen->setChecked(QSettings().value(QStringLiteral("project/reopenLast"), true).toBool());
    connect(actReopen, &QAction::toggled, this, [](bool on) {
        QSettings().setValue(QStringLiteral("project/reopenLast"), on);
    });
    if (SoftwareUpdate::available()) {
        // Sparkle keeps this setting; its first-run question can change it,
        // so the check mark is refreshed whenever the menu opens.
        QAction *actAutoUpdate = optionsMenu->addAction(QStringLiteral("Check for &Updates Automatically"));
        actAutoUpdate->setCheckable(true);
        connect(optionsMenu, &QMenu::aboutToShow, actAutoUpdate, [actAutoUpdate]() {
            const QSignalBlocker block(actAutoUpdate);
            actAutoUpdate->setChecked(SoftwareUpdate::automaticChecks());
        });
        connect(actAutoUpdate, &QAction::toggled, this, [](bool on) { SoftwareUpdate::setAutomaticChecks(on); });
    }

    // --- Run Menu ---
    QMenu *runMenu = menuBar()->addMenu(QStringLiteral("&Run"));
    QAction *actCompDep = runMenu->addAction(
        fusecraftIcon(QStringLiteral("compile")),
        QStringLiteral("&Device Dependent Compile"), QKeySequence(Qt::Key_F9),
        this, &MainWindow::actionCompileDependent);
    QAction *actCompIndep = runMenu->addAction(
        fusecraftIcon(QStringLiteral("compile-virtual")),
        QStringLiteral("Device &Independent Compile (virtual)"),
        QKeySequence(QStringLiteral("Shift+F9")),
        this, &MainWindow::actionCompileIndependent);
    runMenu->addSeparator();
    QAction *actSimDep = runMenu->addAction(
        fusecraftIcon(QStringLiteral("simulate")),
        QStringLiteral("Device Dependent &Simulate"), QKeySequence(Qt::Key_F10),
        this, &MainWindow::actionSimulateDependent);
    QAction *actSimIndep = runMenu->addAction(
        fusecraftIcon(QStringLiteral("simulate-virtual")),
        QStringLiteral("Device Independent Sim&ulate (virtual)"),
        QKeySequence(QStringLiteral("Shift+F10")),
        this, &MainWindow::actionSimulateIndependent);
    runMenu->addAction(
        fusecraftIcon(QStringLiteral("compile-simulate")),
        QStringLiteral("Compile && Simulate"), QKeySequence(Qt::Key_F11),
        this, &MainWindow::actionCompileAndSimulate);
    runMenu->addAction(m_runTimingAction);
    runMenu->addSeparator();
    QAction *actWaveforms = runMenu->addAction(
        fusecraftIcon(QStringLiteral("waveforms")),
        QStringLiteral("&Waveform Editor"), QKeySequence(Qt::Key_F12),
        this, &MainWindow::actionShowWaveforms);
    actWaveforms->setObjectName(QStringLiteral("ShowWaveforms"));

    // --- Utilities Menu ---
    QMenu *utilMenu = menuBar()->addMenu(QStringLiteral("&Utilities"));
    utilMenu->addAction(QStringLiteral("&Backpin..."), this, &MainWindow::actionRunBackpin);
    utilMenu->addAction(fusecraftIcon(QStringLiteral("float-pins")), QStringLiteral("&Float All Pins and Nodes"),
                        this, [this]() { startPinPlacement(PinPlacement::FloatAll); });
    utilMenu->addAction(fusecraftIcon(QStringLiteral("assign-pins")), QStringLiteral("&Assign Pins and Pinnodes"),
                        this, [this]() { startPinPlacement(PinPlacement::AssignPinsAndNodes); });
    utilMenu->addAction(QStringLiteral("Assign &Pins Only"),
                        this, [this]() { startPinPlacement(PinPlacement::AssignPinsOnly); });
    utilMenu->addSeparator();
    utilMenu->addAction(QStringLiteral("Device Library Table of Contents (&cbld -t)..."),
                        this, &MainWindow::actionInspectLibraryToc);
    if (!CommandLineTools::installerPath().isEmpty()) {
        // On macOS this moves to the application menu.
        QAction *actCli = utilMenu->addAction(QStringLiteral("Install Command-Line Tools..."),
                                              this, [this]() { CommandLineTools::install(this); });
        actCli->setMenuRole(QAction::ApplicationSpecificRole);
    } else if (CommandLineTools::checksPackage()) {
        QAction *actCli = utilMenu->addAction(QStringLiteral("Command-Line Tools..."),
                                              this, [this]() { CommandLineTools::showPackageStatus(this); });
        actCli->setMenuRole(QAction::ApplicationSpecificRole);
    }

    // --- Tools Menu (and the user tools toolbar) ---
    buildToolsMenu();

    // --- Window Menu ---
    m_windowMenu = menuBar()->addMenu(QStringLiteral("&Window"));
    connect(m_windowMenu, &QMenu::aboutToShow, this, &MainWindow::rebuildWindowMenu);

    // --- Help Menu ---
    QMenu *helpMenu = menuBar()->addMenu(QStringLiteral("&Help"));
    Help::addHelpMenuActions(helpMenu, Help::Context::Design);
    Help::setActionHandler(QStringLiteral("error-messages"),
                           [this]() { actionErrorMessagesCatalog(); });
    helpMenu->addSeparator();
    QAction *actErrHelp = helpMenu->addAction(
        fusecraftIcon(QStringLiteral("error-help")),
        QStringLiteral("&Error Messages..."),
        this, &MainWindow::actionErrorMessagesCatalog);
    helpMenu->addSeparator();
    helpMenu->addAction(QStringLiteral("&About FuseCraft..."), this, &MainWindow::actionAbout);
    if (SoftwareUpdate::available()) {
        // On macOS this moves to the application menu, below About.
        QAction *actUpdate = helpMenu->addAction(QStringLiteral("Check for Updates..."), this,
                                                 []() { SoftwareUpdate::checkForUpdates(); });
        actUpdate->setMenuRole(QAction::ApplicationSpecificRole);
    }

    // Keep the most frequent actions visible; every command remains in its menu.
    auto addButton = [tb](QAction *action, const QString &label, bool primary = false) {
        auto *button = new QToolButton(tb);
        action->setIconText(label);
        button->setDefaultAction(action);
        button->setText(label);
        button->setAccessibleName(label);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setProperty("primary", primary);
        QString tip = action->text().remove(QLatin1Char('&'));
        if (!action->shortcut().isEmpty())
            tip += QStringLiteral(" (%1)").arg(action->shortcut().toString(QKeySequence::NativeText));
        button->setToolTip(tip);
        tb->addWidget(button);
        return button;
    };
    addButton(actOpen, QStringLiteral("Open"));
    addButton(actSave, QStringLiteral("Save"));
    tb->addSeparator();
    addButton(actCompDep, QStringLiteral("Build"), true);
    addButton(actSimDep, QStringLiteral("Simulate"));
    addButton(m_stopToolAction, QStringLiteral("Stop"));
    auto *stopVisibility = tb->actions().constLast();
    stopVisibility->setVisible(false);
    connect(m_stopToolAction, &QAction::changed, stopVisibility, [this, stopVisibility] {
        stopVisibility->setVisible(m_stopToolAction->isEnabled());
    });
    auto *spacer = new QWidget(tb);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    tb->addWidget(spacer);
    addButton(actWaveforms, QStringLiteral("Waveforms"));
    addButton(actCompOpts, QStringLiteral("Settings"));
    // These actions are intentionally available in menus only.
    Q_UNUSED(actNewWiz);
    Q_UNUSED(actNewSi);
    Q_UNUSED(actPrint);
    Q_UNUSED(actCut);
    Q_UNUSED(actCopy);
    Q_UNUSED(actPaste);
    Q_UNUSED(actDevices);
    Q_UNUSED(actCompIndep);
    Q_UNUSED(actSimIndep);
    Q_UNUSED(actErrHelp);
}

bool MainWindow::isCompanionOutputExtension(const QString &filePath) {
    const QString ext = QFileInfo(filePath).suffix().toLower();
    static const QStringList kReadOnlyExts = {
        QStringLiteral("doc"), QStringLiteral("jed"), QStringLiteral("lst"),
        QStringLiteral("abs"), QStringLiteral("pla"), QStringLiteral("so"),
        QStringLiteral("wo"),  QStringLiteral("mx"),
        QStringLiteral("edf"), QStringLiteral("pdf"), QStringLiteral("sim"),
        QStringLiteral("synth"), QStringLiteral("rtlmap"), QStringLiteral("cupl")
    };
    // A .pds or .abl is the PALASM (-c) or ABEL-HDL (-za) output of a .pld
    // beside it, else a design.
    if (ext == QStringLiteral("pds") || ext == QStringLiteral("abl")) {
        const QFileInfo info(filePath);
        return QFileInfo::exists(info.dir().filePath(info.completeBaseName() + QStringLiteral(".pld"))) ||
               QFileInfo::exists(info.dir().filePath(info.completeBaseName() + QStringLiteral(".PLD")));
    }
    return kReadOnlyExts.contains(ext);
}

// A file is shown as binary when it holds a NUL byte in its first 8 KiB.
// The CUPL text the last build wrote for a PALASM or ABEL-HDL source.
static QString translationText(const QString &source) {
    QFile file(VerilogProject::cuplText(source));
    return file.open(QIODevice::ReadOnly) ? QString::fromLatin1(file.readAll()) : QString();
}

static bool looksBinary(const QByteArray &bytes) {
    return bytes.left(8192).contains('\0');
}

// Hex dump of a binary file: offset, 16 bytes in hex, the same bytes as
// ASCII.  The first lines say what the file is.
static QString hexDumpText(const QString &path, const QByteArray &bytes) {
    static const qsizetype kMaxBytes = 1 << 20;
    const QFileInfo fi(path);
    QString out;
    out += QStringLiteral("Binary file %1, %2 bytes, shown as hex.\n").arg(fi.fileName()).arg(bytes.size());
    if (fi.suffix().compare(QStringLiteral("abs"), Qt::CaseInsensitive) == 0) {
        out += QStringLiteral("This is the compiled design that csim simulates. Its signals, fields and\n"
                              "equations are listed as text in %1.sim, which cupl writes with it.\n")
                   .arg(fi.completeBaseName());
    }
    out += QLatin1Char('\n');
    const qsizetype n = qMin(bytes.size(), kMaxBytes);
    for (qsizetype off = 0; off < n; off += 16) {
        QString hex;
        QString ascii;
        for (qsizetype i = 0; i < 16; ++i) {
            if (off + i < n) {
                const auto c = static_cast<unsigned char>(bytes.at(off + i));
                hex += QStringLiteral("%1 ").arg(c, 2, 16, QLatin1Char('0'));
                ascii += QLatin1Char((c >= 0x20 && c < 0x7f) ? static_cast<char>(c) : '.');
            } else {
                hex += QStringLiteral("   ");
            }
            if (i == 7) {
                hex += QLatin1Char(' ');
            }
        }
        out += QStringLiteral("%1  %2 |%3|\n").arg(off, 8, 16, QLatin1Char('0')).arg(hex, ascii);
    }
    if (bytes.size() > n) {
        out += QStringLiteral("... (%1 more bytes not shown)\n").arg(bytes.size() - n);
    }
    return out;
}

static bool isAbsFile(const QString &path) {
    return QFileInfo(path).suffix().compare(QStringLiteral("abs"), Qt::CaseInsensitive) == 0;
}

// The absolute file decoded (src/shared/absdump.c): header, symbols,
// product terms and fields.  With the device library the text also says
// which outputs csim complements.  Empty if the decoder is not built in.
static QString absDecodedText(const QString &path, qsizetype size, const QString &libPath) {
#ifdef FUSECRAFT_HAS_ABSDUMP
    const QByteArray lib = QFile::encodeName(libPath);
    char *decoded = absdump_file(QFile::encodeName(path).constData(), lib.isEmpty() ? nullptr : lib.constData(),
                                 nullptr);
    if (decoded == nullptr) {
        return QString();
    }
    const QFileInfo fi(path);
    QString out = QStringLiteral("Absolute file %1, %2 bytes, decoded.\n"
                                 "This is the compiled design that csim simulates. Its signals, fields and\n"
                                 "equations are listed as text in %3.sim, which cupl writes with it.\n"
                                 "The Raw button (top right) shows the bytes as hex.\n\n")
                      .arg(fi.fileName())
                      .arg(size)
                      .arg(fi.completeBaseName());
    out += QString::fromLatin1(decoded);
    free(decoded);
    return out;
#else
    Q_UNUSED(path);
    Q_UNUSED(size);
    Q_UNUSED(libPath);
    return QString();
#endif
}

CodeEditor *MainWindow::currentEditor() const {
    return qobject_cast<CodeEditor *>(m_tabWidget->currentWidget());
}

CodeEditor *MainWindow::editorAt(int index) const {
    return qobject_cast<CodeEditor *>(m_tabWidget->widget(index));
}

int MainWindow::tabCount() const {
    return m_tabWidget->count();
}

CodeEditor *MainWindow::editorForPath(const QString &filePath) const {
    if (filePath.isEmpty()) {
        return nullptr;
    }
    const QFileInfo targetFi(filePath);
    const QString targetCanon = targetFi.exists() ? targetFi.canonicalFilePath()
                                                  : QDir::cleanPath(targetFi.absoluteFilePath());
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        CodeEditor *ed = editorAt(i);
        if (!ed || ed->filePath().isEmpty()) {
            continue;
        }
        const QFileInfo edFi(ed->filePath());
        const QString edCanon = edFi.exists() ? edFi.canonicalFilePath()
                                              : QDir::cleanPath(edFi.absoluteFilePath());
        if (edCanon.compare(targetCanon, Qt::CaseInsensitive) == 0 || edCanon == targetCanon) {
            return ed;
        }
    }
    return nullptr;
}

bool MainWindow::openFile(const QString &filePath, bool activateTab) {
    if (filePath.isEmpty()) {
        return false;
    }
    if (QFileInfo(filePath).suffix().compare(QStringLiteral("vcd"), Qt::CaseInsensitive) == 0)
        return openRecording(filePath);
    // A .wo file is the simulated waveform: it opens in the waveform editor.
    if (QFileInfo(filePath).suffix().compare(QStringLiteral("wo"), Qt::CaseInsensitive) == 0) {
        QString error;
        if (openWaveforms(filePath, &error)) {
            addRecentFile(QFileInfo(filePath).absoluteFilePath());
            return true;
        }
        if (!error.isEmpty()) statusBar()->showMessage(error, 8000);
        return false;
    }
    if (!ProjectAccess::ensureFile(filePath, this)) return false;
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }

    const QString absPath = QFileInfo(filePath).canonicalFilePath().isEmpty()
                                ? QFileInfo(filePath).absoluteFilePath()
                                : QFileInfo(filePath).canonicalFilePath();
    const QByteArray bytes = file.readAll();
    const bool binary = looksBinary(bytes);
    // an .abs file is shown decoded, with its hex dump behind the Raw button
    QString decoded;
    if (isAbsFile(absPath)) {
        decoded = absDecodedText(absPath, bytes.size(),
                                 m_deviceLib.libraryPath().isEmpty() ? ToolPaths::activeDeviceLibrary()
                                                                     : m_deviceLib.libraryPath());
    }
    const QString text = (binary || !decoded.isEmpty())
                             ? hexDumpText(absPath, bytes)
                             : ErrorCatalog::normalizeConsoleText(QString::fromLatin1(bytes));
    // binary files are always read-only, so the hex view is never saved
    const bool companion = binary || !decoded.isEmpty() || isCompanionOutputExtension(absPath);

    if (CodeEditor *existing = editorForPath(absPath)) {
        const int idx = m_tabWidget->indexOf(existing);
        if (!decoded.isEmpty()) {
            existing->setAlternateViews(decoded, text);
        } else if (companion || !existing->document()->isModified()) {
            if (existing->toPlainText() != text) existing->setPlainText(text);
            existing->setLineEnding(LineEndings::detect(bytes));
            existing->document()->setModified(false);
        }
        updateTabTitle(idx);
        if (activateTab) {
            m_tabWidget->setCurrentIndex(idx);
        }
        applyDiagnosticsToEditors();
        updateCompanionSidebar();
        return true;
    }

    auto *editor = new CodeEditor(m_tabWidget);
    editor->setFilePath(absPath);
    editor->setCompanionOutput(companion);
    editor->setLineEnding(LineEndings::detect(bytes));
    if (!decoded.isEmpty()) {
        editor->setAlternateViews(decoded, text);
    } else {
        editor->setPlainText(text);
    }
    editor->document()->setModified(false);

    connect(editor->document(), &QTextDocument::modificationChanged, this, [this, editor](bool) {
        const int idx = m_tabWidget->indexOf(editor);
        if (idx >= 0) {
            updateTabTitle(idx);
            updateWindowTitleAndStatus();
        }
    });
    connect(editor, &CodeEditor::cursorPositionChanged, this, &MainWindow::updateWindowTitleAndStatus);
    connect(editor->document(), &QTextDocument::contentsChange, this,
            [this, editor](int, int removed, int added) {
        if (!removed && !added) return; // Syntax colors are not source edits.
        m_contextTimer->start();
        sourceEdited(editor);
    });

    const int newIdx = m_tabWidget->addTab(editor, QFileInfo(absPath).fileName());
    updateTabTitle(newIdx);
    if (activateTab) {
        m_tabWidget->setCurrentIndex(newIdx);
    }

    if (!companion) {
        addRecentFile(absPath);
    }
    applyDiagnosticsToEditors();
    updateCompanionSidebar();
    updateWindowTitleAndStatus();
    return true;
}

void MainWindow::createNewTabWithContent(const QString &titleHint,
                                         const QString &content,
                                         const QString &savePath) {
    if (!savePath.isEmpty() && ProjectAccess::ensureFile(savePath, this, nullptr, true, true)) {
        if (ProjectAccess::writeFile(savePath, LineEndings::encode(content, LineEndings::native()))) {
            openFile(savePath, true);
            return;
        }
    }

    auto *editor = new CodeEditor(m_tabWidget);
    editor->setCompanionOutput(false);
    editor->setHighlightLanguage(CuplHighlighter::Language::Pld);
    editor->setPlainText(content);
    editor->document()->setModified(true);
    editor->setProperty("untitledName", titleHint.isEmpty() ? QStringLiteral("Untitled.pld") : titleHint);

    connect(editor->document(), &QTextDocument::modificationChanged, this, [this, editor](bool) {
        const int idx = m_tabWidget->indexOf(editor);
        if (idx >= 0) {
            updateTabTitle(idx);
            updateWindowTitleAndStatus();
        }
    });
    connect(editor, &CodeEditor::cursorPositionChanged, this, &MainWindow::updateWindowTitleAndStatus);
    connect(editor->document(), &QTextDocument::contentsChange, this,
            [this, editor](int, int removed, int added) {
        if (!removed && !added) return; // Syntax colors are not source edits.
        m_contextTimer->start();
        sourceEdited(editor);
    });

    const int idx = m_tabWidget->addTab(editor, titleHint);
    updateTabTitle(idx);
    m_tabWidget->setCurrentIndex(idx);
    updateWindowTitleAndStatus();
}

void MainWindow::updateTabTitle(int index) {
    CodeEditor *ed = editorAt(index);
    if (!ed) {
        return;
    }
    QString base = ed->filePath().isEmpty()
                       ? ed->property("untitledName").toString()
                       : QFileInfo(ed->filePath()).fileName();
    if (base.isEmpty()) {
        base = QStringLiteral("Untitled.pld");
    }
    if (ed->isCompanionOutput()) {
        base += QStringLiteral(" [RO]");
    } else if (ed->document()->isModified()) {
        base += QStringLiteral(" *");
    }
    m_tabWidget->setTabText(index, base);
    m_tabWidget->setTabToolTip(index, ed->filePath().isEmpty() ? base : ed->filePath());
    auto *closeButton = qobject_cast<QToolButton *>(m_tabWidget->tabBar()->tabButton(index, QTabBar::RightSide));
    if (!closeButton) {
        closeButton = new QToolButton(m_tabWidget->tabBar());
        closeButton->setObjectName(QStringLiteral("TabCloseButton"));
        closeButton->setAutoRaise(true);
        closeButton->setIcon(fusecraftIcon(QStringLiteral("close")));
        closeButton->setIconSize(QSize(12, 12));
        closeButton->setFixedSize(22, 22);
        const QPointer<CodeEditor> editor = ed;
        connect(closeButton, &QToolButton::clicked, this, [this, editor] {
            if (editor) closeTabAt(m_tabWidget->indexOf(editor));
        });
        m_tabWidget->tabBar()->setTabButton(index, QTabBar::RightSide, closeButton);
    }
    closeButton->setToolTip(QStringLiteral("Close %1").arg(base));
    closeButton->setAccessibleName(closeButton->toolTip());
}

bool MainWindow::saveTab(int tabIndex, bool saveAs) {
    CodeEditor *ed = editorAt(tabIndex);
    if (!ed || ed->isCompanionOutput()) {
        return false;
    }

    QString targetPath = ed->filePath();
    if (saveAs || targetPath.isEmpty()) {
        QString defaultName = targetPath.isEmpty()
                                  ? ed->property("untitledName").toString()
                                  : targetPath;
        // A copy of an example shipped in the app is saved elsewhere.
        const QString examples = ToolPaths::findExamplesDir();
        if (!targetPath.isEmpty() && !examples.isEmpty() && ProjectAccess::containsPath(examples, targetPath))
            defaultName = QFileInfo(targetPath).fileName();
        targetPath = QFileDialog::getSaveFileName(
            this, QStringLiteral("Save CUPL File"), ProjectAccess::startPath(defaultName, documentFolder()),
            QStringLiteral("Logic Sources (*.pld *.PLD *.pds *.PDS *.abl *.ABL *.v *.sv *.vhd *.vhdl *.vh *.svh *.pins *.json *.si *.SI *.m *.mac);;All Files (*)"));
        if (targetPath.isEmpty()) {
            return false;
        }
        ProjectAccess::selectedSaveFile(targetPath);
        ProjectAccess::rememberFolder(targetPath);
    }

    if (!ProjectAccess::ensureFile(targetPath, this, nullptr, true, true)) return false;
    QString saveError;
    if (!ProjectAccess::writeFile(targetPath,
            LineEndings::encode(ed->toPlainText(), ed->lineEnding()), &saveError)) {
        QMessageBox::critical(this, QStringLiteral("Save Failed"), saveError);
        return false;
    }

    const QString canon = QFileInfo(targetPath).canonicalFilePath();
    ed->setFilePath(canon.isEmpty() ? targetPath : canon);
    ed->document()->setModified(false);
    updateTabTitle(tabIndex);
    addRecentFile(ed->filePath());
    updateCompanionSidebar();
    updateWindowTitleAndStatus();
    return true;
}

bool MainWindow::saveCurrentTab() {
    const int idx = m_tabWidget->currentIndex();
    return idx >= 0 ? saveTab(idx, false) : false;
}

bool MainWindow::maybeSaveAllBeforeClose() {
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        CodeEditor *ed = editorAt(i);
        if (!ed || ed->isCompanionOutput() || !ed->document()->isModified()) {
            continue;
        }
        m_tabWidget->setCurrentIndex(i);
        const QString name = m_tabWidget->tabText(i);
        const auto btn = QMessageBox::question(
            this, QStringLiteral("Unsaved Changes"),
            QStringLiteral("Save changes to '%1' before closing?").arg(name),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
            QMessageBox::Save);
        if (btn == QMessageBox::Cancel) {
            return false;
        }
        if (btn == QMessageBox::Save && !saveTab(i, false)) {
            return false;
        }
    }
    return true;
}

void MainWindow::closeEvent(QCloseEvent *event) {
    if (!maybeSaveAllBeforeClose()) {
        event->ignore();
        return;
    }
    // Closing the main window quits the application: the waveform windows
    // close first, each asking to save its changes.
    QList<QPointer<WaveformWindow>> waveforms;
    for (WaveformWindow *w : WaveformWindow::windows()) waveforms.append(w);
    for (const QPointer<WaveformWindow> &w : waveforms) {
        if (w && !w->close()) {
            event->ignore();
            return;
        }
    }
    QSettings settings;
    settings.setValue(QStringLiteral("ui/geometry"), saveGeometry());
    settings.setValue(QStringLiteral("ui/workspaceState"), saveState());
    event->accept();
}

void MainWindow::closeTabAt(int index) {
    CodeEditor *ed = editorAt(index);
    if (!ed) {
        return;
    }
    if (!ed->isCompanionOutput() && ed->document()->isModified()) {
        const auto btn = QMessageBox::question(
            this, QStringLiteral("Unsaved Changes"),
            QStringLiteral("Save changes to '%1'?").arg(m_tabWidget->tabText(index)),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
            QMessageBox::Save);
        if (btn == QMessageBox::Cancel) {
            return;
        }
        if (btn == QMessageBox::Save && !saveTab(index, false)) {
            return;
        }
    }
    QWidget *w = m_tabWidget->widget(index);
    m_tabWidget->removeTab(index);
    w->deleteLater();
    updateCompanionSidebar();
    updateWindowTitleAndStatus();
}

void MainWindow::actionCloseCurrentTab() {
    if (m_tabWidget->currentIndex() >= 0) {
        closeTabAt(m_tabWidget->currentIndex());
    }
}

void MainWindow::actionNewEmptyPld() {
    NewDesignSpec s;
    createNewTabWithContent(QStringLiteral("Untitled.pld"), NewDesignDialog::generatePldTemplate(s));
}

void MainWindow::actionNewSimulationWizard() {
    QString pldText;
    QString suggestedSi;

    const QString pldPath = activeDesignPldPath();
    if (!pldPath.isEmpty()) {
        if (CodeEditor *pldEd = editorForPath(pldPath)) {
            pldText = pldEd->toPlainText();
        } else {
            QFile f(pldPath);
            if (f.open(QIODevice::ReadOnly)) {
                pldText = QString::fromLatin1(f.readAll());
            }
        }
        const QFileInfo fi(pldPath);
        suggestedSi = QDir(fi.absolutePath()).filePath(fi.completeBaseName() + QStringLiteral(".si"));
    } else if (CodeEditor *cur = currentEditor()) {
        pldText = cur->toPlainText();
    }

    QHash<QString, QString> signalLabels;
    if (VerilogProject::isTranslated(pldPath)) {
        // The pins of a PALASM or ABEL-HDL design are those of its CUPL translation.
        QFile generated(VerilogProject::cuplText(pldPath));
        if (!generated.open(QIODevice::ReadOnly)) {
            QMessageBox::information(this, QStringLiteral("New Simulation"),
                QStringLiteral("Compile the %1 design first to create its simulation signal names.")
                    .arg(VerilogProject::translatedLanguage(pldPath)));
            return;
        }
        pldText = QString::fromLatin1(generated.readAll());
    } else if (VerilogProject::isSource(pldPath)) {
        QFile generated(VerilogProject::companion(pldPath, QStringLiteral("synth")));
        if (!generated.open(QIODevice::ReadOnly)) {
            QMessageBox::information(this, QStringLiteral("New Simulation"),
                QStringLiteral("Compile the RTL design first to create its simulation signal names."));
            return;
        }
        pldText = QString::fromUtf8(generated.readAll());
        QFile mapFile(VerilogProject::companion(pldPath, QStringLiteral("rtlmap")));
        if (mapFile.open(QIODevice::ReadOnly) && mapFile.size() <= 4 * 1024 * 1024) {
            const auto mapping = QJsonDocument::fromJson(mapFile.readAll()).object();
            if (mapping.value(QStringLiteral("device")).toString().compare(designDevice(pldPath), Qt::CaseInsensitive) == 0) {
                for (const auto &entry : mapping.value(QStringLiteral("signals")).toArray()) {
                    const auto mapped = entry.toObject();
                    const QString symbol = mapped.value(QStringLiteral("symbol")).toString();
                    const QString name = mapped.value(QStringLiteral("name")).toString();
                    if (!symbol.isEmpty() && !name.isEmpty()) signalLabels.insert(symbol.toLower(), name);
                }
            }
        }
    }
    NewSimDialog dlg(pldText, suggestedSi, this, signalLabels);
    if (dlg.exec() != QDialog::Accepted) {
        return;
    }
    // The file field only suggests where to save: the Save panel confirms
    // a file that is not in a folder the app may write.  Cancelled, the
    // vectors open unsaved.
    QString siPath = dlg.siFilePath();
    if (!siPath.isEmpty()) {
        siPath = ProjectAccess::saveLocation(this, QStringLiteral("Save Simulation (.SI) File"), siPath,
                                             dlg.chosenSiFilePath(), documentFolder(),
                                             QStringLiteral("CUPL Simulation Files (*.si *.SI);;All Files (*)"));
    }
    createNewTabWithContent(
        siPath.isEmpty() ? QStringLiteral("Untitled.si") : QFileInfo(siPath).fileName(),
        dlg.generatedSiText(),
        siPath);
}

void MainWindow::actionOpenFile() {
    QString startDir;
    if (CodeEditor *ed = currentEditor(); ed && !ed->filePath().isEmpty()) {
        startDir = QFileInfo(ed->filePath()).absolutePath();
    } else {
        startDir = ToolPaths::findExamplesDir();
    }

    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Open CUPL / Simulation File"), ProjectAccess::startFolder(startDir),
        QStringLiteral("Logic & Simulation Files (*.v *.sv *.vhd *.vhdl *.vh *.svh *.pins *.json *.pld *.PLD *.si *.SI *.vcd *.VCD *.m *.mac *.doc *.jed *.lst *.so *.pla *.abs *.sim);;All Files (*)"));
    if (!files.isEmpty()) ProjectAccess::rememberFolder(files.first());
    for (const QString &f : files) {
        openFile(f, true);
    }
}

void MainWindow::actionReloadFromDisk() {
    CodeEditor *ed = currentEditor();
    if (!ed || ed->filePath().isEmpty()) {
        return;
    }
    if (!ed->isCompanionOutput() && ed->document()->isModified()) {
        if (QMessageBox::question(this, QStringLiteral("Reload from Disk"),
                                  QStringLiteral("Discard unsaved edits and reload '%1' from disk?")
                                      .arg(QFileInfo(ed->filePath()).fileName())) != QMessageBox::Yes) {
            return;
        }
    }
    ed->document()->setModified(false);
    openFile(ed->filePath(), true);
}

void MainWindow::actionSave() {
    (void)saveCurrentTab(); // reports its own failure; nothing follows
}

void MainWindow::actionSaveAs() {
    const int idx = m_tabWidget->currentIndex();
    if (idx >= 0) {
        saveTab(idx, true);
    }
}

void MainWindow::actionSaveAll() {
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        CodeEditor *ed = editorAt(i);
        if (ed && !ed->isCompanionOutput() && ed->document()->isModified()) {
            saveTab(i, false);
        }
    }
}

void MainWindow::actionPrint() {
    CodeEditor *ed = currentEditor();
    if (!ed) {
        return;
    }
#ifdef FUSECRAFT_HAS_PRINTSUPPORT
    QPrinter printer(QPrinter::HighResolution);
    QPrintDialog dlg(&printer, this);
    if (dlg.exec() == QDialog::Accepted) {
        ed->print(&printer);
    }
#else
    QMessageBox::information(this, QStringLiteral("Print"),
                             QStringLiteral("Qt6::PrintSupport was not enabled in this build."));
#endif
}

void MainWindow::actionFind() {
    QString seed;
    if (auto *ed = currentEditor()) {
        seed = ed->textCursor().selectedText();
    }
    m_findDialog->focusFind(seed, false);
}

void MainWindow::actionReplace() {
    QString seed;
    if (auto *ed = currentEditor()) {
        seed = ed->textCursor().selectedText();
    }
    m_findDialog->focusFind(seed, true);
}

void MainWindow::actionGotoLine() {
    CodeEditor *ed = currentEditor();
    if (!ed) return;
    bool ok = false;
    const int curLine = ed->textCursor().blockNumber() + 1;
    const int line = QInputDialog::getInt(
        this, QStringLiteral("Go to Line"), QStringLiteral("Line number:"),
        curLine, 1, qMax(1, ed->blockCount()), 1, &ok);
    if (ok) {
        ed->gotoLineColumn(line, 1);
    }
}

void MainWindow::actionInsertConstruct() {
    CodeEditor *ed = currentEditor();
    if (!ed || ed->isReadOnly()) {
        return;
    }
    const QStringList items = {
        QStringLiteral("State Machine (SEQUENCED)"),
        QStringLiteral("Truth Table (TABLE)"),
        QStringLiteral("Macro Definition ($MACRO)"),
        QStringLiteral("Repeat Block ($REPEAT)")
    };
    bool ok = false;
    const QString choice = QInputDialog::getItem(
        this, QStringLiteral("Insert CUPL Construct"),
        QStringLiteral("Select template snippet:"), items, 0, false, &ok);
    if (!ok) return;

    QString snippet;
    if (choice.startsWith(QStringLiteral("State Machine"))) {
        snippet = QStringLiteral(
            "$define S0 'b'00\n"
            "$define S1 'b'01\n\n"
            "Sequenced state_field {\n"
            "    present S0  if go next S1;\n"
            "                default next S0;\n"
            "    present S1  next S0;\n"
            "}\n");
    } else if (choice.startsWith(QStringLiteral("Truth Table"))) {
        snippet = QStringLiteral(
            "Table in_field => out_field {\n"
            "    'b'00 => 'b'01;\n"
            "    'b'01 => 'b'10;\n"
            "    'b'10 => 'b'11;\n"
            "    'b'11 => 'b'00;\n"
            "}\n");
    } else if (choice.startsWith(QStringLiteral("Macro"))) {
        snippet = QStringLiteral(
            "$MACRO mux2 sel a b y\n"
            "y = (!sel & a) # (sel & b);\n"
            "$MEND\n"
            "/* usage: mux2( SEL, IN0, IN1, OUT ); */\n");
    } else {
        snippet = QStringLiteral(
            "$repeat i = [0..3]\n"
            "    out{i} = in{i};\n"
            "$repend\n");
    }
    ed->insertPlainText(snippet);
}

void MainWindow::actionTableEditor() {
    CodeEditor *ed = currentEditor();
    if (!ed || ed->isReadOnly()) {
        QMessageBox::information(this, QStringLiteral("Binary Table Editor"),
                                 QStringLiteral("Open an editable .PLD file to insert a truth table."));
        return;
    }
    TableEditorDialog dlg(this);
    if (dlg.exec() == QDialog::Accepted) {
        ed->insertPlainText(dlg.generatedTable());
    }
}

void MainWindow::runMacroDialog(int mode) {
    CodeEditor *ed = currentEditor();
    if (!ed || ed->isReadOnly()) {
        QMessageBox::information(this, QStringLiteral("CUPL Macros"),
                                 QStringLiteral("Open an editable .PLD file first."));
        return;
    }
    // An unsaved design has no folder: its macro library is placed with
    // the Save panel.
    const QString baseDir = ed->filePath().isEmpty() ? QString() : QFileInfo(ed->filePath()).absolutePath();
    MacroDialog dlg(static_cast<MacroDialog::Mode>(mode), ed->toPlainText(), baseDir, this);
    if (dlg.exec() == QDialog::Accepted) {
        const QString text = dlg.generatedText();
        if (!text.isEmpty()) {
            ed->insertPlainText(text);
        }
        if (!dlg.writtenLibraryPath().isEmpty()) {
            statusBar()->showMessage(QStringLiteral("Macro appended to %1").arg(dlg.writtenLibraryPath()), 5000);
        }
    }
}

QString MainWindow::extractPldDeviceMnemonic(const QString &text) const {
    static const QRegularExpression devRe(
        QStringLiteral("\\bdevice\\s+([A-Za-z0-9_+-]+)\\s*;"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = devRe.match(text);
    return m.hasMatch() ? m.captured(1).trimmed().toLower() : QString();
}

QString MainWindow::extractPldHeaderName(const QString &text) const {
    static const QRegularExpression nameRe(
        QStringLiteral("\\bname\\s+([^;\\r\\n]+)\\s*;"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = nameRe.match(text);
    return m.hasMatch() ? m.captured(1).trimmed() : QString();
}

bool MainWindow::updateActivePldDevice(const QString &mnemonic) {
    if (mnemonic.isEmpty()) {
        return false;
    }
    const QString design = activeDesignPldPath();
    if (VerilogProject::isSource(design)) {
        VerilogProject project;
        QString error;
        if (!VerilogProject::load(design, &project, &error)) return false;
        project.device = mnemonic;
        if (!project.save(design, &error)) {
            QMessageBox::warning(this, QStringLiteral("RTL Project"), error);
            return false;
        }
        m_sourceDeviceMnemonic = mnemonic;
        m_inspectorRevision = -1;
        updateWindowTitleAndStatus();
        return true;
    }
    if (VerilogProject::isTranslated(design)) return false;
    CodeEditor *targetEd = nullptr;
    if (CodeEditor *cur = currentEditor()) {
        if (!cur->isReadOnly() &&
            (cur->filePath().isEmpty() ||
             cur->filePath().endsWith(QStringLiteral(".pld"), Qt::CaseInsensitive) ||
             cur->filePath().endsWith(QStringLiteral(".si"), Qt::CaseInsensitive))) {
            targetEd = cur;
        }
    }
    if (!targetEd) {
        const QString pldPath = activeDesignPldPath();
        targetEd = editorForPath(pldPath);
    }
    if (!targetEd || targetEd->isReadOnly()) {
        return false;
    }

    const QString content = targetEd->toPlainText();
    static const QRegularExpression devStmtRe(
        QStringLiteral("(\\bDevice\\s+)([^;\\r\\n]+)(\\s*;)" ),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = devStmtRe.match(content);

    QTextCursor cur(targetEd->document());
    if (m.hasMatch()) {
        cur.setPosition(m.capturedStart(2));
        cur.setPosition(m.capturedEnd(2), QTextCursor::KeepAnchor);
        cur.insertText(mnemonic);
    } else {
        cur.movePosition(QTextCursor::Start);
        cur.insertText(QStringLiteral("Device   %1;\n").arg(mnemonic));
    }
    updateWindowTitleAndStatus();
    return true;
}

void MainWindow::actionSelectDevice() {
    const QString design = activeDesignPldPath();
    const bool verilog = VerilogProject::isSource(design);
    // A PALASM or ABEL-HDL source names its device in its own syntax; the
    // device chosen here is passed to the compiler, which then wins.
    const bool translated = VerilogProject::isTranslated(design);
    QString initialDev = verilog ? designDevice(design) : m_deviceOverride;
    if (translated && initialDev.isEmpty()) initialDev = designDevice(design);
    bool hasEditablePld = false;
    if (CodeEditor *ed = currentEditor()) {
        if (!ed->isReadOnly() && !verilog && !translated) {
            hasEditablePld = true;
            const QString inFile = extractPldDeviceMnemonic(ed->toPlainText());
            if (!inFile.isEmpty()) {
                initialDev = inFile;
            }
        }
    }
    if (initialDev.isEmpty()) {
        initialDev = QStringLiteral("g16v8a");
    }

    DeviceBrowserDialog dlg(&m_deviceLib, initialDev, hasEditablePld, this);
    if (dlg.exec() != QDialog::Accepted) {
        return;
    }

    if (!dlg.selectedLibraryPath().isEmpty()) {
        ToolPaths::setActiveDeviceLibrary(dlg.selectedLibraryPath());
    }
    if (verilog) {
        updateActivePldDevice(dlg.selectedMnemonic());
        m_deviceOverride.clear();
        updateWindowTitleAndStatus();
        return;
    }
    if (dlg.shouldUpdatePldHeader()) {
        updateActivePldDevice(dlg.selectedMnemonic());
    }
    if (dlg.shouldSetCompilerOverride()) {
        m_deviceOverride = dlg.selectedMnemonic();
    } else {
        m_deviceOverride.clear();
    }
    rememberProjectDeviceOverride();
    updateWindowTitleAndStatus();
}

void MainWindow::actionCompilerOptions() {
    CompilerOptionsDialog dlg(m_compilerOpts, this);
    if (dlg.exec() == QDialog::Accepted) {
        m_compilerOpts = dlg.options();
        m_compilerOpts.saveToSettings();
    }
}

void MainWindow::actionSimulatorOptions() {
    SimulatorOptionsDialog dlg(m_simulatorOpts, this);
    if (dlg.exec() == QDialog::Accepted) {
        m_simulatorOpts = dlg.options();
        m_simulatorOpts.saveToSettings();
    }
}

void MainWindow::actionEnvironmentPaths() {
    EnvironmentPathsDialog dlg(this);
    if (dlg.exec() == QDialog::Accepted) {
        ToolPaths::setCustomBinDir(dlg.customBinDir());
        if (!dlg.selectedLibraryPath().isEmpty()) {
            if (!ProjectAccess::ensureFile(dlg.selectedLibraryPath(), this)) return;
            ToolPaths::setActiveDeviceLibrary(dlg.selectedLibraryPath());
            m_deviceLib.loadLibrary(dlg.selectedLibraryPath());
            const QString cat = ToolPaths::findDeviceCategories();
            if (!cat.isEmpty()) m_deviceLib.loadCategories(cat);
        } else {
            // An empty field goes back to the library that comes with FuseCraft
            ToolPaths::setActiveDeviceLibrary(QString());
            const QString lib = ToolPaths::activeDeviceLibrary();
            if (!lib.isEmpty()) m_deviceLib.loadLibrary(lib);
        }
        updateWindowTitleAndStatus();
    }
}

QString MainWindow::activeDesignPldPath() const {
    if (!m_projectPld.isEmpty()) {
        return m_projectPld;
    }
    if (CodeEditor *cur = currentEditor()) {
        if (!cur->filePath().isEmpty()) {
            if (VerilogProject::isDesign(cur->filePath())) {
                return cur->filePath();
            }
            for (const QString &ext : {QStringLiteral("pld"), QStringLiteral("pds"), QStringLiteral("abl"), QStringLiteral("v"), QStringLiteral("sv"), QStringLiteral("vhd"), QStringLiteral("vhdl")}) {
                const QString sibling = findCompanionFile(cur->filePath(), ext);
                if (!sibling.isEmpty()) return sibling;
            }
        }
    }
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        CodeEditor *ed = editorAt(i);
        if (ed && VerilogProject::isDesign(ed->filePath())) {
            return ed->filePath();
        }
    }
    return QString();
}

QString MainWindow::activeDesignSiPath() const {
    if (!m_projectPld.isEmpty()) {
        return findCompanionFile(m_projectPld, QStringLiteral("si"));
    }
    if (CodeEditor *cur = currentEditor()) {
        if (!cur->filePath().isEmpty()) {
            if (cur->filePath().endsWith(QStringLiteral(".si"), Qt::CaseInsensitive)) {
                return cur->filePath();
            }
            const QString siblingSi = findCompanionFile(cur->filePath(), QStringLiteral("si"));
            if (!siblingSi.isEmpty()) {
                return siblingSi;
            }
        }
    }
    const QString pld = activeDesignPldPath();
    if (!pld.isEmpty()) {
        return findCompanionFile(pld, QStringLiteral("si"));
    }
    return QString();
}

QString MainWindow::findCompanionFile(const QString &baseSourcePath, const QString &extWithoutDot) const {
    if (baseSourcePath.isEmpty()) {
        return QString();
    }
    if (extWithoutDot == QStringLiteral("rtl.json")) {
        const QString path = VerilogProject::companion(baseSourcePath, extWithoutDot);
        return QFileInfo(path).isFile() ? path : QString();
    }
    const QFileInfo fi(baseSourcePath);
    const QDir dir = fi.dir();
    if (!dir.exists()) {
        return QString();
    }

    QStringList candidateStems;
    candidateStems.append(fi.completeBaseName());

    // Also check Header "Name <design>;" because CUPL names .jed after Header Name unless -n is passed
    if (CodeEditor *ed = editorForPath(baseSourcePath);
        ed && !VerilogProject::isSource(baseSourcePath) && !VerilogProject::isTranslated(baseSourcePath)) {
        const QString hdrName = extractPldHeaderName(ed->toPlainText());
        if (!hdrName.isEmpty() && !candidateStems.contains(hdrName, Qt::CaseInsensitive)) {
            candidateStems.append(hdrName);
        }
    } else if (fi.exists() && fi.suffix().compare(QStringLiteral("pld"), Qt::CaseInsensitive) == 0) {
        QFile f(baseSourcePath);
        if (f.open(QIODevice::ReadOnly)) {
            const QString hdrName = extractPldHeaderName(QString::fromLatin1(f.read(2048)));
            if (!hdrName.isEmpty() && !candidateStems.contains(hdrName, Qt::CaseInsensitive)) {
                candidateStems.append(hdrName);
            }
        }
    }

    QFileInfo bestMatch;
    const QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    for (const QFileInfo &entry : entries) {
        if (entry.suffix().compare(extWithoutDot, Qt::CaseInsensitive) != 0) {
            continue;
        }
        for (const QString &stem : candidateStems) {
            if (entry.completeBaseName().compare(stem, Qt::CaseInsensitive) == 0) {
                if (!bestMatch.exists() || entry.lastModified() >= bestMatch.lastModified()) {
                    bestMatch = entry;
                }
            }
        }
    }
    return bestMatch.exists() ? bestMatch.canonicalFilePath() : QString();
}

bool MainWindow::ensureActiveSourceSaved(const QStringList &allowedExts, QString *resolvedPathOut) {
    CodeEditor *cur = currentEditor();
    if (cur && !cur->isCompanionOutput()) {
        if (cur->filePath().isEmpty()) {
            if (!saveCurrentTab()) {
                return false;
            }
        } else if (cur->document()->isModified()) {
            if (!saveCurrentTab()) {
                return false;
            }
        }
    }

    for (const QString &ext : allowedExts) {
        if (ext == QStringLiteral("pld")) {
            const QString pld = activeDesignPldPath();
            if (!pld.isEmpty()) {
                if (CodeEditor *pldEd = editorForPath(pld)) {
                    if (pldEd->document()->isModified()) {
                        if (!saveTab(m_tabWidget->indexOf(pldEd), false)) return false;
                    }
                }
                *resolvedPathOut = pld;
                return true;
            }
        } else if (ext == QStringLiteral("si")) {
            const QString si = activeDesignSiPath();
            if (!si.isEmpty()) {
                if (CodeEditor *siEd = editorForPath(si)) {
                    if (siEd->document()->isModified()) {
                        saveTab(m_tabWidget->indexOf(siEd), false);
                    }
                }
                *resolvedPathOut = si;
                return true;
            }
        }
    }
    return false;
}

void MainWindow::startCompile(bool deviceIndependent) {
    if (m_timingRunner->isRunning()) {
        if (m_activeJob == JobKind::CompileThenSimulate) m_activeJob = JobKind::None;
        QMessageBox::information(this, QStringLiteral("Tool Busy"),
                                 QStringLiteral("A timing simulation is already running."));
        return;
    }
    if (!confirmCompileTarget()) {
        if (m_activeJob == JobKind::CompileThenSimulate) {
            m_activeJob = JobKind::None;
        }
        return;
    }
    QString pldPath;
    if (!ensureActiveSourceSaved({QStringLiteral("pld")}, &pldPath)) {
        QMessageBox::information(this, QStringLiteral("No Design Open"),
                                 QStringLiteral("Open or save a CUPL, Verilog or VHDL design before compiling."));
        return;
    }

    const QString cuplExe = ToolPaths::findExecutable(QStringLiteral("cupl"));
    if (cuplExe.isEmpty()) {
        m_lastRunOk = false;
        m_lastExitCode = 127;
        m_buildLogEdit->appendPlainText(QStringLiteral("[ERROR] Could not find sibling 'cupl' executable."));
        m_bottomTabs->setCurrentWidget(m_buildLogEdit);
        m_bottomDock->show();
        setWorkspaceState(QStringLiteral("Tool unavailable"), QStringLiteral("error"));
        return;
    }

    QStringList args = m_compilerOpts.buildFlagArgs(deviceIndependent);
    const QString libPath = m_deviceLib.libraryPath().isEmpty()
                                ? ToolPaths::activeDeviceLibrary()
                                : m_deviceLib.libraryPath();
    if (!libPath.isEmpty()) {
        args << QStringLiteral("-u") << libPath;
    }
    VerilogProject project;
    const bool verilog = VerilogProject::isSource(pldPath);
    if (verilog) {
        if (!prepareVerilogProject(pldPath, &project)) {
            m_activeJob = JobKind::None;
            return;
        }
        args << project.arguments(pldPath);
    }
    if (deviceIndependent) {
        args << QStringLiteral("virtual");
    } else if (verilog) {
        args << project.device;
    } else if (!m_deviceOverride.isEmpty()) {
        args << m_deviceOverride;
    }
    args << QFileInfo(pldPath).fileName();

    m_activeJobDeviceIndependent = deviceIndependent;
    const JobKind kind = (m_activeJob == JobKind::CompileThenSimulate)
                             ? JobKind::CompileThenSimulate
                             : JobKind::Compile;
    runToolCommand(kind, cuplExe, args, QFileInfo(pldPath).absolutePath(), pldPath);
}

void MainWindow::startSimulate(bool deviceIndependent) {
    QString siPath;
    if (!ensureActiveSourceSaved({QStringLiteral("si")}, &siPath)) {
        QMessageBox::information(
            this, QStringLiteral("No .SI Simulation File Found"),
            QStringLiteral("No companion .SI file found for this design.\nUse File -> New Simulation (.SI)... to scaffold one."));
        return;
    }

    const QString csimExe = ToolPaths::findExecutable(QStringLiteral("csim"));
    if (csimExe.isEmpty()) {
        m_lastRunOk = false;
        m_lastExitCode = 127;
        m_buildLogEdit->appendPlainText(QStringLiteral("[ERROR] Could not find sibling 'csim' executable."));
        m_bottomTabs->setCurrentWidget(m_buildLogEdit);
        m_bottomDock->show();
        setWorkspaceState(QStringLiteral("Tool unavailable"), QStringLiteral("error"));
        return;
    }

    QStringList args = m_simulatorOpts.buildFlagArgs(deviceIndependent);
    const QString libPath = m_deviceLib.libraryPath().isEmpty()
                                ? ToolPaths::activeDeviceLibrary()
                                : m_deviceLib.libraryPath();
    if (!libPath.isEmpty()) {
        args << QStringLiteral("-u") << libPath;
    }
    if (deviceIndependent) {
        args << QStringLiteral("virtual");
    } else if (!m_deviceOverride.isEmpty()) {
        args << m_deviceOverride;
    }
    // Pass design stem so both csima and vsima resolve <stem>.abs and <stem>.si cleanly
    args << QFileInfo(siPath).completeBaseName();

    m_activeJobDeviceIndependent = deviceIndependent;
    runToolCommand(JobKind::Simulate, csimExe, args, QFileInfo(siPath).absolutePath(), siPath);
}

void MainWindow::runToolCommand(JobKind kind,
                                const QString &program,
                                const QStringList &args,
                                const QString &workingDir,
                                const QString &primarySourcePath) {
    if (m_process->state() != QProcess::NotRunning || m_timingRunner->isRunning()) {
        QMessageBox::information(this, QStringLiteral("Tool Busy"),
                                 QStringLiteral("A compiler/simulator process is already running."));
        return;
    }

    if (!workingDir.isEmpty() && !ProjectAccess::ensureDirectory(workingDir, this)) {
        m_lastRunOk = false;
        m_lastExitCode = -1;
        return;
    }
    updateWindowTitleAndStatus();
    m_jobWorkspaceGeneration = m_workspaceGeneration;
    m_workspaceEdited = false;
    m_activeJob = kind;
    m_activeJobSourcePath = primarySourcePath;
    m_accumulatedOutput.clear();
    m_diagnostics.clear();
    m_diagTree->clear();
    m_errorExplainBrowser->clear();
    m_explainPane->hide();
    m_bottomTabs->setTabText(0, QStringLiteral("Diagnostics (0)"));
    m_bottomTabs->setCurrentWidget(m_buildLogEdit);
    m_outputAutoShown = !m_bottomDock->isVisible();
    m_bottomDock->show();
    resizeDocks({m_bottomDock}, {190}, Qt::Vertical);
    setWorkspaceState(kind == JobKind::Simulate ? QStringLiteral("Simulating…")
                      : (kind == JobKind::Compile || kind == JobKind::CompileThenSimulate)
                          ? QStringLiteral("Building…") : QStringLiteral("Running…"),
                      QStringLiteral("running"));

    m_buildLogEdit->clear();
    m_buildLogEdit->appendPlainText(
        QStringLiteral("=== [%1] Running: %2 %3\n=== Working Dir: %4\n")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")),
                 program,
                 args.join(QLatin1Char(' ')),
                 workingDir));

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    const QString libPath = m_deviceLib.libraryPath().isEmpty()
                                ? ToolPaths::activeDeviceLibrary()
                                : m_deviceLib.libraryPath();
    if (!libPath.isEmpty()) {
        env.insert(QStringLiteral("LIBCUPL"), libPath);
    }
    QString accessError;
    if (!ProjectAccess::prepareChild(env, &accessError)) {
        m_lastRunOk = false;
        m_lastExitCode = -1;
        m_buildLogEdit->appendPlainText(QStringLiteral("[ERROR] %1").arg(accessError));
        setWorkspaceState(QStringLiteral("Could not start"), QStringLiteral("error"));
        return;
    }
    m_process->setProcessEnvironment(env);
    if (!workingDir.isEmpty()) {
        m_process->setWorkingDirectory(workingDir);
    }

    m_jobTimer.start();
    m_process->start(program, args);
}

void MainWindow::onProcessReadyRead() {
    const QByteArray bytes = m_process->readAllStandardOutput();
    if (bytes.isEmpty()) {
        return;
    }
    const QString chunk = ErrorCatalog::normalizeConsoleText(QString::fromLatin1(bytes));
    m_accumulatedOutput.append(chunk);
    m_buildLogEdit->moveCursor(QTextCursor::End);
    m_buildLogEdit->insertPlainText(chunk);
    m_buildLogEdit->moveCursor(QTextCursor::End);
}

void MainWindow::onProcessError(QProcess::ProcessError error) {
    setWorkspaceState(QStringLiteral("Process failed"), QStringLiteral("error"));
    m_lastRunOk = false;
    m_lastExitCode = -1;
    m_buildLogEdit->appendPlainText(
        QStringLiteral("\n[PROCESS ERROR %1] %2\n").arg(static_cast<int>(error)).arg(m_process->errorString()));
}

void MainWindow::onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus) {
    onProcessReadyRead();

    const qint64 elapsedMs = m_jobTimer.elapsed();
    const JobKind finishedJob = m_activeJob;
    m_activeJob = JobKind::None;

    m_lastExitCode = (exitStatus == QProcess::NormalExit) ? exitCode : -1;
    m_buildLogEdit->appendPlainText(
        QStringLiteral("\n=== Process exited with code %1 (%2 ms) ===").arg(m_lastExitCode).arg(elapsedMs));
    if (finishedJob == JobKind::UserTool) {
        finishUserTool(exitCode, exitStatus);
        return;
    }

    QString sourceText;
    if (!m_activeJobSourcePath.isEmpty()) {
        if (CodeEditor *srcEd = editorForPath(m_activeJobSourcePath)) {
            sourceText = srcEd->toPlainText();
        } else {
            QFile sf(m_activeJobSourcePath);
            if (sf.open(QIODevice::ReadOnly)) {
                sourceText = QString::fromLatin1(sf.readAll());
            }
        }
    }

    QString lstOrSo;
    if (finishedJob == JobKind::Compile || finishedJob == JobKind::CompileThenSimulate) {
        lstOrSo = findCompanionFile(m_activeJobSourcePath, QStringLiteral("lst"));
    } else if (finishedJob == JobKind::Simulate) {
        lstOrSo = findCompanionFile(m_activeJobSourcePath, QStringLiteral("so"));
    }

    QString diagnosticSource = m_activeJobSourcePath;
    // The later phases report lines of the CUPL text cupl wrote for an RTL,
    // ABEL-HDL or PALASM source; front-end messages name the source itself.
    if (VerilogProject::isSource(diagnosticSource) || VerilogProject::isTranslated(diagnosticSource)) {
        diagnosticSource = VerilogProject::cuplText(diagnosticSource);
        QFile synthesized(diagnosticSource);
        sourceText = synthesized.open(QIODevice::ReadOnly)
            ? QString::fromUtf8(synthesized.readAll()) : QString();
    }
    m_diagnostics = m_errorCatalog.parseToolOutput(
        m_accumulatedOutput, diagnosticSource, sourceText, lstOrSo);

    int errOrFatalCount = 0;
    for (const DiagnosticItem &d : m_diagnostics) {
        if (d.severity != QStringLiteral("Warning")) {
            ++errOrFatalCount;
        }
    }
    m_lastRunOk = (m_lastExitCode == 0 && errOrFatalCount == 0);

    // Populate Diagnostics tree
    m_diagTree->clear();
    for (int i = 0; i < m_diagnostics.size(); ++i) {
        const DiagnosticItem &d = m_diagnostics.at(i);
        auto *item = new QTreeWidgetItem(m_diagTree);
        item->setText(0, d.severity);
        item->setText(1, QStringLiteral("[%1]").arg(d.code));
        item->setText(2, d.filePath.isEmpty() ? QString() : QFileInfo(d.filePath).fileName());
        item->setText(3, d.line > 0 ? QString::number(d.line)
                                    : (d.vectorNumber > 0 ? QStringLiteral("Vec %1").arg(d.vectorNumber)
                                                          : QStringLiteral("-")));
        item->setText(4, d.message);
        item->setData(0, Qt::UserRole, i);

        if (d.severity == QStringLiteral("Fatal") || d.severity == QStringLiteral("Error")) {
            item->setForeground(0, QColor(210, 45, 55));
        } else {
            item->setForeground(0, QColor(195, 132, 0));
        }
    }
    m_bottomTabs->setTabText(0, QStringLiteral("Diagnostics (%1)").arg(m_diagnostics.size()));
    applyDiagnosticsToEditors();

    if (!m_diagnostics.isEmpty()) {
        m_bottomTabs->setCurrentIndex(0);
        m_diagTree->setCurrentItem(m_diagTree->topLevelItem(0));
        showErrorExplanation(m_diagnostics.first());
    }

    const QString completed = finishedJob == JobKind::Simulate ? QStringLiteral("Simulation passed")
        : finishedJob == JobKind::CbldToc ? QStringLiteral("Library listed")
        : finishedJob == JobKind::Backpin ? QStringLiteral("Pin placement complete")
        : QStringLiteral("Build complete");
    finishWorkspaceState(m_lastRunOk ? completed : QStringLiteral("Needs attention"),
                      m_lastRunOk ? (m_diagnostics.isEmpty() ? QStringLiteral("success")
                                                           : QStringLiteral("warning"))
                                  : QStringLiteral("error"));
    const bool buildOrSimulation = finishedJob == JobKind::Compile ||
        finishedJob == JobKind::CompileThenSimulate || finishedJob == JobKind::Simulate;
    if (buildOrSimulation && m_lastRunOk && m_diagnostics.isEmpty() && m_outputAutoShown)
        m_bottomDock->hide();

    // Refresh or auto-load companion tabs
    if (finishedJob == JobKind::Compile || finishedJob == JobKind::CompileThenSimulate) {
        refreshCompanionTabs(m_activeJobSourcePath, true);
        if (finishedJob == JobKind::CompileThenSimulate && m_lastRunOk) {
            if (m_jobWorkspaceGeneration == m_workspaceGeneration) {
                startSimulate(m_activeJobDeviceIndependent);
                return;
            }
            m_buildLogEdit->appendPlainText(QStringLiteral(
                "Source or target changed during compilation. Rebuild before simulating."));
        }
    } else if (finishedJob == JobKind::Simulate) {
        refreshCompanionTabs(m_activeJobSourcePath, true);
        if (m_lastRunOk && m_simulatorOpts.showWaveformsAfterSimulating) {
            actionShowWaveforms();
        }
    } else if (finishedJob == JobKind::Backpin) {
        finishBackpin();
    }

    statusBar()->showMessage(
        m_lastRunOk ? QStringLiteral("Completed successfully (%1 ms).").arg(elapsedMs)
                    : QStringLiteral("Finished with errors (exit code %1).").arg(m_lastExitCode),
        5000);
    updateCompanionSidebar();
}

bool MainWindow::waitForActiveProcess(int timeoutMs) {
    if ((!m_process || m_process->state() == QProcess::NotRunning) && !m_timingRunner->isRunning()) {
        return true;
    }
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    connect(m_process, &QProcess::finished, &loop, &QEventLoop::quit);
    connect(m_timingRunner, &TimingSimulationRunner::finished, &loop, &QEventLoop::quit);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(timeoutMs);
    loop.exec();
    return m_process->state() == QProcess::NotRunning && !m_timingRunner->isRunning();
}

QString MainWindow::buildLogText() const {
    return m_buildLogEdit ? m_buildLogEdit->toPlainText() : QString();
}

void MainWindow::refreshCompanionTabs(const QString &designSourcePath, bool autoOpenGenerated) {
    if (designSourcePath.isEmpty()) {
        return;
    }
    CodeEditor *previouslyActive = currentEditor();

    const QStringList companionExts = {
        QStringLiteral("doc"),
        QStringLiteral("jed"),
        QStringLiteral("lst"),
        QStringLiteral("abs"),
        QStringLiteral("sim"),
        QStringLiteral("pla"),
        QStringLiteral("so"),
        QStringLiteral("synth"),
        QStringLiteral("rtlmap")
    };

    for (const QString &ext : companionExts) {
        const QString found = findCompanionFile(designSourcePath, ext);
        if (found.isEmpty()) {
            continue;
        }
        if ((autoOpenGenerated || editorForPath(found) != nullptr) &&
            ProjectAccess::ensureFile(found, this, nullptr, false)) {
            openFile(found, false);
        }
    }

    if (previouslyActive) {
        const int idx = m_tabWidget->indexOf(previouslyActive);
        if (idx >= 0) {
            m_tabWidget->setCurrentIndex(idx);
        }
    }
    updateCompanionSidebar();
    if (VerilogProject::isSource(designSourcePath) || VerilogProject::isTranslated(designSourcePath)) {
        m_inspectorRevision = -1;
        updateWindowTitleAndStatus();
    }
    refreshTimingWorkbench();
}

void MainWindow::updateCompanionSidebar() {
    const bool generatedExpanded = m_companionTree->topLevelItemCount() < 2 ||
        m_companionTree->topLevelItem(1)->isExpanded();
    m_companionTree->clear();
    const QString base = !activeDesignPldPath().isEmpty()
                             ? activeDesignPldPath()
                             : activeDesignSiPath();
    if (base.isEmpty()) return;

    auto *sources = new QTreeWidgetItem(m_companionTree, {QStringLiteral("Sources")});
    auto *generated = new QTreeWidgetItem(m_companionTree, {QStringLiteral("Generated")});
    for (auto *group : {sources, generated}) {
        QFont font = m_companionTree->font();
        font.setWeight(QFont::DemiBold);
        group->setFont(0, font);
        group->setFlags(Qt::ItemIsEnabled);
        group->setFirstColumnSpanned(true);
    }
    struct CompanionRole { QString ext; QString role; };
    const QList<CompanionRole> specs = {
        {QStringLiteral("pld"), VerilogProject::isGalasm(base)
            ? QStringLiteral("GALasm source") : QStringLiteral("CUPL source")},
        {QStringLiteral("pds"), QStringLiteral("PALASM source")},
        {QStringLiteral("abl"), QStringLiteral("ABEL-HDL source")},
        {QStringLiteral("cupl"), VerilogProject::isGalasm(base)
            ? QStringLiteral("CUPL source translated from GALasm")
            : QStringLiteral("CUPL source translated from PALASM")},
        {QStringLiteral("v"), QStringLiteral("Verilog source")},
        {QStringLiteral("sv"), QStringLiteral("SystemVerilog source")},
        {QStringLiteral("vhd"), QStringLiteral("VHDL source")},
        {QStringLiteral("vhdl"), QStringLiteral("VHDL source")},
        {QStringLiteral("synth"), VerilogProject::isAbel(base)
            ? QStringLiteral("CUPL source translated from ABEL-HDL") : QStringLiteral("Synthesized equations")},
        {QStringLiteral("rtlmap"), QStringLiteral("RTL signal map")},
        {QStringLiteral("si"),  QStringLiteral("Simulation vectors")},
        {QStringLiteral("doc"), QStringLiteral("Equations and documentation")},
        {QStringLiteral("jed"), QStringLiteral("JEDEC fuse map")},
        {QStringLiteral("lst"), QStringLiteral("Compiler listing")},
        {QStringLiteral("abs"), QStringLiteral("Compiled design")},
        {QStringLiteral("sim"), QStringLiteral("Simulator equations")},
        {QStringLiteral("pla"), QStringLiteral("Berkeley PLA")},
        {QStringLiteral("so"),  QStringLiteral("Simulation listing")},
        {QStringLiteral("wo"),  QStringLiteral("Waveforms")},
        {QStringLiteral("fit"), QStringLiteral("Fitter report and timing")},
        {QStringLiteral("tal"), QStringLiteral("Timing report")}
    };
    for (const CompanionRole &spec : specs) {
        const QString found = findCompanionFile(base, spec.ext);
        if (found.isEmpty()) continue;
        const bool source = (VerilogProject::isDesign(found) && !isCompanionOutputExtension(found)) ||
                            spec.ext == QStringLiteral("si");
        auto *item = new QTreeWidgetItem(source ? sources : generated);
        const QFileInfo info(found);
        item->setText(0, info.fileName());
        item->setText(1, spec.role);
        item->setText(2, QStringLiteral("%1 B").arg(info.size()));
        item->setData(0, Qt::UserRole, found);
        item->setToolTip(0, QStringLiteral("%1\n%2\n%3 bytes").arg(spec.role, found).arg(info.size()));
        item->setIcon(0, fusecraftIcon(source ? (spec.ext == QStringLiteral("si")
                                               ? QStringLiteral("new-si") : QStringLiteral("new"))
                                           : (spec.ext == QStringLiteral("wo")
                                               ? QStringLiteral("waveforms") : QStringLiteral("document"))));
        if (CodeEditor *editor = currentEditor()) {
            if (editor->filePath() == found) m_companionTree->setCurrentItem(item);
        }
    }
    if (VerilogProject::isSource(base)) {
        VerilogProject project;
        if (VerilogProject::load(base, &project)) {
            for (const QString &file : project.inputFiles(base)) {
                if (file == QFileInfo(base).absoluteFilePath() || !QFileInfo(file).isFile()) continue;
                auto *item = new QTreeWidgetItem(sources, {QFileInfo(file).fileName(),
                    VerilogProject::isVhdl(file) ? QStringLiteral("VHDL source") :
                    VerilogProject::isSource(file) ? QStringLiteral("Verilog source") : QStringLiteral("Project settings / constraints")});
                item->setData(0, Qt::UserRole, file);
                item->setToolTip(0, file);
            }
        }
    }
    sources->setExpanded(true);
    generated->setExpanded(generatedExpanded);
    if (generated->childCount() == 0) {
        auto *empty = new QTreeWidgetItem(generated, {QStringLiteral("Build to generate outputs")});
        empty->setFlags(Qt::ItemIsEnabled);
        empty->setForeground(0, palette().color(QPalette::Disabled, QPalette::Text));
    }
}

void MainWindow::onCompanionItemDoubleClicked(QTreeWidgetItem *item, int /*column*/) {
    if (!item) return;
    const QString path = item->data(0, Qt::UserRole).toString();
    if (path.isEmpty()) {
        return;
    }
    openFile(path, true);
}

void MainWindow::applyDiagnosticsToEditors() {
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        if (CodeEditor *ed = editorAt(i)) {
            ed->clearDiagnostics();
        }
    }

    QHash<CodeEditor *, QSet<int>> errsByEd;
    QHash<CodeEditor *, QSet<int>> warnsByEd;
    for (const DiagnosticItem &d : m_diagnostics) {
        if (d.line <= 0 || d.filePath.isEmpty()) {
            continue;
        }
        if (CodeEditor *ed = editorForPath(d.filePath)) {
            if (d.severity == QStringLiteral("Warning")) {
                warnsByEd[ed].insert(d.line);
            } else {
                errsByEd[ed].insert(d.line);
            }
        }
    }

    for (int i = 0; i < m_tabWidget->count(); ++i) {
        if (CodeEditor *ed = editorAt(i)) {
            if (errsByEd.contains(ed) || warnsByEd.contains(ed)) {
                ed->setDiagnosticLines(errsByEd.value(ed), warnsByEd.value(ed));
            }
        }
    }
}

void MainWindow::showErrorExplanation(const DiagnosticItem &diag) {
    m_explainPane->show();
    const CuplErrorEntry entry = m_errorCatalog.lookup(diag.lookupCode);
    if (entry.isValid()) {
        m_errorExplainBrowser->setHtml(QStringLiteral(
            "<h4 style='margin:2px 0;'>[%1] %2</h4>"
            "<p style='margin:2px 0;'><b>Severity:</b> %3 &nbsp;|&nbsp; <b>Module:</b> %4</p>"
            "<p style='margin:4px 0;'><b>Reported:</b> <code>%5</code></p>"
            "<hr/><p style='white-space:pre-wrap;margin-top:4px;'>%6</p>")
            .arg(entry.code.toHtmlEscaped(),
                 entry.summary.toHtmlEscaped(),
                 entry.severity.toHtmlEscaped(),
                 entry.moduleName.toHtmlEscaped(),
                 diag.message.toHtmlEscaped(),
                 entry.explanation.toHtmlEscaped()));
    } else {
        m_errorExplainBrowser->setHtml(QStringLiteral(
            "<h4>[%1] %2</h4><p>The error message catalog has no entry for code <code>%1</code>.</p>")
            .arg(diag.code.toHtmlEscaped(), diag.message.toHtmlEscaped()));
    }
}

void MainWindow::activateDiagnostic(int index) {
    if (index < 0 || index >= m_diagnostics.size()) {
        return;
    }
    const DiagnosticItem &diag = m_diagnostics.at(index);
    showErrorExplanation(diag);

    QString targetPath = diag.filePath;
    int targetLine = diag.line;

    if ((targetPath.isEmpty() || targetLine <= 0) && !m_activeJobSourcePath.isEmpty()) {
        const QString lst = findCompanionFile(m_activeJobSourcePath, QStringLiteral("lst"));
        if (!lst.isEmpty()) {
            QFile f(lst);
            if (f.open(QIODevice::ReadOnly)) {
                const QStringList lines = ErrorCatalog::normalizeConsoleText(QString::fromLatin1(f.readAll()))
                                              .split(QLatin1Char('\n'));
                const QString tag = QStringLiteral("[%1]").arg(diag.code);
                for (int i = 0; i < lines.size(); ++i) {
                    if (lines.at(i).contains(tag, Qt::CaseInsensitive)) {
                        targetPath = lst;
                        targetLine = i + 1;
                        break;
                    }
                }
            }
        }
    }

    if (!targetPath.isEmpty() && openFile(targetPath, true)) {
        if (CodeEditor *ed = editorForPath(targetPath)) {
            if (targetLine > 0) {
                ed->gotoLineColumn(targetLine, qMax(1, diag.column));
            }
        }
    }
}

void MainWindow::onDiagnosticItemClicked(QTreeWidgetItem *item, int /*column*/) {
    if (!item) return;
    activateDiagnostic(item->data(0, Qt::UserRole).toInt());
}

void MainWindow::onDiagnosticItemDoubleClicked(QTreeWidgetItem *item, int /*column*/) {
    if (!item) return;
    const int idx = item->data(0, Qt::UserRole).toInt();
    activateDiagnostic(idx);
    if (idx >= 0 && idx < m_diagnostics.size()) {
        ErrorViewerDialog dlg(&m_errorCatalog, m_diagnostics.at(idx).lookupCode, this);
        dlg.exec();
    }
}

void MainWindow::actionCompileDependent() {
    startCompile(false);
}

void MainWindow::actionCompileIndependent() {
    startCompile(true);
}

void MainWindow::actionSimulateDependent() {
    startSimulate(false);
}

void MainWindow::actionSimulateIndependent() {
    startSimulate(true);
}

void MainWindow::actionCompileAndSimulate() {
    m_activeJob = JobKind::CompileThenSimulate;
    startCompile(false);
}

QString MainWindow::designWaveformFile() const {
    const QString base = !activeDesignSiPath().isEmpty() ? activeDesignSiPath() : activeDesignPldPath();
    if (base.isEmpty()) return QString();
    const QString wo = findCompanionFile(base, QStringLiteral("wo"));
    return wo.isEmpty() ? findCompanionFile(base, QStringLiteral("si")) : wo;
}

bool MainWindow::openWaveforms(const QString &requested, QString *error) {
    if (error) error->clear();
    const QString path = requested.isEmpty() ? designWaveformFile() : requested;
    if (path.isEmpty()) {
        WaveformWindow *w = WaveformWindow::newWindow();
        w->raise();
        w->activateWindow();
        return true;
    }
    // A window that shows the file takes up what the simulator wrote since;
    // one with unsaved changes keeps them.
    if (WaveformWindow *w = WaveformWindow::windowFor(path); w && !w->hasUnsavedChanges()) {
        if (!w->openDocument(path, error)) return false;
    }
    if (!WaveformWindow::openInWindow(path, nullptr, error)) return false;
    statusBar()->showMessage(QStringLiteral("Waveforms of %1").arg(QFileInfo(path).fileName()), 4000);
    return true;
}

void MainWindow::actionShowWaveforms() {
    QString error;
    if (!openWaveforms(QString(), &error)) {
        QMessageBox::warning(this, QStringLiteral("Waveform Editor"),
                             error.isEmpty() ? QStringLiteral("The waveforms could not be opened.") : error);
    }
}

void MainWindow::startBackpin(const BackpinRequest &req) {
    const QString backpinExe = ToolPaths::findExecutable(QStringLiteral("backpin"));
    if (backpinExe.isEmpty()) {
        m_lastRunOk = false;
        m_lastExitCode = 127;
        m_buildLogEdit->appendPlainText(QStringLiteral("[ERROR] Could not find sibling 'backpin' binary."));
        m_bottomTabs->setCurrentWidget(m_buildLogEdit);
        m_bottomDock->show();
        setWorkspaceState(QStringLiteral("Tool unavailable"), QStringLiteral("error"));
        return;
    }

    // finishBackpin() checks backpin's result against this copy
    m_backpinSourceBefore.clear();
    m_backpinHaveSource = false;
    QFile before(req.sourcePldPath);
    if (before.open(QIODevice::ReadOnly)) {
        m_backpinSourceBefore = before.readAll();
        m_backpinHaveSource = true;
    }
    runToolCommand(JobKind::Backpin, backpinExe, req.buildArgs(),
                   QFileInfo(req.sourcePldPath).absolutePath(), req.sourcePldPath);
}

void MainWindow::actionRunBackpin() {
    QString pldPath;
    ensureActiveSourceSaved({QStringLiteral("pld")}, &pldPath);

    QString dev = m_deviceOverride;
    if (dev.isEmpty() && !pldPath.isEmpty()) {
        if (CodeEditor *ed = editorForPath(pldPath)) {
            dev = extractPldDeviceMnemonic(ed->toPlainText());
        }
    }

    BackpinDialog dlg(&m_deviceLib, pldPath, dev, this);
    if (dlg.exec() != QDialog::Accepted) {
        return;
    }

    if (ToolPaths::findExecutable(QStringLiteral("backpin")).isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("backpin Not Found"),
                             QStringLiteral("Could not find sibling 'backpin' binary."));
        return;
    }
    startBackpin(dlg.request());
}

void MainWindow::actionInspectLibraryToc() {
    const QString cbldExe = ToolPaths::findExecutable(QStringLiteral("cbld"));
    const QString libPath = m_deviceLib.libraryPath().isEmpty()
                                ? ToolPaths::activeDeviceLibrary()
                                : m_deviceLib.libraryPath();
    if (cbldExe.isEmpty() || libPath.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("cbld"),
                                 QStringLiteral("Ensure 'cbld' and a .dl device library are configured."));
        return;
    }
    // Listing writes no file; it runs in the temporary folder, not in the
    // process's current directory (the private container in the App Sandbox).
    runToolCommand(JobKind::CbldToc, cbldExe,
                   {QStringLiteral("-l"), QStringLiteral("-u"), libPath},
                   QDir::tempPath(), QString());
}

void MainWindow::actionErrorMessagesCatalog() {
    QString initialCode;
    if (QTreeWidgetItem *cur = m_diagTree->currentItem()) {
        const int idx = cur->data(0, Qt::UserRole).toInt();
        if (idx >= 0 && idx < m_diagnostics.size()) {
            initialCode = m_diagnostics.at(idx).lookupCode;
        }
    }
    ErrorViewerDialog dlg(&m_errorCatalog, initialCode, this);
    dlg.exec();
}

void MainWindow::actionAbout() {
    showAboutDialog(this);
}

void MainWindow::showAboutDialog(QWidget *parent) {
    AboutDialog dialog(
        QStringLiteral("FuseCraft"), QStringLiteral("fusecraft"),
        tr("Design, compile and simulate programmable logic."),
        tr("Logic design: write equations or HDL, assign pins, fit, "
           "simulate and generate JEDEC files."),
        QStringLiteral("<p><b>Active Library:</b> %1 (%2 devices)</p>")
            .arg(m_deviceLib.libraryPath().toHtmlEscaped(),
                 QString::number(m_deviceLib.devices().size())), parent);
    // Closing an informational dialog has no accepted/rejected action.
    (void)dialog.exec();
}

void MainWindow::onCurrentTabChanged(int /*index*/) {
    updateCompanionSidebar();
    updateWindowTitleAndStatus();
    refreshTimingWorkbench();
}

void MainWindow::updateWindowTitleAndStatus() {
    CodeEditor *ed = currentEditor();
    QString activeDev = m_deviceOverride;
    CodeEditor *source = editorForPath(activeDesignPldPath());
    if (!source && ed && !ed->isCompanionOutput()) source = ed;
    if (!source) m_sourceDeviceMnemonic.clear();
    else if (VerilogProject::isSource(source->filePath()) || VerilogProject::isTranslated(source->filePath()) ||
             source != m_inspectorEditor || source->document()->revision() != m_inspectorRevision)
        m_sourceDeviceMnemonic = VerilogProject::isSource(source->filePath()) ||
                                         VerilogProject::isTranslated(source->filePath())
            ? designDevice(source->filePath()) : extractPldDeviceMnemonic(source->toPlainText());
    if (activeDev.isEmpty()) activeDev = m_sourceDeviceMnemonic;

    if (ed) {
        const QString titleFile = ed->filePath().isEmpty()
                                      ? ed->property("untitledName").toString()
                                      : ed->filePath();
        setWindowTitle(QStringLiteral("%1%2%3 - FuseCraft")
                           .arg(titleFile, ed->document()->isModified() ? QStringLiteral(" *") : QString(),
                                m_projectPld.isEmpty() ? QString()
                                                       : QStringLiteral(" - Project %1").arg(projectName())));

        const QTextCursor c = ed->textCursor();
        m_statusCursorLabel->setText(
            QStringLiteral("Ln %1, Col %2%3")
                .arg(c.blockNumber() + 1)
                .arg(c.columnNumber() + 1)
                .arg(ed->isReadOnly() ? QStringLiteral(" [Read-Only]") : QString()));
    } else {
        setWindowTitle(m_projectPld.isEmpty()
                           ? QStringLiteral("FuseCraft")
                           : QStringLiteral("Project %1 - FuseCraft").arg(projectName()));
        m_statusCursorLabel->setText(QStringLiteral("No file open"));
    }

    m_statusProjectLabel->setText(m_projectPld.isEmpty() ? QStringLiteral("No project")
                                                         : QStringLiteral("Project: %1").arg(projectName()));
    m_statusProjectLabel->setToolTip(m_projectPld);
    m_closeProjectAction->setEnabled(!m_projectPld.isEmpty());
    m_companionDock->setWindowTitle(QStringLiteral("Project files"));
    m_workspaceStack->setCurrentWidget(m_tabWidget->count() > 0 ? static_cast<QWidget *>(m_tabWidget) : m_welcome);
    const QString displayName = !m_projectPld.isEmpty() ? projectName()
        : (ed ? (ed->filePath().isEmpty() ? ed->property("untitledName").toString()
                                        : QFileInfo(ed->filePath()).fileName()) : QStringLiteral("FuseCraft"));
    m_workspaceTitle->setText(displayName);
    m_workspaceTitle->setToolTip(m_projectPld.isEmpty() ? (ed ? ed->filePath() : QString()) : m_projectPld);
    m_workspaceSubtitle->setText(!m_projectPld.isEmpty() ? QFileInfo(m_projectPld).absolutePath()
        : (ed ? QStringLiteral("Design workspace") : QStringLiteral("Design · Build · Simulate")));
    m_workspaceSubtitle->setToolTip(m_workspaceSubtitle->text());
    m_deviceButton->setText(activeDev.isEmpty() ? QStringLiteral("Device") : activeDev.toUpper());
    const QStringList context{m_projectPld, activeDesignPldPath(), activeDev,
                              m_deviceOverride, m_deviceLib.libraryPath()};
    if (context != m_workspaceContext) {
        m_workspaceContext = context;
        invalidateWorkspaceResult(source && source->document()->isModified());
    }
    if (m_tabWidget->count() == 0) refreshWelcomeRecentProjects();
    updateDeviceInspector(activeDev, source);

    if (activeDev.isEmpty()) {
        m_statusDeviceLabel->setText(QStringLiteral("Device: (from .PLD)"));
    } else {
        const DeviceInfo info = m_deviceLib.findDevice(activeDev);
        if (info.isValid()) {
            m_statusDeviceLabel->setText(
                QStringLiteral("Device: %1 (%2 pins, %3 pterms)%4")
                    .arg(info.mnemonic)
                    .arg(info.pins)
                    .arg(info.productTerms)
                    .arg(m_deviceOverride.isEmpty() ? QString() : QStringLiteral(" [Override]")));
        } else {
            m_statusDeviceLabel->setText(QStringLiteral("Device: %1").arg(activeDev));
        }
    }

    m_statusDeviceLabel->setToolTip(m_statusDeviceLabel->text());
    m_statusDeviceLabel->setText(activeDev.toUpper());
    m_statusLibLabel->setText(
        m_deviceLib.libraryPath().isEmpty()
            ? QStringLiteral("Lib: Not found")
            : QStringLiteral("Lib: %1 (%2)").arg(QFileInfo(m_deviceLib.libraryPath()).fileName(),
                                                 m_deviceLib.libraryRevision()));
    const QString missingLibrary = ToolPaths::missingDeviceLibrary();
    if (!missingLibrary.isEmpty()) {
        m_statusLibLabel->setText(m_statusLibLabel->text() + QStringLiteral(" - chosen library missing"));
    }
    m_statusLibLabel->setToolTip(missingLibrary.isEmpty()
        ? QDir::toNativeSeparators(m_deviceLib.libraryPath())
        : QStringLiteral("The chosen library %1 does not exist; using %2")
              .arg(QDir::toNativeSeparators(missingLibrary),
                   QDir::toNativeSeparators(m_deviceLib.libraryPath())));
}

void MainWindow::setWorkspaceState(const QString &text, const QString &state) {
    m_workspaceState->setText(text);
    m_workspaceState->setProperty("state", state);
    m_workspaceState->style()->unpolish(m_workspaceState);
    m_workspaceState->style()->polish(m_workspaceState);
}

void MainWindow::invalidateWorkspaceResult(bool edited) {
    ++m_workspaceGeneration;
    m_workspaceEdited = edited;
    if ((m_process && m_process->state() != QProcess::NotRunning) ||
        (m_timingRunner && m_timingRunner->isRunning())) return;
    setWorkspaceState(edited ? QStringLiteral("Edited") : QStringLiteral("Ready"),
                      edited ? QStringLiteral("warning") : QStringLiteral("neutral"));
}

void MainWindow::sourceEdited(CodeEditor *editor) {
    if (editor->isCompanionOutput()) return;
    const QString path = editor->filePath();
    if ((path.isEmpty() && editor == currentEditor()) ||
        path == activeDesignPldPath() || path == activeDesignSiPath() ||
        (VerilogProject::isSource(activeDesignPldPath()) && !editor->isReadOnly()))
        invalidateWorkspaceResult(true);
}

void MainWindow::finishWorkspaceState(const QString &text, const QString &state) {
    // A finished process describes the inputs it started with. Source edits
    // or a different project must not inherit a successful result.
    if (m_jobWorkspaceGeneration != m_workspaceGeneration) {
        setWorkspaceState(m_workspaceEdited ? QStringLiteral("Edited") : QStringLiteral("Ready"),
                          m_workspaceEdited ? QStringLiteral("warning") : QStringLiteral("neutral"));
        return;
    }
    setWorkspaceState(text, state);
}

void MainWindow::refreshWelcomeRecentProjects() {
    if (!m_welcomeRecent) return;
    const QStringList paths = recentProjects().mid(0, 4);
    m_welcomeRecent->setVisible(!paths.isEmpty());
    if (paths == m_welcomeRecentPaths) return;
    m_welcomeRecentPaths = paths;
    auto *layout = m_welcomeRecent->layout();
    while (auto *item = layout->takeAt(0)) {
        if (auto *widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
    if (paths.isEmpty()) return;
    auto *heading = new QLabel(QStringLiteral("RECENT PROJECTS"), m_welcomeRecent);
    heading->setObjectName(QStringLiteral("WorkspaceSubtitle"));
    layout->addWidget(heading);
    for (const QString &path : paths) {
        auto *button = new QPushButton(fusecraftIcon(QStringLiteral("project")),
                                      QFileInfo(path).completeBaseName(), m_welcomeRecent);
        button->setProperty("projectPath", path);
        button->setToolTip(path);
        connect(button, &QPushButton::clicked, this, [this, path] { openProject(path); });
        layout->addWidget(button);
    }
}

void MainWindow::updateDeviceInspector(const QString &mnemonic, CodeEditor *source) {
    const QString sourcePath = source ? source->filePath() : QString();
    const int revision = source ? source->document()->revision() : -1;
    const QString library = m_deviceLib.libraryPath();
    // A translated source shows the CUPL text of its last build, which changes on disk.
    const bool translated = VerilogProject::isTranslated(sourcePath);
    if (!VerilogProject::isSource(sourcePath) && !translated &&
        m_inspectorEditor == source && m_inspectorRevision == revision &&
        m_inspectorPath == sourcePath && m_inspectorMnemonic == mnemonic &&
        m_inspectorLibrary == library && !m_deviceSummary->text().isEmpty()) return;
    const QString sourceText = translated ? translationText(sourcePath)
                               : source ? source->toPlainText() : QString();
    m_inspectorEditor = source;
    m_inspectorRevision = revision;
    m_inspectorPath = sourcePath;
    m_inspectorMnemonic = mnemonic;
    m_inspectorLibrary = library;
    const DeviceInfo info = m_deviceLib.findDevice(mnemonic);
    if (!VerilogProject::isSource(sourcePath))
        m_pinDiagram->setDesign(mnemonic, info.pins, info.packageGroup, sourceText);
    if (info.isValid()) {
        m_deviceSummary->setText(QStringLiteral(
            "<h2>%1</h2><p>%2 pins · %3 product terms<br>%4 fuses</p><p>%5</p>%6")
            .arg(info.mnemonic.toUpper().toHtmlEscaped()).arg(info.pins).arg(info.productTerms)
            .arg(info.fuses).arg(info.packageGroup.toHtmlEscaped(),
                m_deviceOverride.isEmpty() ? QString() : QStringLiteral("<p>Compiler device override</p>")));
    } else {
        m_deviceSummary->setText(mnemonic.isEmpty() ? QStringLiteral("<h2>Target device</h2><p>Choose a device or open a CUPL design.</p>")
            : QStringLiteral("<h2>%1</h2><p>Device details are unavailable in the active library.</p>").arg(mnemonic.toHtmlEscaped()));
    }
    if (updateVerilogInspector(sourcePath, mnemonic)) return;
    // Show declarations as written, including ranges and preprocessor branches.
    // This inspector does not attempt to evaluate or replace the CUPL compiler.
    QString clean = sourceText;
    static const QRegularExpression comments(QStringLiteral(R"(/\*.*?(?:\*/|$)|//[^\n]*|"(?:\\.|[^"\\])*")"),
                                               QRegularExpression::DotMatchesEverythingOption);
    auto commentsIt = comments.globalMatch(clean);
    while (commentsIt.hasNext()) {
        const auto match = commentsIt.next();
        for (qsizetype i = match.capturedStart(); i < match.capturedEnd(); ++i)
            if (clean.at(i) != QLatin1Char('\n')) clean[i] = QLatin1Char(' ');
    }
    static const QRegularExpression declarations(
        QStringLiteral(R"(\b(PIN|PINNODE|NODE)\b\s*([^;=]*)=\s*([^;]+);)"),
        QRegularExpression::CaseInsensitiveOption);
    QString html;
    auto pins = declarations.globalMatch(clean);
    int line = 1;
    qsizetype previous = 0;
    while (pins.hasNext()) {
        const auto pin = pins.next();
        line += QStringView(clean).mid(previous, pin.capturedStart() - previous).count(QLatin1Char('\n'));
        previous = pin.capturedStart();
        const QString number = pin.captured(2).simplified();
        const QString kind = pin.captured(1).toUpper().toHtmlEscaped();
        const QString shown = number.isEmpty() ? QStringLiteral("—") : number.toHtmlEscaped();
        const QString declared = pin.captured(3).simplified().toHtmlEscaped();
        // Lines of a translation are not lines of the source in the editor.
        html += translated ? QStringLiteral("<p><b>%1 %2</b><br>%3</p>").arg(kind, shown, declared)
                           : QStringLiteral("<p><b>%1 %2</b><br><a href='line:%3'>%4</a></p>")
                                 .arg(kind, shown).arg(line).arg(declared);
    }
    if (html.isEmpty() && translated)
        html = QStringLiteral("<p>Build the design to list the pins of its CUPL translation.</p>");
    else if (html.isEmpty()) html = QStringLiteral("<p>No pin declarations in the current design.</p>");
    else if (translated)
        html += QStringLiteral("<p>Declarations from %1, the CUPL translation of the last build.</p>")
            .arg(QFileInfo(VerilogProject::cuplText(sourcePath)).fileName().toHtmlEscaped());
    else html += QStringLiteral("<p>Declarations from source. Build the design to resolve includes, macros and conditional definitions.</p>");
    m_pinBrowser->setHtml(html);
}

void MainWindow::addRecentFile(const QString &path) {
    if (path.isEmpty()) return;
    QSettings s;
    QStringList files = s.value(QStringLiteral("recentFiles")).toStringList();
    files.removeAll(path);
    files.prepend(path);
    while (files.size() > 10) {
        files.removeLast();
    }
    s.setValue(QStringLiteral("recentFiles"), files);
    rebuildRecentFilesMenu();
}

// Recent projects first, then recent files.
void MainWindow::rebuildRecentFilesMenu() {
    refreshWelcomeRecentProjects();
    if (!m_recentMenu) return;
    m_recentMenu->clear();
    QSettings s;
    const QStringList projects = recentProjects();
    const QStringList files = s.value(QStringLiteral("recentFiles")).toStringList();
    if (files.isEmpty() && projects.isEmpty()) {
        QAction *emptyAct = m_recentMenu->addAction(QStringLiteral("(No Recent Files)"));
        emptyAct->setEnabled(false);
        return;
    }
    for (const QString &p : projects) {
        QAction *act = m_recentMenu->addAction(
            fusecraftIcon(QStringLiteral("project")),
            QStringLiteral("Project %1  —  %2").arg(QFileInfo(p).completeBaseName(), p));
        connect(act, &QAction::triggered, this, [this, p]() { openProject(p); });
    }
    if (!projects.isEmpty() && !files.isEmpty()) {
        m_recentMenu->addSeparator();
    }
    for (const QString &f : files) {
        QAction *act = m_recentMenu->addAction(QStringLiteral("%1  —  %2").arg(QFileInfo(f).fileName(), f));
        connect(act, &QAction::triggered, this, [this, f]() { openFile(f, true); });
    }
    m_recentMenu->addSeparator();
    m_recentMenu->addAction(QStringLiteral("Clear Recent Files"), this, [this]() {
        QSettings st;
        st.remove(QStringLiteral("recentFiles"));
        st.remove(QStringLiteral("recentProjects"));
        rebuildRecentFilesMenu();
    });
}

void MainWindow::rebuildWindowMenu() {
    m_windowMenu->clear();
    m_windowMenu->addAction(QStringLiteral("&Next Tab"), QKeySequence::NextChild, this, [this]() {
        if (m_tabWidget->count() > 1) {
            m_tabWidget->setCurrentIndex((m_tabWidget->currentIndex() + 1) % m_tabWidget->count());
        }
    });
    m_windowMenu->addAction(QStringLiteral("&Previous Tab"), QKeySequence::PreviousChild, this, [this]() {
        if (m_tabWidget->count() > 1) {
            m_tabWidget->setCurrentIndex((m_tabWidget->currentIndex() + m_tabWidget->count() - 1) % m_tabWidget->count());
        }
    });
    m_windowMenu->addAction(QStringLiteral("Close All &Read-Only Output Tabs"), this, [this]() {
        for (int i = m_tabWidget->count() - 1; i >= 0; --i) {
            if (CodeEditor *ed = editorAt(i); ed && ed->isCompanionOutput()) {
                closeTabAt(i);
            }
        }
    });
    m_windowMenu->addSeparator();
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        QAction *a = m_windowMenu->addAction(QStringLiteral("&%1 %2").arg(i + 1).arg(m_tabWidget->tabText(i)));
        a->setCheckable(true);
        a->setChecked(i == m_tabWidget->currentIndex());
        connect(a, &QAction::triggered, this, [this, i]() { m_tabWidget->setCurrentIndex(i); });
    }
    // The windows of the waveform editor.
    const QList<WaveformWindow *> waveforms = WaveformWindow::windows();
    if (!waveforms.isEmpty()) m_windowMenu->addSeparator();
    for (WaveformWindow *w : waveforms) {
        QString name = QStringLiteral("Waveforms: %1").arg(w->documentDisplayName());
        if (w->hasUnsavedChanges()) name += QStringLiteral(" *");
        name.replace(QLatin1Char('&'), QStringLiteral("&&"));
        connect(m_windowMenu->addAction(name), &QAction::triggered, this, [win = QPointer<WaveformWindow>(w)]() {
            if (!win) return;
            if (win->isMinimized()) win->showNormal();
            win->show();
            win->raise();
            win->activateWindow();
        });
    }
}
