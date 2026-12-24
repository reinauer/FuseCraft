#include "WaveformWindow.h"
#include "../common/environment.h"
#include "../common/project_access.h"
#include "../common/user_name.h"
#include "WaveformDialogs.h"
#include "TimedWaveformView.h"
#include "../common/action_icons.h"
#include "../common/about_dialog.h"
#include "../common/cupl_highlighter.h"
#include "../common/desktop_theme.h"
#include "../common/help_window.h"
#include "../common/library_setting.h"
#include "../common/source_tree.h"
#include "../common/timing_widget.h"
#include "../common/timing_runner.h"
#include "../fusecraft/pin_diagram.h"
#include "../fusecraft/verilog_project.h"

#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDateTime>
#include <QDockWidget>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFrame>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPdfWriter>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QPointer>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QTimer>
#include <QStyle>
#include <QSignalBlocker>
#include <QVBoxLayout>

#ifdef FUSECRAFT_HAS_PRINTSUPPORT
#include <QPrintDialog>
#include <QPrinter>
#endif

namespace {
QString companionDesign(const QString &base) {
    for (const auto &extension : {QStringLiteral(".pld"), QStringLiteral(".pds"), QStringLiteral(".abl"),
                                  QStringLiteral(".v"), QStringLiteral(".sv"), QStringLiteral(".vhd"), QStringLiteral(".vhdl")}) {
        const QString source = SimDocument::findCompanionFile(base, extension);
        if (!source.isEmpty()) return source;
    }
    return {};
}


// All waveform windows of the process, in the order they were created.
QList<WaveformWindow *> &windowRegistry() {
    static QList<WaveformWindow *> registry;
    return registry;
}

// The settings of the waveform windows, in the application's settings.
// Before FuseCraft took the waveform editor in, it was the program linsim,
// whose settings importLinSimSettings() copies here.
const QString kSettingsGroup = QStringLiteral("waveformEditor");

WaveformWindow::Hooks &hooks() {
    static WaveformWindow::Hooks installed;
    return installed;
}

} // namespace

WaveformWindow::WaveformWindow(QWidget *parent)
    : QMainWindow(parent), doc_(SimDocument::createDefaultNew()) {
    doc_.header.designer = defaultDesignerName();
    windowRegistry().append(this);
    setWindowTitle(QStringLiteral("Waveform Editor — %1").arg(QCoreApplication::applicationName()));
    resize(1240, 780);

    setupUi();
    setupMenusAndToolbar();
    timingRunner_ = new TimingSimulationRunner(this);
    connect(timingRunner_, &TimingSimulationRunner::output, this, [this](const QString &text) {
        simConsoleOut_->moveCursor(QTextCursor::End);
        simConsoleOut_->insertPlainText(text);
        simConsoleOut_->moveCursor(QTextCursor::End);
    });
    connect(timingRunner_, &TimingSimulationRunner::phaseChanged, this, [this](const QString &phase) {
        setRunStatus(phase);
    });
    connect(timingRunner_, &TimingSimulationRunner::finished, this, [this](bool ok, const QString &path, const QString &error) {
        actSimulate_->setEnabled(true);
        actCompileSimulate_->setEnabled(true);
        actTimingSimulate_->setEnabled(true);
        actCancelTiming_->setEnabled(false);
        QString loadError;
        if (ok && importVcd(path, &loadError)) {
            const auto &violations = timingRunner_->violations();
            diagList_->clear();
            for (const auto &violation : violations) {
                auto *item = new QListWidgetItem(violation.description(), diagList_);
                item->setForeground(DesktopTheme::isDark() ? QColor(248, 113, 113) : QColor(180, 45, 55));
                item->setData(Qt::UserRole, violation.vector - 1);
                item->setData(Qt::UserRole + 1, violation.registerName);
            }
            setRunStatus(violations.isEmpty() ? QStringLiteral("Timing recording ready") : QStringLiteral("Timing violations"),
                         violations.isEmpty() ? QStringLiteral("success") : QStringLiteral("error"));
        } else {
            const QString message = loadError.isEmpty() ? error : loadError;
            setRunStatus(error.contains(QStringLiteral("cancelled")) ? QStringLiteral("Cancelled") : QStringLiteral("Timing failed"));
            if (timingInteractive_ && !closeAfterTiming_ && !error.contains(QStringLiteral("cancelled")))
                QMessageBox::warning(this, QStringLiteral("Timing Simulation"), message);
        }
        if (closeAfterTiming_) {
            closeAfterTiming_ = false;
            QTimer::singleShot(0, this, &QWidget::close);
        }
    });
    loadSettings();

    waveformEditor_->setDocument(&doc_);
    refreshCompanionTabs();
    refreshSignalDefinitionPane(waveformEditor_->selectedSignalIndex());
    refreshWindowTitle();
}

WaveformWindow::~WaveformWindow() {
    windowRegistry().removeAll(this);
}

QList<WaveformWindow *> WaveformWindow::windows() {
    return windowRegistry();
}

WaveformWindow *WaveformWindow::newWindow(WaveformWindow *placeNear) {
    auto *win = new WaveformWindow;
    win->setAttribute(Qt::WA_DeleteOnClose);
    if (placeNear && placeNear->isVisible() && canArrangeWindows()) {
        // Down and to the right of the window it was opened from, kept on
        // that window's screen.
        const QRect area = placeNear->screen()->availableGeometry();
        QPoint pos = placeNear->frameGeometry().topLeft() + QPoint(32, 32);
        if (pos.x() + win->width() > area.right()) pos.setX(area.left());
        if (pos.y() + win->height() > area.bottom()) pos.setY(area.top());
        win->move(pos);
    }
    win->show();
    return win;
}

WaveformWindow *WaveformWindow::openInWindow(const QString &path, WaveformWindow *origin, QString *errorOut) {
    if (!ProjectAccess::ensureFile(path, origin, errorOut)) return nullptr;
    const QString canonical = QFileInfo(path).canonicalFilePath();
    const bool timed = path.endsWith(QStringLiteral(".vcd"), Qt::CaseInsensitive);
    for (WaveformWindow *w : windows()) {
        const QString current = timed ? w->timedDocument_.filePath : w->doc_.filePath;
        if (!canonical.isEmpty() && !current.isEmpty() && QFileInfo(current).canonicalFilePath() == canonical) {
            w->setWaveformMode(timed);
            w->centralTabs_->setCurrentWidget(w->wavePage_);
            if (w->isMinimized()) w->showNormal();
            w->raise();
            w->activateWindow();
            return w;
        }
    }

    if (timed) {
        VcdDocument loaded;
        if (!loaded.loadFile(path, errorOut)) return nullptr;
        WaveformWindow *target = origin ? origin : newWindow();
        target->adoptTimedDocument(std::move(loaded));
        target->raise();
        target->activateWindow();
        return target;
    }

    SimDocument loaded;
    if (!loaded.loadFile(path, errorOut)) {
        return nullptr;
    }
    WaveformWindow *target = (origin && origin->isUntouched()) ? origin : newWindow(origin);
    target->adoptDocument(std::move(loaded));
    target->raise();
    target->activateWindow();
    return target;
}

bool WaveformWindow::canArrangeWindows() {
    return !QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
}

void WaveformWindow::arrangeWindows(bool tile, QScreen *screen) {
    if (!screen) return;
    QList<WaveformWindow *> wins;
    for (WaveformWindow *w : windows()) {
        if (w->isVisible()) wins.append(w);
    }
    if (wins.isEmpty()) return;

    const QRect area = screen->availableGeometry();
    // Places a window so that its frame fills frameRect.  A window that
    // cannot become that small (its minimum size) is moved back into the
    // available area instead of reaching past its right or bottom edge.
    auto place = [area](WaveformWindow *w, const QRect &frameRect) {
        if (w->isMinimized() || w->isMaximized() || w->isFullScreen()) w->showNormal();
        const QRect frame = w->frameGeometry();
        const QRect inner = w->geometry();
        const QSize extra(frame.width() - inner.width(), frame.height() - inner.height());
        w->resize(frameRect.size() - extra);
        const QSize size = w->size() + extra;
        QPoint pos = frameRect.topLeft();
        pos.setX(qMax(area.left(), qMin(pos.x(), area.right() + 1 - size.width())));
        pos.setY(qMax(area.top(), qMin(pos.y(), area.bottom() + 1 - size.height())));
        w->move(pos);
    };

    if (tile) {
        const int n = wins.size();
        int cols = 1;
        while (cols * cols < n) ++cols;
        const int rows = (n + cols - 1) / cols;
        const int cellH = area.height() / rows;
        for (int i = 0; i < n; ++i) {
            const int row = i / cols;
            // The last row may hold fewer windows; they share its width.
            const int inRow = (row == rows - 1) ? n - row * cols : cols;
            const int col = i - row * cols;
            const int cellW = area.width() / inRow;
            place(wins[i], QRect(area.left() + col * cellW, area.top() + row * cellH, cellW, cellH));
        }
    } else {
        // Each window a title bar lower and to the right of the previous one;
        // the active window ends up in front.
        if (auto *active = qobject_cast<WaveformWindow *>(QApplication::activeWindow());
            active && wins.removeOne(active)) {
            wins.append(active);
        }
        const int titleH = qMax(24, wins.first()->geometry().top() - wins.first()->frameGeometry().top());
        const int step = titleH + 4;
        const QSize size(qMax(area.width() * 3 / 4, qMin(area.width(), 640)),
                         qMax(area.height() * 3 / 4, qMin(area.height(), 480)));
        const int fit = qMax(1, qMin((area.width() - size.width()) / step,
                                     (area.height() - size.height()) / step) + 1);
        for (int i = 0; i < wins.size(); ++i) {
            const int k = i % fit;
            place(wins[i], QRect(area.topLeft() + QPoint(k * step, k * step), size));
            wins[i]->raise();
        }
    }
}

bool WaveformWindow::saveAll(bool interactive, QString *errorOut) {
    bool allSaved = true;
    int saved = 0;
    QStringList errors;
    // Save dialogs run event loops, so hold the windows by QPointer.
    QList<QPointer<WaveformWindow>> wins;
    for (WaveformWindow *w : windows()) wins.append(w);
    for (const QPointer<WaveformWindow> &w : wins) {
        if (!w || !w->hasUnsavedChanges()) continue;
        bool ok = false;
        if (interactive) {
            // Show the window whose document asks for a file name.
            if (w->doc_.filePath.isEmpty() || w->doc_.loadedFromWo) {
                if (w->isMinimized()) w->showNormal();
                w->raise();
                w->activateWindow();
            }
            ok = w->onFileSave();
        } else {
            QString err;
            ok = w->saveDocument(&err);
            if (!ok) errors.append(QStringLiteral("%1: %2").arg(w->documentDisplayName(), err));
        }
        if (ok) {
            ++saved;
        } else {
            allSaved = false;
        }
    }
    if (errorOut) *errorOut = errors.join(QLatin1Char('\n'));
    if (interactive) {
        if (auto *active = qobject_cast<WaveformWindow *>(QApplication::activeWindow())) {
            active->statusBar()->showMessage(QStringLiteral("Saved %1 document(s)").arg(saved), 3000);
        }
    }
    return allSaved;
}

bool WaveformWindow::isUntouched() const {
    return doc_.filePath.isEmpty() && timedDocument_.filePath.isEmpty() &&
           !doc_.modified && !siEditorDirty_ && undoStack_.isEmpty();
}

QString WaveformWindow::documentDisplayName() const {
    if (timedWaveformsActive()) return QFileInfo(timedDocument_.filePath).fileName();
    if (!doc_.filePath.isEmpty()) return QFileInfo(doc_.filePath).fileName();
    return doc_.header.name.isEmpty() ? QStringLiteral("Untitled") : doc_.header.name;
}

QString WaveformWindow::findCliBinary(const QString &toolName) {
#ifdef Q_OS_WIN
    const QString name = toolName + QStringLiteral(".exe");
#else
    const QString name = toolName;
#endif
    const QString appDir = QCoreApplication::applicationDirPath();
#ifdef FUSECRAFT_APP_STORE
    const QFileInfo bundled(QDir(appDir).filePath(name));
    return bundled.isFile() && bundled.isExecutable() && !bundled.isSymLink()
        ? bundled.absoluteFilePath() : QString();
#endif
    QStringList candidates = {
        QDir(appDir).filePath(name),
        QDir(appDir).filePath(QStringLiteral("../bin/") + name),
        QDir::current().filePath(QStringLiteral("build/bin/") + name),
        QDir::current().filePath(QStringLiteral("build/") + name),
    };
    const QString srcRoot = SourceTree::root();
    if (!srcRoot.isEmpty()) {
        candidates.append(QDir(srcRoot).filePath(QStringLiteral("build/bin/") + name));
        candidates.append(QDir(srcRoot).filePath(QStringLiteral("build/") + name));
    }

    for (const QString &cand : candidates) {
        QFileInfo fi(cand);
        if (fi.exists() && fi.isFile() && fi.isExecutable()) {
            return fi.canonicalFilePath();
        }
    }
    return QStandardPaths::findExecutable(name);
}

QStringList WaveformWindow::discoverLibraryCandidates() {
    QStringList dirs;
    const QString envShare = fusecraftEnvironment("FUSECRAFT_SHARE");
    if (!envShare.isEmpty()) dirs.append(envShare);

    const QString appDir = QCoreApplication::applicationDirPath();
    dirs.append(QDir(appDir).filePath(QStringLiteral("../Resources/share/fusecraft")));
    dirs.append(QDir(appDir).filePath(QStringLiteral("../share/fusecraft")));
    dirs.append(QDir(appDir).filePath(QStringLiteral("share/fusecraft")));
    dirs.append(QDir(appDir).filePath(QStringLiteral("../Shared")));
    dirs.append(QDir::current().filePath(QStringLiteral("share/fusecraft")));
    dirs.append(QDir::current().filePath(QStringLiteral("../share/fusecraft")));
    if (!SourceTree::root().isEmpty()) {
        dirs.append(QDir(SourceTree::root()).filePath(QStringLiteral("build/share/fusecraft")));
        dirs.append(QDir(SourceTree::root()).filePath(QStringLiteral("share/fusecraft")));
    }
    // Where LinCUPL 2.x installed its data
    dirs.append(QDir(appDir).filePath(QStringLiteral("../share/lincupl")));

    QStringList out;
    const QString envLib = qEnvironmentVariable("LIBCUPL");
    if (!envLib.isEmpty() && QFileInfo::exists(envLib)) {
        out.append(QFileInfo(envLib).canonicalFilePath());
    }

    // FuseCraft's own fusecraft.dl, in each place before lincupl.dl, its
    // LinCUPL name; WinCUPL's Atmel.dl and cupl.dl are used
    // only when chosen in Set Library or named by LIBCUPL
    for (const QString &d : dirs) {
        for (const QString &name : {QStringLiteral("fusecraft.dl"), QStringLiteral("lincupl.dl")}) {
            const QString p = QDir(d).filePath(name);
            if (QFileInfo(p).isFile()) {
                const QString canon = QFileInfo(p).canonicalFilePath();
                if (!out.contains(canon)) out.append(canon);
            }
        }
    }
    return out;
}

QString WaveformWindow::resolveActiveLibrary() const {
    // "default" or empty: the library that comes with FuseCraft; a chosen
    // library that is missing falls back to it too (see missingLibrary()).
    if (!LibrarySetting::isDefault(customLibraryPath_) && QFileInfo(customLibraryPath_.trimmed()).isFile()) {
        return QFileInfo(customLibraryPath_.trimmed()).absoluteFilePath();
    }
    const QStringList cands = discoverLibraryCandidates();
    return cands.isEmpty() ? QString() : cands.first();
}

void WaveformWindow::setupUi() {
    auto *workspace = new QWidget(this);
    auto *layout = new QVBoxLayout(workspace);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto *header = new QFrame(workspace);
    header->setObjectName(QStringLiteral("WorkspaceHeader"));
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(20, 14, 20, 14);
    auto *titleLayout = new QVBoxLayout;
    titleLayout->setSpacing(4);
    designTitle_ = new QLabel(header);
    designTitle_->setObjectName(QStringLiteral("WorkspaceTitle"));
    designTitle_->setTextFormat(Qt::PlainText);
    designTitle_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    designDetails_ = new QLabel(header);
    designDetails_->setObjectName(QStringLiteral("WorkspaceSubtitle"));
    designDetails_->setTextFormat(Qt::PlainText);
    designDetails_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    titleLayout->addWidget(designTitle_);
    titleLayout->addWidget(designDetails_);
    headerLayout->addLayout(titleLayout, 1);
    runStatus_ = new QLabel(QStringLiteral("Ready"), header);
    runStatus_->setObjectName(QStringLiteral("StatusBadge"));
    runStatus_->setAccessibleName(QStringLiteral("Simulation status"));
    headerLayout->addWidget(runStatus_);
    layout->addWidget(header);
    centralTabs_ = new QTabWidget(workspace);
    centralTabs_->setDocumentMode(true);
    layout->addWidget(centralTabs_, 1);
    setCentralWidget(workspace);

    // Waveform Editor + collapsible Signal Definitions Inspector
    auto *wavePage = wavePage_ = new QWidget(centralTabs_);
    auto *waveLayout = new QVBoxLayout(wavePage);
    waveLayout->setContentsMargins(0, 0, 0, 0);
    waveLayout->setSpacing(0);
    auto *modeBar = new QWidget(wavePage);
    auto *modeLayout = new QHBoxLayout(modeBar);
    modeLayout->setContentsMargins(8, 4, 8, 4);
    waveformMode_ = new QComboBox(modeBar);
    waveformMode_->setObjectName(QStringLiteral("WaveformMode"));
    waveformMode_->setAccessibleName(QStringLiteral("Waveform source"));
    waveformMode_->addItems({QStringLiteral("Editable vectors"), QStringLiteral("Timed recording")});
    modeLayout->addWidget(waveformMode_);
    modeLayout->addStretch();
    modeBar->hide();
    waveLayout->addWidget(modeBar);
    waveformStack_ = new QStackedWidget(wavePage);
    waveLayout->addWidget(waveformStack_, 1);
    vectorPage_ = new QWidget(waveformStack_);
    auto *vectorLayout = new QVBoxLayout(vectorPage_);
    vectorLayout->setContentsMargins(0, 0, 0, 0);
    vectorLayout->setSpacing(0);
    waveformStack_->addWidget(vectorPage_);
    waveformToolbar_ = new QToolBar(QStringLiteral("Waveform controls"), vectorPage_);
    waveformToolbar_->setObjectName(QStringLiteral("WaveformToolbar"));
    waveformToolbar_->setIconSize(QSize(18, 18));
    waveformToolbar_->setMovable(false);
    vectorLayout->addWidget(waveformToolbar_);
    waveSplitter_ = new QSplitter(Qt::Vertical, vectorPage_);
    vectorLayout->addWidget(waveSplitter_, 1);
    waveformEditor_ = new WaveformEditorWidget(waveSplitter_);

    sigDefView_ = new QPlainTextEdit(waveSplitter_);
    sigDefView_->setReadOnly(true);
    sigDefView_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    sigDefView_->setMaximumHeight(160);

    sigDefView_->hide();

    waveSplitter_->setStretchFactor(0, 5);
    waveSplitter_->setStretchFactor(1, 1);
    timedWaveform_ = new TimedWaveformView(waveformStack_);
    waveformStack_->addWidget(timedWaveform_);
    connect(waveformMode_, &QComboBox::currentIndexChanged, this,
            [this](int index) { setWaveformMode(index == 1); });
    centralTabs_->addTab(wavePage, QStringLiteral("Waveforms"));

    timingPage_ = new QWidget(centralTabs_);
    auto *timingLayout = new QHBoxLayout(timingPage_);
    timingLayout->setContentsMargins(0, 0, 0, 0);
    timingView_ = new TimingWidget(timingPage_);
    auto *pinArea = new QScrollArea(timingPage_);
    pinArea->setWidgetResizable(true);
    pinArea->setFrameShape(QFrame::NoFrame);
    pinArea->setMinimumWidth(260);
    pinArea->setMaximumWidth(360);
    timingPinDiagram_ = new PinDiagram(pinArea);
    timingPinDiagram_->setObjectName(QStringLiteral("TimingPinDiagram"));
    pinArea->setWidget(timingPinDiagram_);
    timingLayout->addWidget(timingView_, 1);
    timingLayout->addWidget(pinArea);
    centralTabs_->addTab(timingPage_, QStringLiteral("Timing"));
    connect(timingView_, &TimingWidget::pathSelected, this,
            [this](const QStringList &names, const QStringList &pins) {
        waveformEditor_->setHighlightedSignals(names);
        timedWaveform_->setSelectedSignals(names);
        timingPinDiagram_->setHighlightedSignals(names, pins);
    });

    // Simulation Listing (.SO)
    soListingView_ = new QPlainTextEdit(centralTabs_);
    soListingView_->setReadOnly(true);
    soListingView_->setLineWrapMode(QPlainTextEdit::NoWrap);
    soListingView_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    listingHighlighter_ = new CuplHighlighter(soListingView_->document(),
                                              CuplHighlighter::Language::SiListing);
    centralTabs_->addTab(soListingView_, QStringLiteral("Run listing"));

    // Simulation Source (.SI)
    auto *siTabContainer = siPage_ = new QWidget(centralTabs_);
    auto *siLay = new QVBoxLayout(siTabContainer);
    siLay->setContentsMargins(0, 0, 0, 0);
    siLay->setSpacing(0);

    auto *siBar = new QWidget(siTabContainer);
    auto *siBarLay = new QHBoxLayout(siBar);
    siBarLay->setContentsMargins(8, 4, 8, 4);
    // The caption is cut off rather than widening the window
    auto *siCaption = new QLabel(QStringLiteral("Edit test vectors, then apply them to the waveform."), siBar);
    siCaption->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    siBarLay->addWidget(siCaption, 1);
    auto *applySiBtn = new QPushButton(QStringLiteral("Apply to Waveform"), siBar);
    applySiBtn->setToolTip(QStringLiteral("Apply the .SI source to the waveform"));
    auto *syncFromWaveBtn = new QPushButton(QStringLiteral("Refresh from Waveform"), siBar);
    syncFromWaveBtn->setToolTip(QStringLiteral("Rewrite the .SI source from the waveform"));
    siBarLay->addWidget(applySiBtn);
    siBarLay->addWidget(syncFromWaveBtn);
    siLay->addWidget(siBar);

    siSourceEdit_ = new QPlainTextEdit(siTabContainer);
    siSourceEdit_->setLineWrapMode(QPlainTextEdit::NoWrap);
    siSourceEdit_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    sourceHighlighter_ = new CuplHighlighter(siSourceEdit_->document(),
                                             CuplHighlighter::Language::Si);
    siLay->addWidget(siSourceEdit_, 1);
    centralTabs_->addTab(siTabContainer, QStringLiteral("Test vectors"));

    connect(siSourceEdit_->document(), &QTextDocument::contentsChange, this,
            [this](int, int removed, int added) {
        if (!syncingSiEditor_ && (removed != 0 || added != 0)) {
            siEditorDirty_ = true;
            refreshWindowTitle();
            setRunStatus(QStringLiteral("Edited"));
        }
    });
    connect(applySiBtn, &QPushButton::clicked, this, &WaveformWindow::onApplySiSourceEdits);
    connect(syncFromWaveBtn, &QPushButton::clicked, this, [this]() {
        siEditorDirty_ = false;
        refreshCompanionTabs();
    });
    connect(centralTabs_, &QTabWidget::currentChanged, this, [this](int idx) {
        if (centralTabs_->widget(idx) == timingPage_) refreshTimingReport();
        if (centralTabs_->widget(idx) == siPage_ && !siEditorDirty_) {
            syncingSiEditor_ = true;
            siSourceEdit_->setPlainText(doc_.serializeSi());
            syncingSiEditor_ = false;
        }
        if (centralTabs_->widget(idx) == siPage_) setWaveformMode(false);
    });
    connect(centralTabs_, &QTabWidget::currentChanged, this, &WaveformWindow::updateFindScope);

    // Bottom Dock: Simulator Console & Clickable Diagnostics
    simConsoleDock_ = new QDockWidget(QStringLiteral("Simulation output"), this);
    simConsoleDock_->setObjectName(QStringLiteral("SimConsoleDock"));
    auto *dockSplit = new QSplitter(Qt::Horizontal, simConsoleDock_);

    simConsoleOut_ = new QPlainTextEdit(dockSplit);
    simConsoleOut_->setReadOnly(true);
    simConsoleOut_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    simConsoleOut_->setPlaceholderText(QStringLiteral("Compiler and simulator output appears here when you run a simulation."));

    diagList_ = new QListWidget(dockSplit);
    diagList_->setAlternatingRowColors(true);
    dockSplit->setStretchFactor(0, 3);
    dockSplit->setStretchFactor(1, 2);

    simConsoleDock_->setWidget(dockSplit);
    addDockWidget(Qt::BottomDockWidgetArea, simConsoleDock_);
    simConsoleDock_->hide();
    resizeDocks({simConsoleDock_}, {180}, Qt::Vertical);

    connect(diagList_, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        const int vecIdx = item->data(Qt::UserRole).toInt();
        const QString sig = item->data(Qt::UserRole + 1).toString();
        if (vecIdx >= 0) {
            showVectorWaveforms();
            waveformEditor_->jumpToSignalAndVector(sig, vecIdx);
        }
    });

    // Status bar
    cursorStatusLabel_ = new QLabel(QStringLiteral("Ready"), this);
    // The cursor line is long; it is cut off in a narrow window instead of
    // setting the window's minimum width.
    cursorStatusLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    connect(timedWaveform_, &TimedWaveformView::cursorChanged, this, [this](const QString &text) {
        if (timedWaveformsActive()) cursorStatusLabel_->setText(text);
    });
    libStatusLabel_ = new QLabel(this);
    statusBar()->addWidget(cursorStatusLabel_, 1);
    statusBar()->addPermanentWidget(libStatusLabel_);
    connect(statusBar(), &QStatusBar::messageChanged, this, [this](const QString &message) {
        cursorStatusLabel_->setVisible(message.isEmpty());
    });
    refreshLibraryLabel();

    // Connect WaveformEditor signals
    connect(waveformEditor_, &WaveformEditorWidget::aboutToModifyDocument,
            this, &WaveformWindow::pushUndoSnapshot);
    connect(waveformEditor_, &WaveformEditorWidget::documentModified, this, [this]() {
        if (!siEditorDirty_) {
            syncingSiEditor_ = true;
            siSourceEdit_->setPlainText(doc_.serializeSi());
            syncingSiEditor_ = false;
        }
        refreshWindowTitle();
        setRunStatus(QStringLiteral("Edited"));
    });
    connect(waveformEditor_, &WaveformEditorWidget::cursorChanged,
            cursorStatusLabel_, &QLabel::setText);
    connect(waveformEditor_, &WaveformEditorWidget::signalSelectionChanged,
            this, &WaveformWindow::refreshSignalDefinitionPane);

    connect(waveformEditor_, &WaveformEditorWidget::requestAddSignal,
            this, &WaveformWindow::onAddSignal);
    connect(waveformEditor_, &WaveformEditorWidget::requestRenameSignal,
            this, &WaveformWindow::onRenameSignal);
    connect(waveformEditor_, &WaveformEditorWidget::requestDeleteSignal,
            this, &WaveformWindow::onDeleteSignal);
    connect(waveformEditor_, &WaveformEditorWidget::requestMoveSignal,
            this, &WaveformWindow::onMoveSignal);
    connect(waveformEditor_, &WaveformEditorWidget::requestSetBusValue,
            this, &WaveformWindow::onSetBusValue);
    connect(waveformEditor_, &WaveformEditorWidget::requestAddVectorDialog,
            this, &WaveformWindow::onAddVectorsDialog);
    connect(waveformEditor_, &WaveformEditorWidget::requestEditVectorAnnotation,
            this, &WaveformWindow::onEditVectorAnnotation);
}

void WaveformWindow::setupMenusAndToolbar() {
    auto deleteSelectedVectors = [this]() {
        if (!doc_.vectors.isEmpty()) {
            int v0, v1;
            waveformEditor_->selectedVectorRange(v0, v1);
            pushUndoSnapshot(QStringLiteral("Delete Vectors"));
            doc_.deleteVectors(v0, v1);
            waveformEditor_->refreshAll();
            refreshWindowTitle();
        }
    };

    // 1. File menu
    QMenu *fileMenu = menuBar()->addMenu(QStringLiteral("&File"));
    QAction *actNew = fileMenu->addAction(fusecraftIcon(QStringLiteral("new")), QStringLiteral("&New..."), QKeySequence::New, this, &WaveformWindow::onFileNew);
    fileMenu->addAction(QStringLiteral("New &Window"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N), this, [this]() {
        newWindow(this);
    });
    QAction *actOpen = fileMenu->addAction(fusecraftIcon(QStringLiteral("open")), QStringLiteral("&Open..."), QKeySequence::Open, this, &WaveformWindow::onFileOpen);
    auto *importVcd = fileMenu->addAction(QStringLiteral("Import &VCD Recording..."), this, &WaveformWindow::onImportVcd);
    importVcd->setObjectName(QStringLiteral("ImportVcd"));
    QAction *actSave = fileMenu->addAction(fusecraftIcon(QStringLiteral("save")), QStringLiteral("&Save (.SI)"), QKeySequence::Save, this, &WaveformWindow::onFileSave);
    vectorActions_.append(actSave);
    vectorActions_.append(fileMenu->addAction(QStringLiteral("Save &As (.SI)..."), QKeySequence::SaveAs, this, &WaveformWindow::onFileSaveAs));
    fileMenu->addAction(QStringLiteral("Save A&ll"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_S), this, []() {
        saveAll(true);
    });
    fileMenu->addSeparator();
    vectorActions_.append(fileMenu->addAction(QStringLiteral("Design &Properties..."), this, &WaveformWindow::onDesignProperties));
    fileMenu->addSeparator();
    fileMenu->addAction(QStringLiteral("Export Waveform &PNG..."), this, &WaveformWindow::onExportPng);
    fileMenu->addAction(QStringLiteral("Export Waveform P&DF..."), this, &WaveformWindow::onExportPdf);
    fileMenu->addAction(fusecraftIcon(QStringLiteral("print")), QStringLiteral("&Print..."), QKeySequence::Print, this, &WaveformWindow::onPrint);
    // Print and PDF export in colour, or in black and white when unchecked.
    actPrintColors_ = fileMenu->addAction(QStringLiteral("Print &Colors"));
    actPrintColors_->setCheckable(true);
    actPrintColors_->setChecked(true);
    connect(actPrintColors_, &QAction::toggled, this, &WaveformWindow::settingsChanged);
    fileMenu->addSeparator();
    fileMenu->addAction(QStringLiteral("&Close Window"), QKeySequence::Close, this, &QWidget::close);
    // Exit closes every window of the application, each asking to save
    // its changes.
    QAction *actExit = fileMenu->addAction(QStringLiteral("E&xit"), QKeySequence::Quit, this, []() {
        QApplication::closeAllWindows();
    });
    actExit->setMenuRole(QAction::QuitRole);

    // 2. Edit menu
    QMenu *editMenu = menuBar()->addMenu(QStringLiteral("&Edit"));
    actUndo_ = editMenu->addAction(QStringLiteral("&Undo"), QKeySequence::Undo, this, &WaveformWindow::undo);
    actRedo_ = editMenu->addAction(QStringLiteral("&Redo"), QKeySequence::Redo, this, &WaveformWindow::redo);
    actUndo_->setEnabled(false);
    actRedo_->setEnabled(false);
    editMenu->addSeparator();
    editMenu->addAction(fusecraftIcon(QStringLiteral("cut")), QStringLiteral("Cu&t Vectors"), QKeySequence::Cut, this, [this, deleteSelectedVectors]() {
        copySelectedVectors();
        deleteSelectedVectors();
    });
    editMenu->addAction(fusecraftIcon(QStringLiteral("copy")), QStringLiteral("&Copy Vectors"), QKeySequence::Copy, this, &WaveformWindow::copySelectedVectors);
    editMenu->addAction(fusecraftIcon(QStringLiteral("paste")), QStringLiteral("&Paste Vectors"), QKeySequence::Paste, this, &WaveformWindow::pasteVectors);
    editMenu->addAction(QStringLiteral("Select &All"), QKeySequence::SelectAll, waveformEditor_, &WaveformEditorWidget::selectAll);
    vectorActions_.append(editMenu->actions());
    editMenu->addSeparator();
    editMenu->addAction(fusecraftIcon(QStringLiteral("find")), QStringLiteral("&Find..."), QKeySequence::Find, this, &WaveformWindow::onFind);
    // The platform's Find Next / Find Previous keys, and F3 / Shift+F3 everywhere.
    auto withKey = [](QKeySequence::StandardKey standard, const QKeySequence &extra) {
        QList<QKeySequence> keys = QKeySequence::keyBindings(standard);
        if (!keys.contains(extra)) keys.append(extra);
        return keys;
    };
    actFindNext_ = editMenu->addAction(QStringLiteral("Find &Next"), this, [this]() { findNext(false); });
    actFindNext_->setShortcuts(withKey(QKeySequence::FindNext, QKeySequence(Qt::Key_F3)));
    actFindPrev_ = editMenu->addAction(QStringLiteral("Find Pre&vious"), this, [this]() { findNext(true); });
    actFindPrev_->setShortcuts(withKey(QKeySequence::FindPrevious, QKeySequence(Qt::SHIFT | Qt::Key_F3)));

    // 3. View menu (WinSim.cnt: Signal Definitions, Grid, Grid Size, Wide Signals, Colors + Zoom)
    QMenu *viewMenu = menuBar()->addMenu(QStringLiteral("&View"));
    QAction *actZoomIn = viewMenu->addAction(fusecraftIcon(QStringLiteral("zoom-in")), QStringLiteral("Zoom &In"), QKeySequence::ZoomIn, this, [this] {
        if (timedWaveformsActive()) timedWaveform_->zoomIn(); else waveformEditor_->zoomIn();
    });
    QAction *actZoomOut = viewMenu->addAction(fusecraftIcon(QStringLiteral("zoom-out")), QStringLiteral("Zoom &Out"), QKeySequence::ZoomOut, this, [this] {
        if (timedWaveformsActive()) timedWaveform_->zoomOut(); else waveformEditor_->zoomOut();
    });
    QAction *actZoomFit = viewMenu->addAction(fusecraftIcon(QStringLiteral("zoom-fit")), QStringLiteral("Zoom &Fit"), QKeySequence(Qt::CTRL | Qt::Key_0), this, [this] {
        if (timedWaveformsActive()) timedWaveform_->zoomFit(); else waveformEditor_->zoomFit();
    });
    vectorActions_.append(viewMenu->addAction(fusecraftIcon(QStringLiteral("rows-taller")), QStringLiteral("&Taller Rows"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Equal), this, [this]() {
        waveformEditor_->setRowHeight(waveformEditor_->rowHeight() + 4);
        settingsChanged();
    }));
    vectorActions_.append(viewMenu->addAction(fusecraftIcon(QStringLiteral("rows-shorter")), QStringLiteral("S&horter Rows"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Minus), this, [this]() {
        waveformEditor_->setRowHeight(waveformEditor_->rowHeight() - 4);
        settingsChanged();
    }));
    viewMenu->addSeparator();

    actShowGrid_ = viewMenu->addAction(QStringLiteral("&Grid"));
    vectorActions_.append(actShowGrid_);
    actShowGrid_->setCheckable(true);
    actShowGrid_->setChecked(true);
    connect(actShowGrid_, &QAction::toggled, this, [this](bool on) {
        waveformEditor_->setShowGrid(on);
        settingsChanged();
    });

    vectorActions_.append(viewMenu->addAction(QStringLiteral("Grid Si&ze..."), this, &WaveformWindow::onGridSizeDialog));

    actWideSignals_ = viewMenu->addAction(QStringLiteral("&Wide Signals"));
    vectorActions_.append(actWideSignals_);
    actWideSignals_->setCheckable(true);
    actWideSignals_->setChecked(false);
    connect(actWideSignals_, &QAction::toggled, this, [this](bool on) {
        waveformEditor_->setWideSignals(on);
        settingsChanged();
    });

    actShowSigDef_ = viewMenu->addAction(QStringLiteral("&Signal Definitions"));
    vectorActions_.append(actShowSigDef_);
    actShowSigDef_->setCheckable(true);
    actShowSigDef_->setChecked(false);
    connect(actShowSigDef_, &QAction::toggled, this, [this](bool show) {
        sigDefView_->setVisible(show);
        if (show) refreshSignalDefinitionPane(waveformEditor_->selectedSignalIndex());
    });

    viewMenu->addSeparator();
    vectorActions_.append(viewMenu->addAction(QStringLiteral("Waveform &Colors..."), this, &WaveformWindow::onColorsDialog));
    actFollowAppearance_ = viewMenu->addAction(QStringLiteral("Use Application Colors"));
    actFollowAppearance_->setCheckable(true);
    connect(actFollowAppearance_, &QAction::toggled, this, [this](bool enabled) {
        followAppearance_ = enabled;
        refreshAppearance();
        settingsChanged();
    });
    DesktopTheme::addAppearanceMenu(viewMenu);

    // 4. Signal menu (WinSim.cnt: Add/Delete/Rename Signal, Bus Members, Set Bus, Add/Insert/Delete Vector, Message)
    QMenu *sigMenu = menuBar()->addMenu(QStringLiteral("&Signal"));
    QAction *actAddSig = sigMenu->addAction(fusecraftIcon(QStringLiteral("add-signal")), QStringLiteral("&Add Signal / Bus..."), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S), this, &WaveformWindow::onAddSignal);
    sigMenu->addAction(QStringLiteral("&Rename Signal..."), this, [this]() {
        onRenameSignal(waveformEditor_->selectedSignalIndex());
    });
    sigMenu->addAction(fusecraftIcon(QStringLiteral("delete-signal")), QStringLiteral("&Delete Signal"), this, [this]() {
        onDeleteSignal(waveformEditor_->selectedSignalIndex());
    });
    sigMenu->addAction(QStringLiteral("Move Signal &Up"), QKeySequence(Qt::ALT | Qt::Key_Up), this, [this]() {
        int idx = waveformEditor_->selectedSignalIndex();
        if (idx > 0) onMoveSignal(idx, idx - 1);
    });
    sigMenu->addAction(QStringLiteral("Move Signal Do&wn"), QKeySequence(Qt::ALT | Qt::Key_Down), this, [this]() {
        int idx = waveformEditor_->selectedSignalIndex();
        if (idx >= 0 && idx + 1 < doc_.signalsList.size()) onMoveSignal(idx, idx + 1);
    });

    sigMenu->addSeparator();
    sigMenu->addAction(QStringLiteral("Toggle &Bus Members"), this, [this]() {
        waveformEditor_->toggleBusExpanded(waveformEditor_->selectedSignalIndex());
    });
    sigMenu->addAction(QStringLiteral("Expand All Buses"), this, [this]() {
        waveformEditor_->setAllBusesExpanded(true);
    });
    sigMenu->addAction(QStringLiteral("Collapse All Buses"), this, [this]() {
        waveformEditor_->setAllBusesExpanded(false);
    });
    sigMenu->addAction(QStringLiteral("Set Bus &Value..."), QKeySequence(Qt::CTRL | Qt::Key_B), this, [this]() {
        int idx = waveformEditor_->selectedSignalIndex();
        if (idx >= 0 && idx < doc_.signalsList.size() && doc_.signalsList[idx].isBus()) {
            int v0, v1;
            waveformEditor_->selectedVectorRange(v0, v1);
            onSetBusValue(idx, v0, v1);
        }
    });

    sigMenu->addSeparator();
    QAction *actAddVec = sigMenu->addAction(fusecraftIcon(QStringLiteral("add-vector")), QStringLiteral("Add &Vectors..."), QKeySequence(Qt::CTRL | Qt::Key_I), this, &WaveformWindow::onAddVectorsDialog);
    sigMenu->addAction(QStringLiteral("D&uplicate Current Vector"), QKeySequence(Qt::CTRL | Qt::Key_D), this, [this]() {
        if (!doc_.vectors.isEmpty()) {
            pushUndoSnapshot(QStringLiteral("Duplicate Vector"));
            doc_.duplicateVector(waveformEditor_->cursorVector());
            waveformEditor_->refreshAll();
            refreshWindowTitle();
        }
    });
    sigMenu->addAction(fusecraftIcon(QStringLiteral("delete-vector")), QStringLiteral("De&lete Selected Vector(s)"), this, deleteSelectedVectors);
    sigMenu->addAction(QStringLiteral("Edit Vector &Message / Comment..."), this, [this]() {
        if (!doc_.vectors.isEmpty()) onEditVectorAnnotation(waveformEditor_->cursorVector());
    });

    // Quick state submenu under Signal menu as well
    sigMenu->addSeparator();
    QMenu *stateSub = sigMenu->addMenu(QStringLiteral("Set Selection State"));
    for (const auto &pair : {
             qMakePair(QLatin1Char('0'), "0 - Drive Input Low"),
             qMakePair(QLatin1Char('1'), "1 - Drive Input High"),
             qMakePair(QLatin1Char('L'), "L - Test Output Low"),
             qMakePair(QLatin1Char('H'), "H - Test Output High"),
             qMakePair(QLatin1Char('Z'), "Z - High Impedance"),
             qMakePair(QLatin1Char('X'), "X - Don't Care"),
             qMakePair(QLatin1Char('*'), "* - Simulator Determined"),
             qMakePair(QLatin1Char('P'), "P - Register Preload"),
             qMakePair(QLatin1Char('C'), "C - Clock (0-1-0)"),
             qMakePair(QLatin1Char('K'), "K - Clock (1-0-1)"),
         }) {
        stateSub->addAction(QString::fromLatin1(pair.second), this, [this, ch = pair.first]() {
            waveformEditor_->applyStateToSelection(ch);
        });
    }

    vectorActions_.append(sigMenu->actions());
    vectorActions_.append(stateSub->actions());

    // 5. Simulator menu (WinSim.cnt: Simulate F9, Compile & Simulate, Assign Simulator Results, Set Library)
    QMenu *simMenu = menuBar()->addMenu(QStringLiteral("S&imulator"));
    actSimulate_ = simMenu->addAction(fusecraftIcon(QStringLiteral("simulate")), QStringLiteral("&Simulate"), QKeySequence(Qt::Key_F9), this, [this]() {
        runSimulation(false, true);
    });
    actCompileSimulate_ = simMenu->addAction(fusecraftIcon(QStringLiteral("compile-simulate")), QStringLiteral("&Compile && Simulate"), QKeySequence(Qt::SHIFT | Qt::Key_F9), this, [this]() {
        runSimulation(true, true);
    });
    actTimingSimulate_ = simMenu->addAction(fusecraftIcon(QStringLiteral("simulate")), QStringLiteral("Run &Timing Simulation..."),
        QKeySequence(Qt::CTRL | Qt::Key_F9), this, &WaveformWindow::onRunTimingSimulation);
    actTimingSimulate_->setObjectName(QStringLiteral("RunTimingSimulation"));
    actCancelTiming_ = simMenu->addAction(QStringLiteral("Cancel Timing Simulation"), this, [this] {
        if (timingRunner_) timingRunner_->cancel();
    });
    actCancelTiming_->setObjectName(QStringLiteral("CancelTimingSimulation"));
    actCancelTiming_->setEnabled(false);
    simMenu->addSeparator();
    vectorActions_.append(simMenu->addAction(QStringLiteral("&Assign Simulator Results"), this, &WaveformWindow::onAssignSimulatorResults));
    simMenu->addSeparator();

    actSimulateJedec_ = simMenu->addAction(QStringLiteral("Simulate JEDEC &Fuse Map (-f)"));
    actSimulateJedec_->setObjectName(QStringLiteral("simulateJedec"));
    actSimulateJedec_->setCheckable(true);
    actSimulateJedec_->setChecked(simulateJedec_);
    connect(actSimulateJedec_, &QAction::toggled, this, [this](bool on) {
        simulateJedec_ = on;
        settingsChanged();
    });

    actAppendJed_ = simMenu->addAction(QStringLiteral("Append Vectors to &JEDEC (-j)"));
    actAppendJed_->setCheckable(true);
    actAppendJed_->setChecked(appendVectorsToJedec_);
    connect(actAppendJed_, &QAction::toggled, this, [this](bool on) {
        appendVectorsToJedec_ = on;
        settingsChanged();
    });

    actUsePldName_ = simMenu->addAction(QStringLiteral("Use PLD Filename for JEDEC (-&n)"));
    actUsePldName_->setCheckable(true);
    actUsePldName_->setChecked(usePldFilename_);
    connect(actUsePldName_, &QAction::toggled, this, [this](bool on) {
        usePldFilename_ = on;
        settingsChanged();
    });

    simMenu->addSeparator();
    simMenu->addAction(QStringLiteral("Set &Library..."), this, &WaveformWindow::onSetLibraryDialog);

    // 6. Window menu
    QMenu *winMenu = menuBar()->addMenu(QStringLiteral("&Window"));
    winMenu->addAction(QStringLiteral("&Waveform Editor"), QKeySequence(Qt::ALT | Qt::Key_1), this, [this]() {
        showVectorWaveforms();
    });
    winMenu->addAction(QStringLiteral("Timed &Recording"), QKeySequence(Qt::ALT | Qt::Key_5), this, [this] {
        if (timedDocument_.signalsList.isEmpty()) { onImportVcd(); return; }
        setWaveformMode(true);
        centralTabs_->setCurrentWidget(wavePage_);
    });
    winMenu->addAction(QStringLiteral("&Timing"), QKeySequence(Qt::ALT | Qt::Key_4), this, [this]() {
        centralTabs_->setCurrentWidget(timingPage_);
    });
    winMenu->addAction(QStringLiteral("Simulation &Listing (.SO)"), QKeySequence(Qt::ALT | Qt::Key_2), this, [this]() {
        centralTabs_->setCurrentWidget(soListingView_);
    });
    winMenu->addAction(QStringLiteral("Simulation &Source (.SI)"), QKeySequence(Qt::ALT | Qt::Key_3), this, [this]() {
        centralTabs_->setCurrentWidget(siPage_);
    });
    winMenu->addSeparator();
    winMenu->addAction(simConsoleDock_->toggleViewAction());
    winMenu->addSeparator();
    QAction *actCascade = winMenu->addAction(QStringLiteral("&Cascade"), this, [this]() {
        arrangeWindows(false, screen());
    });
    QAction *actTile = winMenu->addAction(QStringLiteral("&Tile"), this, [this]() {
        arrangeWindows(true, screen());
    });
    actCascade->setVisible(canArrangeWindows());
    actTile->setVisible(canArrangeWindows());
    // The open waveform windows are listed between these separators; see
    // rebuildWindowList().
    winMenu->addSeparator();
    windowListEnd_ = winMenu->addSeparator();
    QAction *actRetCupl = winMenu->addAction(fusecraftIcon(QStringLiteral("app-fusecraft")), QStringLiteral("Open Design in &Editor"), this, &WaveformWindow::onOpenDesignInEditor);
    actRetCupl->setObjectName(QStringLiteral("OpenDesignInEditor"));
    windowMenu_ = winMenu;
    connect(winMenu, &QMenu::aboutToShow, this, &WaveformWindow::rebuildWindowList);

    // 7. Help menu
    QMenu *helpMenu = menuBar()->addMenu(QStringLiteral("&Help"));
    Help::addHelpMenuActions(helpMenu, Help::Context::Simulator);
    helpMenu->addSeparator();
    helpMenu->addAction(QStringLiteral("&Waveform States && Shortcuts..."), this, &WaveformWindow::onShowQuickReference);
    auto *about = helpMenu->addAction(QStringLiteral("&About %1...").arg(QCoreApplication::applicationName()),
                                      this, &WaveformWindow::onAbout);
    about->setMenuRole(QAction::AboutRole);

    auto *tb = addToolBar(QStringLiteral("Workspace"));
    tb->setObjectName(QStringLiteral("WorkspaceToolbar"));
    tb->setMovable(false);
    tb->setIconSize(QSize(20, 20));
    tb->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    actNew->setIconText(QStringLiteral("New"));
    actOpen->setIconText(QStringLiteral("Open"));
    actSave->setIconText(QStringLiteral("Save"));
    actRetCupl->setIconText(QStringLiteral("Design"));
    actSimulate_->setIconText(QStringLiteral("Simulate"));
    actCompileSimulate_->setIconText(QStringLiteral("Build + Simulate"));
    for (QAction *a : {actNew, actOpen, actSave}) tb->addAction(a);
    tb->addSeparator();
    tb->addAction(actRetCupl);
    auto *spacer = new QWidget(tb);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    tb->addWidget(spacer);
    tb->addAction(actCompileSimulate_);
    tb->addAction(actSimulate_);
    if (auto *button = qobject_cast<QToolButton *>(tb->widgetForAction(actSimulate_)))
        button->setProperty("primary", true);

    actAddSig->setIconText(QStringLiteral("Signal"));
    actAddVec->setIconText(QStringLiteral("Vectors"));
    waveformToolbar_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    waveformToolbar_->addAction(actAddSig);
    waveformToolbar_->addAction(actAddVec);
    waveformToolbar_->addSeparator();
    for (QAction *a : {actZoomOut, actZoomIn, actZoomFit}) {
        waveformToolbar_->addAction(a);
        if (auto *button = qobject_cast<QToolButton *>(waveformToolbar_->widgetForAction(a)))
            button->setToolButtonStyle(Qt::ToolButtonIconOnly);
    }
    auto *waveSpacer = new QWidget(waveformToolbar_);
    waveSpacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    waveformToolbar_->addWidget(waveSpacer);
    mismatchLabel_ = new QLabel(waveformToolbar_);
    mismatchLabel_->setObjectName(QStringLiteral("WorkspaceSubtitle"));
    waveformToolbar_->addWidget(mismatchLabel_);
    actPreviousMismatch_ = viewMenu->addAction(QStringLiteral("Previous Mismatch"),
        QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E), this, [this] { navigateMismatch(true); });
    actNextMismatch_ = viewMenu->addAction(QStringLiteral("Next Mismatch"),
        QKeySequence(Qt::CTRL | Qt::Key_E), this, [this] { navigateMismatch(false); });
    actPreviousMismatch_->setIcon(fusecraftIcon(QStringLiteral("previous")));
    actNextMismatch_->setIcon(fusecraftIcon(QStringLiteral("next")));
    for (QAction *a : {actPreviousMismatch_, actNextMismatch_}) {
        waveformToolbar_->addAction(a);
        if (auto *button = qobject_cast<QToolButton *>(waveformToolbar_->widgetForAction(a)))
            button->setToolButtonStyle(Qt::ToolButtonIconOnly);
    }
    for (QToolBar *bar : {tb, waveformToolbar_}) {
        for (QAction *a : bar->actions()) {
            if (a->isSeparator() || a->text().isEmpty()) continue;
            QString tip = a->text();
            tip.remove(QLatin1Char('&'));
            if (!a->shortcut().isEmpty())
                tip += QStringLiteral(" (%1)").arg(a->shortcut().toString(QKeySequence::NativeText));
            a->setToolTip(tip);
        }
    }
}

void WaveformWindow::loadSettings() {
    loadSharedSettings();

    loadingSettings_ = true;
    QSettings s;
    s.beginGroup(kSettingsGroup);
    waveformEditor_->setCellWidth(s.value(QStringLiteral("View/cellWidth"), 36).toInt());
    bool wide = s.value(QStringLiteral("View/wideSignals"), false).toBool();
    actWideSignals_->setChecked(wide);
    waveformEditor_->setRowHeight(s.value(QStringLiteral("View/rowHeight"), wide ? 44 : 30).toInt());
    bool grid = s.value(QStringLiteral("View/showGrid"), true).toBool();
    actShowGrid_->setChecked(grid);
    loadingSettings_ = false;
}

void WaveformWindow::loadSharedSettings() {
    loadingSettings_ = true;
    QSettings s;
    s.beginGroup(kSettingsGroup);
    followAppearance_ = s.value(QStringLiteral("View/followAppearance"),
                                !s.contains(QStringLiteral("Colors/canvasBg"))).toBool();
    {
        const QSignalBlocker blocker(actFollowAppearance_);
        actFollowAppearance_->setChecked(followAppearance_);
    }
    if (!followAppearance_) {
        WaveformColorTheme theme = waveformEditor_->colorTheme();
        theme.load(s);
        waveformEditor_->setColorTheme(theme);
    }
    refreshAppearance();

    const QString storedLibrary = s.value(QStringLiteral("Simulator/libraryPath")).toString();
    customLibraryPath_ = LibrarySetting::migrate(storedLibrary, QCoreApplication::applicationDirPath());
    if (customLibraryPath_ != storedLibrary.trimmed()) {
        s.setValue(QStringLiteral("Simulator/libraryPath"), customLibraryPath_);
    }
    appendVectorsToJedec_ = s.value(QStringLiteral("Simulator/appendJedec"), false).toBool();
    usePldFilename_ = s.value(QStringLiteral("Simulator/usePldName"), false).toBool();
    simulateJedec_ = s.value(QStringLiteral("Simulator/simulateJedec"), false).toBool();
    actSimulateJedec_->setChecked(simulateJedec_);
    actAppendJed_->setChecked(appendVectorsToJedec_);
    actUsePldName_->setChecked(usePldFilename_);
    actPrintColors_->setChecked(s.value(QStringLiteral("Print/colors"), true).toBool());
    refreshLibraryLabel();
    loadingSettings_ = false;
    const QString missing = missingLibrary();
    if (!missing.isEmpty()) {
        QTimer::singleShot(0, this, [this, missing]() {
            auto *box = new QMessageBox(QMessageBox::Warning, QStringLiteral("Device Library Missing"),
                QStringLiteral("The device library chosen in Simulator Library & Options does not "
                               "exist:\n\n%1\n\nThe waveform editor uses %2 instead. Choose the library again, "
                               "or choose auto-detect to use the default library.")
                    .arg(QDir::toNativeSeparators(missing),
                         resolveActiveLibrary().isEmpty() ? QStringLiteral("no library")
                                                          : QDir::toNativeSeparators(resolveActiveLibrary())),
                QMessageBox::Ok, this);
            box->setObjectName(QStringLiteral("missingLibraryMessage"));
            box->setAttribute(Qt::WA_DeleteOnClose);
            box->open();
        });
    }
}

void WaveformWindow::saveSettings() const {
    QSettings s;
    s.beginGroup(kSettingsGroup);
    s.setValue(QStringLiteral("View/followAppearance"), followAppearance_);
    if (!followAppearance_) waveformEditor_->colorTheme().save(s);
    s.setValue(QStringLiteral("View/cellWidth"), waveformEditor_->cellWidth());
    s.setValue(QStringLiteral("View/rowHeight"), waveformEditor_->rowHeight());
    s.setValue(QStringLiteral("View/wideSignals"), waveformEditor_->wideSignals());
    s.setValue(QStringLiteral("View/showGrid"), waveformEditor_->showGrid());
    s.setValue(QStringLiteral("Simulator/libraryPath"), customLibraryPath_);
    s.setValue(QStringLiteral("Simulator/appendJedec"), appendVectorsToJedec_);
    s.setValue(QStringLiteral("Simulator/usePldName"), usePldFilename_);
    s.setValue(QStringLiteral("Simulator/simulateJedec"), simulateJedec_);
    s.setValue(QStringLiteral("Print/colors"), actPrintColors_->isChecked());
}

void WaveformWindow::settingsChanged() {
    if (loadingSettings_) return;
    saveSettings();
    for (WaveformWindow *w : windows()) {
        if (w != this) w->loadSharedSettings();
    }
}

void WaveformWindow::rebuildWindowList() {
    qDeleteAll(windowListActions_);
    windowListActions_.clear();
    const QList<WaveformWindow *> wins = windows();
    for (int i = 0; i < wins.size(); ++i) {
        WaveformWindow *w = wins[i];
        QString name = w->documentDisplayName();
        if (w->doc_.modified || w->siEditorDirty_) name += QStringLiteral(" *");
        name.replace(QLatin1Char('&'), QStringLiteral("&&"));
        auto *a = new QAction(i < 9 ? QStringLiteral("&%1 %2").arg(i + 1).arg(name) : name, windowMenu_);
        a->setCheckable(true);
        a->setChecked(w == this);
        connect(a, &QAction::triggered, this, [win = QPointer<WaveformWindow>(w)]() {
            if (!win) return;
            if (win->isMinimized()) win->showNormal();
            win->show();
            win->raise();
            win->activateWindow();
        });
        windowMenu_->insertAction(windowListEnd_, a);
        windowListActions_.append(a);
    }
}

void WaveformWindow::closeEvent(QCloseEvent *event) {
    if (timingRunner_ && timingRunner_->isRunning()) {
        closeAfterTiming_ = true;
        timingRunner_->cancel();
        event->ignore();
        return;
    }
    if (simulationRunning_) {
        // The simulation runs in a nested event loop of this window.
        statusBar()->showMessage(QStringLiteral("Wait for the simulation to finish before closing."), 4000);
        event->ignore();
        return;
    }
    if (!maybeSaveInteractive()) {
        event->ignore();
        return;
    }
    event->accept();
}

bool WaveformWindow::maybeSaveInteractive() {
    if (!doc_.modified && !siEditorDirty_) return true;
    const auto ans = QMessageBox::question(
        this, QStringLiteral("Save Changes"),
        QStringLiteral("Save changes to simulation '%1' before closing?")
            .arg(doc_.filePath.isEmpty() ? doc_.header.name : QFileInfo(doc_.filePath).fileName()),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (ans == QMessageBox::Save) return onFileSave();
    if (ans == QMessageBox::Cancel) return false;
    return true;
}

void WaveformWindow::pushUndoSnapshot(const QString &description) {
    Q_UNUSED(description);
    undoStack_.append(doc_);
    if (undoStack_.size() > 64) {
        undoStack_.removeFirst();
    }
    redoStack_.clear();
    actUndo_->setEnabled(true);
    actRedo_->setEnabled(false);
}

void WaveformWindow::undo() {
    if (undoStack_.isEmpty()) return;
    redoStack_.append(doc_);
    doc_ = undoStack_.takeLast();
    waveformEditor_->rebuildRows();
    refreshCompanionTabs();
    refreshWindowTitle();
    actUndo_->setEnabled(!undoStack_.isEmpty());
    actRedo_->setEnabled(true);
}

void WaveformWindow::redo() {
    if (redoStack_.isEmpty()) return;
    undoStack_.append(doc_);
    doc_ = redoStack_.takeLast();
    waveformEditor_->rebuildRows();
    refreshCompanionTabs();
    refreshWindowTitle();
    actUndo_->setEnabled(true);
    actRedo_->setEnabled(!redoStack_.isEmpty());
}

void WaveformWindow::copySelectedVectors() {
    if (doc_.vectors.isEmpty()) return;
    int v0, v1;
    waveformEditor_->selectedVectorRange(v0, v1);
    vectorClipboard_.clear();
    QStringList clipLines;
    for (int v = v0; v <= v1; ++v) {
        vectorClipboard_.append(doc_.vectors[v]);
        QString rowStr;
        for (const QString &pin : doc_.allOrderedPins()) {
            rowStr.append(doc_.pinState(v, pin));
        }
        clipLines.append(rowStr);
    }
    QApplication::clipboard()->setText(clipLines.join(QLatin1Char('\n')));
    statusBar()->showMessage(QStringLiteral("Copied %1 vector(s)").arg(vectorClipboard_.size()), 3000);
}

void WaveformWindow::pasteVectors() {
    if (vectorClipboard_.isEmpty()) return;
    pushUndoSnapshot(QStringLiteral("Paste Vectors"));
    int insertAt = doc_.vectors.isEmpty() ? 0 : (waveformEditor_->cursorVector() + 1);
    for (int i = 0; i < vectorClipboard_.size(); ++i) {
        doc_.vectors.insert(insertAt + i, vectorClipboard_[i]);
    }
    doc_.modified = true;
    waveformEditor_->refreshAll();
    refreshCompanionTabs();
    refreshWindowTitle();
}

namespace {

// Finds the next match in a text tab, wrapping around once.
bool findInTextEdit(QPlainTextEdit *ed, const QString &needle, bool caseSensitive,
                    bool wholeWords, bool backward) {
    if (needle.isEmpty()) return false;
    QTextDocument::FindFlags flags;
    if (caseSensitive) flags |= QTextDocument::FindCaseSensitively;
    if (wholeWords) flags |= QTextDocument::FindWholeWords;
    if (backward) flags |= QTextDocument::FindBackward;
    if (ed->find(needle, flags)) return true;

    const QTextCursor saved = ed->textCursor();
    QTextCursor wrap(ed->document());
    wrap.movePosition(backward ? QTextCursor::End : QTextCursor::Start);
    ed->setTextCursor(wrap);
    if (ed->find(needle, flags)) return true;
    ed->setTextCursor(saved);
    return false;
}

} // namespace

bool WaveformWindow::find(const QString &needle, FindDialog::Target target, bool caseSensitive,
                      bool wholeWords, bool backward) {
    bool found = false;
    QWidget *current = centralTabs_->currentWidget();
    if (current == soListingView_) {
        found = findInTextEdit(soListingView_, needle, caseSensitive, wholeWords, backward);
    } else if (current == siPage_) {
        found = findInTextEdit(siSourceEdit_, needle, caseSensitive, wholeWords, backward);
    } else if (current == wavePage_ && timedWaveformsActive()) {
        const Qt::CaseSensitivity cs = caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
        const QStringList selected = timedWaveform_->selectedSignals();
        int currentSignal = backward ? 0 : -1;
        for (int i = 0; i < timedDocument_.signalsList.size(); ++i)
            if (selected.contains(timedDocument_.signalsList[i].fullName)) { currentSignal = i; break; }
        const int count = int(timedDocument_.signalsList.size());
        for (int step = 1; !needle.isEmpty() && step <= count; ++step) {
            const int index = (currentSignal + (backward ? -step : step) + count) % count;
            const auto &signal = timedDocument_.signalsList[index];
            const bool matches = wholeWords ? signal.reference.compare(needle, cs) == 0 ||
                                              signal.fullName.compare(needle, cs) == 0
                                            : signal.fullName.contains(needle, cs);
            if (!matches) continue;
            timedWaveform_->setSelectedSignals({signal.fullName});
            found = true;
            break;
        }
    } else if (current == wavePage_) {
        switch (target) {
        case FindDialog::Target::SignalName:
            found = waveformEditor_->findSignal(needle, caseSensitive, wholeWords, backward);
            break;
        case FindDialog::Target::VectorNumber: {
            QString number = needle.trimmed();
            if (number.startsWith(QLatin1Char('#'))) number.remove(0, 1);
            bool ok = false;
            const int vec = number.toInt(&ok);
            found = ok && waveformEditor_->selectVector(vec - 1);
            break;
        }
        case FindDialog::Target::VectorText:
            found = waveformEditor_->findVectorText(needle, caseSensitive, wholeWords, backward);
            break;
        }
    }
    if (!found) {
        statusBar()->showMessage(QStringLiteral("'%1' not found").arg(needle), 4000);
    }
    return found;
}

FindDialog *WaveformWindow::findDialog() {
    if (!findDialog_) {
        findDialog_ = new FindDialog(this);
        // F3 and the other Find Next keys keep working while the box has focus.
        findDialog_->addActions({actFindNext_, actFindPrev_});
        connect(findDialog_, &FindDialog::findRequested, this, &WaveformWindow::findNext);
        updateFindScope();
    }
    return findDialog_;
}

void WaveformWindow::updateFindScope() {
    if (!findDialog_) return;
    const int idx = centralTabs_->currentIndex();
    const bool timed = centralTabs_->currentWidget() == wavePage_ && timedWaveformsActive();
    findDialog_->setScope(timed ? QStringLiteral("Timed recording signals") : centralTabs_->tabText(idx),
                          centralTabs_->currentWidget() == wavePage_ && !timed);
}

void WaveformWindow::onFind() {
    QString seed;
    if (centralTabs_->currentWidget() == soListingView_) {
        seed = soListingView_->textCursor().selectedText();
    } else if (centralTabs_->currentWidget() == siPage_) {
        seed = siSourceEdit_->textCursor().selectedText();
    }
    if (seed.contains(QChar::ParagraphSeparator)) seed.clear();
    findDialog()->focusFind(seed);
}

bool WaveformWindow::findNext(bool backward) {
    if (!findDialog_ || findDialog_->text().isEmpty()) {
        onFind();
        return false;
    }
    const bool found = find(findDialog_->text(), findDialog_->target(),
                            findDialog_->caseSensitive(), findDialog_->wholeWords(), backward);
    findDialog_->setStatus(found ? QString() : QStringLiteral("No match found."));
    return found;
}

bool WaveformWindow::openDocument(const QString &path, QString *errorOut) {
    if (path.endsWith(QStringLiteral(".vcd"), Qt::CaseInsensitive)) return importVcd(path, errorOut);
    if (!ProjectAccess::ensureFile(path, this, errorOut)) return false;
    SimDocument loaded;
    if (!loaded.loadFile(path, errorOut)) {
        return false;
    }
    adoptDocument(std::move(loaded));
    return true;
}

bool WaveformWindow::importVcd(const QString &path, QString *errorOut) {
    if (!ProjectAccess::ensureFile(path, this, errorOut)) return false;
    VcdDocument loaded;
    if (!loaded.loadFile(path, errorOut)) return false;
    adoptTimedDocument(std::move(loaded));
    return true;
}

void WaveformWindow::adoptTimedDocument(VcdDocument &&doc) {
    timedDocument_ = std::move(doc);
    timedWaveform_->setDocument(&timedDocument_);
    waveformMode_->parentWidget()->show();
    waveformMode_->setToolTip(QStringLiteral("The timed recording is read-only. Editable vectors are kept separately."));
    setWaveformMode(true);
    centralTabs_->setCurrentWidget(wavePage_);
    setRunStatus(QStringLiteral("Recording loaded"));
}

bool WaveformWindow::timedWaveformsActive() const {
    return waveformStack_ && waveformStack_->currentWidget() == timedWaveform_;
}

void WaveformWindow::setWaveformMode(bool timed) {
    timed = timed && !timedDocument_.signalsList.isEmpty();
    {
        const QSignalBlocker blocker(waveformMode_);
        waveformMode_->setCurrentIndex(timed ? 1 : 0);
    }
    waveformStack_->setCurrentWidget(timed ? static_cast<QWidget *>(timedWaveform_) : vectorPage_);
    for (QAction *action : vectorActions_) action->setEnabled(!timed);
    actUndo_->setEnabled(!timed && !undoStack_.isEmpty());
    actRedo_->setEnabled(!timed && !redoStack_.isEmpty());
    refreshWindowTitle();
    updateFindScope();
}

void WaveformWindow::showVectorWaveforms() {
    setWaveformMode(false);
    centralTabs_->setCurrentWidget(wavePage_);
}

void WaveformWindow::adoptDocument(SimDocument &&doc) {
    timedWaveform_->setDocument(nullptr);
    timedDocument_.clear();
    waveformMode_->parentWidget()->hide();
    setWaveformMode(false);
    undoStack_.clear();
    redoStack_.clear();
    actUndo_->setEnabled(false);
    actRedo_->setEnabled(false);

    doc_ = std::move(doc);
    setRunStatus(doc_.loadedFromWo ? QStringLiteral("Results loaded") : QStringLiteral("Ready"));
    siEditorDirty_ = false;
    waveformEditor_->setDocument(&doc_);
    refreshCompanionTabs();
    refreshSignalDefinitionPane(waveformEditor_->selectedSignalIndex());
    refreshWindowTitle();
}

bool WaveformWindow::saveDocument(QString *errorOut) {
    if (siEditorDirty_) {
        onApplySiSourceEdits();
    }
    if (doc_.filePath.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("No file path set for document.");
        return false;
    }
    QString targetPath = doc_.filePath;
    if (targetPath.endsWith(QStringLiteral(".wo"), Qt::CaseInsensitive)) {
        const QString existingSi = SimDocument::findCompanionFile(targetPath, QStringLiteral(".si"));
        if (!existingSi.isEmpty()) {
            targetPath = existingSi;
        } else {
            QFileInfo fi(targetPath);
            targetPath = fi.dir().filePath(fi.completeBaseName() + QStringLiteral(".si"));
        }
    }
    if (!ProjectAccess::ensureFile(targetPath, this, errorOut, true, true)) return false;
    if (!doc_.saveSiFile(targetPath, errorOut)) {
        return false;
    }
    refreshCompanionTabs();
    refreshWindowTitle();
    return true;
}

bool WaveformWindow::saveDocumentAs(const QString &path, QString *errorOut) {
    if (path.endsWith(QStringLiteral(".vcd"), Qt::CaseInsensitive)) {
        if (errorOut) *errorOut = QStringLiteral("A VCD recording cannot be overwritten with editable vectors. Save vectors as an .SI file.");
        return false;
    }
    if (!ProjectAccess::ensureFile(path, this, errorOut, true, true)) return false;
    if (siEditorDirty_) {
        onApplySiSourceEdits();
    }
    if (!doc_.saveSiFile(path, errorOut)) {
        return false;
    }
    refreshCompanionTabs();
    refreshWindowTitle();
    return true;
}

QString WaveformWindow::soListingText() const {
    return soListingView_->toPlainText();
}

QString WaveformWindow::siSourceText() const {
    return siSourceEdit_->toPlainText();
}

void WaveformWindow::refreshWindowTitle() {
    QString docName = documentDisplayName();
    if (doc_.modified || siEditorDirty_) {
        docName += QStringLiteral(" *");
    }
    setWindowTitle(QStringLiteral("%1 — %2 Waveforms [%3]").arg(
        docName, QCoreApplication::applicationName(),
        doc_.header.device.isEmpty() ? QStringLiteral("PLD") : doc_.header.device));
    refreshWorkspaceHeader();
}


void WaveformWindow::setRunStatus(const QString &text, const QString &tone) {
    runStatus_->setText(text);
    runStatus_->setProperty("tone", tone);
    runStatus_->style()->unpolish(runStatus_);
    runStatus_->style()->polish(runStatus_);
    runStatus_->update();
}

void WaveformWindow::refreshWorkspaceHeader() {
    if (!designTitle_) return;
    designTitle_->setText(documentDisplayName());
    designTitle_->setToolTip(timedWaveformsActive() ? timedDocument_.filePath : doc_.filePath);
    if (timedWaveformsActive()) {
        designDetails_->setText(QStringLiteral("Read-only recording  ·  %1 signals  ·  %2  ·  Editable vectors retained%3")
            .arg(timedDocument_.signalsList.size()).arg(timedDocument_.formatTime(timedDocument_.endTime))
            .arg(hasUnsavedChanges() ? QStringLiteral(" (unsaved)") : QString()));
    } else designDetails_->setText(QStringLiteral("%1  ·  %2 signals  ·  %3 vectors%4")
        .arg(doc_.header.device.isEmpty() ? QStringLiteral("Select a device") : doc_.header.device.toUpper())
        .arg(doc_.signalsList.size()).arg(doc_.vectors.size())
        .arg(doc_.modified || siEditorDirty_ ? QStringLiteral("  ·  Unsaved changes") : QString()));
    int errors = 0;
    for (const VectorRow &vector : doc_.vectors) errors += vector.errors.size();
    if (mismatchLabel_) mismatchLabel_->setText(errors
        ? QStringLiteral("%1 mismatches").arg(errors) : QStringLiteral("No mismatches"));
    if (actNextMismatch_) actNextMismatch_->setEnabled(errors > 0 && !timedWaveformsActive());
    if (actPreviousMismatch_) actPreviousMismatch_->setEnabled(errors > 0 && !timedWaveformsActive());
}

bool WaveformWindow::navigateMismatch(bool backward) {
    const int size = doc_.vectors.size();
    if (size == 0) return false;
    const int current = waveformEditor_->cursorVector();
    for (int step = 1; step <= size; ++step) {
        const int next = (current + (backward ? -step : step) + size) % size;
        if (doc_.vectors[next].errors.isEmpty()) continue;
        showVectorWaveforms();
        waveformEditor_->jumpToSignalAndVector(doc_.vectors[next].errors.first().pinName, next);
        waveformEditor_->setFocus();
        return true;
    }
    return false;
}

void WaveformWindow::refreshAppearance() {
    if (!waveformEditor_) return;
    if (followAppearance_) {
        waveformEditor_->setColorTheme(DesktopTheme::isDark()
            ? WaveformColorTheme::darkAnalyzer() : WaveformColorTheme::lightAnalyzer());
    }
    if (cursorStatusLabel_)
        cursorStatusLabel_->setVisible(statusBar()->currentMessage().isEmpty());
}

void WaveformWindow::changeEvent(QEvent *event) {
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::ApplicationPaletteChange)
        refreshAppearance();
}

void WaveformWindow::refreshCompanionTabs() {
    refreshTimingReport();
    // Update .SI source tab
    syncingSiEditor_ = true;
    siSourceEdit_->setPlainText(doc_.serializeSi());
    syncingSiEditor_ = false;
    siEditorDirty_ = false;

    // Update .SO listing tab if companion .so exists
    if (!doc_.filePath.isEmpty()) {
        const QString soPath = SimDocument::findCompanionFile(doc_.filePath, QStringLiteral(".so"));
        if (!soPath.isEmpty()) {
            QFile sf(soPath);
            if (sf.open(QIODevice::ReadOnly)) {
                soListingView_->setPlainText(QString::fromLatin1(sf.readAll()));
                return;
            }
        }
    }
    if (soListingView_->toPlainText().isEmpty()) {
        soListingView_->setPlainText(
            QStringLiteral("No .SO simulation listing file found yet.\nRun Simulator -> Simulate (F9) to generate listing."));
    }
}

void WaveformWindow::refreshTimingReport() {
    timingView_->setDeviceContext(doc_.header.device);
    QStringList bases;
    if (!doc_.filePath.isEmpty()) {
        bases.append(doc_.filePath);
        const QString name = doc_.header.name.trimmed();
        if (!name.isEmpty() && QFileInfo(name).fileName() == name)
            bases.append(QFileInfo(doc_.filePath).dir().filePath(name + QStringLiteral(".si")));
    }
    TimingReport report;
    QString error, pldPath;
    for (const auto &base : bases) {
        if (pldPath.isEmpty()) pldPath = companionDesign(base);
        for (const auto &suffix : {QStringLiteral(".fit"), QStringLiteral(".tal")}) {
            const QString path = SimDocument::findCompanionFile(base, suffix);
            if (path.isEmpty() || !ProjectAccess::ensureFile(path, this, nullptr, false)) continue;
            report = TimingReport::load(path, &error);
            if (report.recognized()) break;
        }
        if (report.recognized()) break;
    }
    if (report.recognized()) {
        if (!pldPath.isEmpty() && QFileInfo(report.sourcePath).lastModified() < QFileInfo(pldPath).lastModified())
            report.notes.prepend(QStringLiteral("The design has changed since this report. Recompile to refresh timing."));
        timingView_->setReport(report);
    } else {
        timingView_->clear(error.isEmpty()
            ? QStringLiteral("No timing report is available. Compile with the fitter's timing report option enabled.") : error);
    }

    const QString libraryPath = resolveActiveLibrary();
    if (!libraryPath.isEmpty() && (timingDeviceLibrary_.libraryPath() != QFileInfo(libraryPath).canonicalFilePath()
                                  || !timingDeviceLibrary_.isLoaded()))
        timingDeviceLibrary_.loadLibrary(libraryPath);
    const DeviceInfo device = timingDeviceLibrary_.findDevice(doc_.header.device);
    QString source;
    // PALASM and ABEL-HDL pins are read from the CUPL text of the last build.
    const QString cuplPath = VerilogProject::isTranslated(pldPath) ? VerilogProject::cuplText(pldPath) : pldPath;
    if (!pldPath.isEmpty() && ProjectAccess::ensureFile(cuplPath, this, nullptr, false)) {
        QFile file(cuplPath);
        if (file.open(QIODevice::ReadOnly)) source = QString::fromLatin1(file.readAll());
    }
    if (VerilogProject::isSource(pldPath)) {
        QMap<int, SourcePin> pins;
        for (auto it = doc_.pinMeta.cbegin(); it != doc_.pinMeta.cend(); ++it) {
            bool valid = false;
            const int pin = it->pinNumber.toInt(&valid);
            if (!valid || pin < 1 || pin > device.pins) continue;
            SourcePin mapped;
            mapped.name = doc_.displayPinName(it.key());
            mapped.symbol = it->name;
            mapped.output = it->isOutput;
            pins.insert(pin, mapped);
        }
        timingPinDiagram_->setMappedDesign(doc_.header.device, device.pins, device.packageGroup, pins);
    } else {
        timingPinDiagram_->setDesign(doc_.header.device, device.pins, device.packageGroup, source);
    }
}

void WaveformWindow::refreshSignalDefinitionPane(int sigIndex) {
    if (sigIndex < 0 || sigIndex >= doc_.signalsList.size()) {
        sigDefView_->setPlainText(QStringLiteral("Select a signal to inspect its pin assignment and compiled equations."));
        return;
    }

    const SignalItem &sig = doc_.signalsList[sigIndex];
    QStringList lines;
    lines.append(QStringLiteral("Signal: %1   |   Type: %2   |   Width: %3 bit(s)")
                     .arg(sig.displayLabel(),
                          sig.isBus() ? QStringLiteral("Bus") : (doc_.isSignalOutput(sig) ? QStringLiteral("Output") : QStringLiteral("Input")))
                     .arg(sig.width()));

    if (sig.isBus()) {
        lines.append(QStringLiteral("Members (MSB..LSB): [%1]").arg(sig.members.join(QStringLiteral(", "))));
    }

    for (const QString &m : sig.members) {
        auto it = doc_.pinMeta.find(m.toLower());
        if (it != doc_.pinMeta.end()) {
            QString headerLine = QStringLiteral("• %1").arg(m);
            if (!it->pinNumber.isEmpty()) headerLine += QStringLiteral(" (Pin %1)").arg(it->pinNumber);
            if (it->activeLowInDesign) headerLine += QStringLiteral(" [Active-Low in PLD]");
            lines.append(headerLine);
            if (!it->equation.isEmpty()) {
                for (const QString &eqL : it->equation.split(QLatin1Char('\n'))) {
                    lines.append(QStringLiteral("    ") + eqL);
                }
            }
        }
    }

    sigDefView_->setPlainText(lines.join(QLatin1Char('\n')));
}

void WaveformWindow::populateDiagnosticsFromLog(const QString &logText, bool succeeded) {
    diagList_->clear();

    // Parse CSIM vector number context (e.g. "0002: C000  LLLH L") and "[0019sa] ..." lines
    const QStringList lines = logText.split(QRegularExpression(QStringLiteral("\r?\n")));
    int currentVecIdx = -1;
    static const QRegularExpression reVecNum(QStringLiteral("^(\\d{4}):\\s+"));
    static const QRegularExpression reDiag(QStringLiteral("^\\[(\\d{4}[A-Za-z]{2})\\]\\s*(.+)$"));
    static const QRegularExpression reMismatchSig(QStringLiteral("for\\s+([A-Za-z0-9_\\.]+)\\s*$"));

    for (const QString &line : lines) {
        const QString trimmed = line.trimmed();
        auto mv = reVecNum.match(trimmed);
        if (mv.hasMatch()) {
            currentVecIdx = mv.captured(1).toInt() - 1;
            continue;
        }
        auto md = reDiag.match(trimmed);
        if (md.hasMatch()) {
            const QString code = md.captured(1);
            const QString msg = md.captured(2);
            QString sigName;
            auto ms = reMismatchSig.match(msg);
            if (ms.hasMatch()) sigName = ms.captured(1);

            const QString label = (currentVecIdx >= 0)
                                      ? QStringLiteral("[Vec %1] [%2] %3")
                                            .arg(currentVecIdx + 1, 4, 10, QLatin1Char('0'))
                                            .arg(code, msg)
                                      : QStringLiteral("[%1] %2").arg(code, msg);
            auto *item = new QListWidgetItem(label, diagList_);
            item->setForeground(DesktopTheme::isDark() ? QColor(248, 113, 113) : QColor(180, 45, 55));
            item->setData(Qt::UserRole, currentVecIdx);
            item->setData(Qt::UserRole + 1, sigName);
        }
    }

    if (diagList_->count() == 0) {
        auto *okItem = new QListWidgetItem(
            succeeded ? QStringLiteral("Passed · %1 vectors, no errors").arg(doc_.vectors.size())
                      : QStringLiteral("Run failed. See the output for details."),
            diagList_);
        if (succeeded)
            okItem->setForeground(DesktopTheme::isDark() ? QColor(74, 222, 128) : QColor(29, 120, 85));
        okItem->setData(Qt::UserRole, -1);
    }
}

bool WaveformWindow::runSimulation(bool compileFirst, bool interactive, QString *logOut) {
    if (simulationRunning_ || (timingRunner_ && timingRunner_->isRunning())) {
        if (logOut) *logOut = QStringLiteral("A simulation is already running in this window.");
        return false;
    }
    showVectorWaveforms();
    simulationRunning_ = true;
    bool started = false;
    bool succeeded = false;
    const auto clearRunning = qScopeGuard([this, &started, &succeeded]() {
        simulationRunning_ = false;
        actSimulate_->setEnabled(true);
        actCompileSimulate_->setEnabled(true);
        if (started) {
            setRunStatus(succeeded ? QStringLiteral("Passed") : QStringLiteral("Failed"),
                         succeeded ? QStringLiteral("success") : QStringLiteral("error"));
            if (!succeeded) simConsoleDock_->show();
        }
    });

    if (siEditorDirty_) {
        onApplySiSourceEdits();
    }

    if (doc_.filePath.isEmpty()) {
        if (!interactive || !onFileSaveAs()) {
            if (logOut) *logOut = QStringLiteral("Cannot simulate unsaved document.");
            return false;
        }
    }

    QString folderError;
    if (!ProjectAccess::ensureDirectory(QFileInfo(doc_.filePath).absolutePath(), this, &folderError, interactive)) {
        if (logOut) *logOut = folderError;
        return false;
    }

    // Save the .si for csim only when it differs from the file on disk, so
    // an unchanged file keeps its own formatting
    QString saveErr;
    const bool needSave = doc_.modified || doc_.loadedFromWo || !QFileInfo::exists(doc_.filePath);
    if (needSave && !saveDocument(&saveErr)) {
        if (logOut) *logOut = saveErr;
        if (interactive) QMessageBox::critical(this, QStringLiteral("Save Error"), saveErr);
        return false;
    }

    const QFileInfo siInfo(doc_.filePath);
    const QString workDir = siInfo.absolutePath();
    const QString stem = siInfo.completeBaseName();
    const QString libPath = resolveActiveLibrary();
    libStatusLabel_->setText(libPath.isEmpty()
                                 ? QStringLiteral("Lib: (default)")
                                 : QStringLiteral("Lib: %1").arg(QFileInfo(libPath).fileName()));

    QString combinedLog;
    simConsoleOut_->clear();
    diagList_->clear();
    started = true;
    setRunStatus(compileFirst ? QStringLiteral("Building…") : QStringLiteral("Simulating…"));
    actSimulate_->setEnabled(false);
    actCompileSimulate_->setEnabled(false);

    auto runTool = [&](const QString &exe, const QStringList &args, int &exitCodeOut) -> bool {
        combinedLog += QStringLiteral("$ %1 %2\n").arg(exe, args.join(QLatin1Char(' ')));
        simConsoleOut_->appendPlainText(QStringLiteral("$ %1 %2").arg(exe, args.join(QLatin1Char(' '))));

        QProcess proc;
        proc.setWorkingDirectory(workDir);
        proc.setProcessChannelMode(QProcess::MergedChannels);
        QProcessEnvironment childEnvironment = QProcessEnvironment::systemEnvironment();
        if (!ProjectAccess::prepareChild(childEnvironment, &folderError)) {
            combinedLog += folderError;
            exitCodeOut = -1;
            return false;
        }
        proc.setProcessEnvironment(childEnvironment);

        if (!libPath.isEmpty()) {
            QProcessEnvironment env = childEnvironment;
            env.insert(QStringLiteral("LIBCUPL"), libPath);
            proc.setProcessEnvironment(env);
        }

        proc.start(exe, args);
        if (!proc.waitForStarted(5000)) {
            const QString err = QStringLiteral("Failed to launch '%1': %2").arg(exe, proc.errorString());
            combinedLog += err + QLatin1Char('\n');
            simConsoleOut_->appendPlainText(err);
            exitCodeOut = -1;
            return false;
        }

        if (interactive) {
            QEventLoop loop;
            connect(&proc, &QProcess::readyReadStandardOutput, &loop, [&]() {
                const QString chunk = QString::fromLatin1(proc.readAllStandardOutput());
                combinedLog += chunk;
                simConsoleOut_->moveCursor(QTextCursor::End);
                simConsoleOut_->insertPlainText(chunk);
            });
            connect(&proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                    &loop, &QEventLoop::quit);
            loop.exec();
        } else {
            proc.waitForFinished(30000);
        }

        const QString rem = QString::fromLatin1(proc.readAllStandardOutput());
        if (!rem.isEmpty()) {
            combinedLog += rem;
            simConsoleOut_->moveCursor(QTextCursor::End);
            simConsoleOut_->insertPlainText(rem);
        }
        exitCodeOut = (proc.exitStatus() == QProcess::NormalExit) ? proc.exitCode() : -1;
        return proc.exitStatus() == QProcess::NormalExit;
    };

    // Equation simulation can build its missing ABS. Fuse-map simulation
    // uses the existing JEDEC unless Compile & Simulate was requested.
    const QString existingAbs = SimDocument::findCompanionFile(doc_.filePath, QStringLiteral(".abs"));
    const QString companionPld = companionDesign(doc_.filePath);
    if ((compileFirst || (!simulateJedec_ && existingAbs.isEmpty())) && !companionPld.isEmpty()) {
        const QString cuplBin = findCliBinary(QStringLiteral("cupl"));
        if (cuplBin.isEmpty()) {
            const QString msg = QStringLiteral("Could not find 'cupl' compiler binary to build the design.");
            if (logOut) *logOut = msg;
            if (interactive) QMessageBox::warning(this, QStringLiteral("CUPL Not Found"), msg);
            return false;
        }
        QStringList cuplArgs = {QStringLiteral("-ja"), QStringLiteral("-m1")};
        if (usePldFilename_ || QFileInfo(companionPld).completeBaseName().compare(doc_.header.name, Qt::CaseInsensitive) != 0) {
            cuplArgs.append(QStringLiteral("-n"));
        }
        if (!libPath.isEmpty()) {
            cuplArgs << QStringLiteral("-u") << libPath;
        }
        if (VerilogProject::isSource(companionPld)) {
            VerilogProject project;
            QString error;
            if (!VerilogProject::load(companionPld, &project, &error) || !project.validate(companionPld, &error)) {
                if (logOut) *logOut = error;
                if (interactive) QMessageBox::warning(this, QStringLiteral("RTL Project"), error);
                return false;
            }
            cuplArgs << project.arguments(companionPld) << project.device;
        }
        cuplArgs.append(QFileInfo(companionPld).fileName());

        int cuplExit = 0;
        if (!runTool(cuplBin, cuplArgs, cuplExit) || cuplExit != 0) {
            populateDiagnosticsFromLog(combinedLog);
            if (logOut) *logOut = combinedLog;
            return false;
        }
    }

    if (simulateJedec_ && SimDocument::findCompanionFile(doc_.filePath, QStringLiteral(".jed")).isEmpty()) {
        const QString msg = QStringLiteral("No companion JEDEC file found. Build the design before simulating its fuse map.");
        simConsoleOut_->appendPlainText(msg);
        if (logOut) *logOut = msg;
        if (interactive) QMessageBox::warning(this, QStringLiteral("JEDEC File Not Found"), msg);
        return false;
    }

    const QString csimBin = findCliBinary(QStringLiteral("csim"));
    if (csimBin.isEmpty()) {
        const QString msg = QStringLiteral("Could not find sibling 'csim' simulator binary.");
        simConsoleOut_->appendPlainText(msg);
        if (logOut) *logOut = msg;
        if (interactive) QMessageBox::critical(this, QStringLiteral("CSIM Not Found"), msg);
        return false;
    }

    QString flagStr = QStringLiteral("-lw");
    if (simulateJedec_) flagStr += QLatin1Char('f');
    if (appendVectorsToJedec_) flagStr += QLatin1Char('j');
    if (usePldFilename_) flagStr += QLatin1Char('n');

    QStringList csimArgs = {flagStr};
    if (!libPath.isEmpty()) {
        csimArgs << QStringLiteral("-u") << libPath;
    }
    if (simulateJedec_ && !doc_.header.device.isEmpty()) csimArgs << doc_.header.device;
    csimArgs << stem;

    int csimExit = 0;
    const bool ranOk = runTool(csimBin, csimArgs, csimExit);

    // Reload generated .wo waveform results (even if csimExit == 1 due to #E expected-vs-actual mismatches!)
    const QString woPath = SimDocument::findCompanionFile(doc_.filePath, QStringLiteral(".wo"));
    if (!woPath.isEmpty()) {
        QString mergeErr;
        if (doc_.mergeSimulatedWo(woPath, &mergeErr)) {
            doc_.loadCompanionMetadata(doc_.filePath);
            waveformEditor_->rebuildRows();
            refreshSignalDefinitionPane(waveformEditor_->selectedSignalIndex());
        }
    }

    refreshCompanionTabs();
    populateDiagnosticsFromLog(combinedLog, ranOk && csimExit == 0);
    refreshWindowTitle();

    if (logOut) *logOut = combinedLog;
    succeeded = ranOk && (csimExit == 0);
    return succeeded;
}

void WaveformWindow::onRunTimingSimulation() {
    QSettings settings;
    bool accepted = false;
    const double nanoseconds = QInputDialog::getDouble(this, QStringLiteral("Run Timing Simulation"),
        QStringLiteral("Time between stimulus vectors (ns).\nUse a multiple of 0.004 ns (4 ps)."),
        settings.value(QStringLiteral("timing/vectorPeriodNs"), 100.0).toDouble(),
        0.004, 1000000000.0, 3, &accepted);
    if (!accepted) return;
    const quint64 period = static_cast<quint64>(qRound64(nanoseconds * 1000.0));
    QString error;
    if (!runTimingSimulation(period, true, &error)) {
        QMessageBox::warning(this, QStringLiteral("Timing Simulation"), error);
        return;
    }
    settings.setValue(QStringLiteral("timing/vectorPeriodNs"), nanoseconds);
}

bool WaveformWindow::runTimingSimulation(quint64 vectorPeriodPs, bool interactive, QString *errorOut) {
    if (vectorPeriodPs < 4 || vectorPeriodPs > 1000000000000ULL || vectorPeriodPs % 4) {
        if (errorOut) *errorOut = QStringLiteral("Choose a multiple of 0.004 ns (4 ps) between 0.004 ns and 1 second.");
        return false;
    }
    if (simulationRunning_ || timingRunner_->isRunning()) {
        if (errorOut) *errorOut = QStringLiteral("A simulation is already running in this window.");
        return false;
    }
    if (siEditorDirty_) {
        onApplySiSourceEdits();
        if (siEditorDirty_) {
            if (errorOut) *errorOut = QStringLiteral("Correct the test-vector source before running timing simulation.");
            return false;
        }
    }
    if (doc_.filePath.isEmpty() && (!interactive || !onFileSaveAs())) {
        if (errorOut) *errorOut = QStringLiteral("Save the simulation input next to its CUPL design first.");
        return false;
    }
    QString source = companionDesign(doc_.filePath);
    if (source.isEmpty() && !doc_.header.name.isEmpty())
        source = companionDesign(QFileInfo(doc_.filePath).dir().filePath(doc_.header.name));
    if (source.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("No companion CUPL, PALASM, ABEL-HDL, Verilog or VHDL source was found for these vectors.");
        return false;
    }
    if (!ProjectAccess::ensureDirectory(QFileInfo(source).absolutePath(), this, errorOut, interactive)) return false;
    TimingSimulationOptions options;
    options.sourcePath = source;
    options.simulationPath = doc_.filePath;
    options.compilerProgram = findCliBinary(QStringLiteral("cupl"));
    options.libraryPath = resolveActiveLibrary();
    if (VerilogProject::isSource(source)) {
        VerilogProject project;
        if (!VerilogProject::load(source, &project, errorOut) || !project.validate(source, errorOut)) return false;
        options.compilerArguments << QStringLiteral("-j");
        if (!options.libraryPath.isEmpty()) options.compilerArguments << QStringLiteral("-u") << options.libraryPath;
        options.compilerArguments << project.arguments(source) << project.device;
        options.projectDirectory = QFileInfo(source).absolutePath();
    }
    options.vectorPeriodPs = vectorPeriodPs;
    options.outputPath = QFileInfo(source).dir().filePath(QFileInfo(source).completeBaseName() + QStringLiteral(".timing.vcd"));
    const QDir app(QCoreApplication::applicationDirPath());
    const QStringList cells = {QDir(QFileInfo(options.libraryPath).absolutePath()).filePath(QStringLiteral("verilog/atf150x_cells.v")),
        app.filePath(QStringLiteral("../Resources/share/fusecraft/verilog/atf150x_cells.v")),
        app.filePath(QStringLiteral("../share/fusecraft/verilog/atf150x_cells.v"))};
    for (const QString &path : cells) if (QFileInfo(path).isFile()) { options.cellsPath = path; break; }
    if (!ProjectAccess::prepareChild(options.environment, errorOut)) return false;
    timingInteractive_ = interactive;
    simConsoleOut_->clear();
    simConsoleDock_->show();
    if (!timingRunner_->start(options, doc_, errorOut)) return false;
    if (timingRunner_->isRunning()) {
        actSimulate_->setEnabled(false);
        actCompileSimulate_->setEnabled(false);
        actTimingSimulate_->setEnabled(false);
        actCancelTiming_->setEnabled(true);
    }
    return true;
}

void WaveformWindow::onFileNew() {
    SimDocument fresh = SimDocument::createDefaultNew();
    fresh.header.designer = defaultDesignerName();
    DesignPropertiesDialog dlg(fresh.header, fresh.fileBase, this);
    if (dlg.exec() != QDialog::Accepted) return;

    fresh.header = dlg.headerResult();
    fresh.fileBase = dlg.baseResult();
    fresh.hasExplicitBase = (fresh.fileBase != BusRadix::Hex);
    fresh.modified = false;

    // A window that already holds a document keeps it; the new one opens in
    // a window of its own.
    WaveformWindow *target = isUntouched() ? this : newWindow(this);
    target->adoptDocument(std::move(fresh));
}

void WaveformWindow::onFileOpen() {
    const QString startDir = doc_.filePath.isEmpty() ? QString() : QFileInfo(doc_.filePath).absolutePath();
    const QString fn = QFileDialog::getOpenFileName(
        this, QStringLiteral("Open Simulation or Waveform File"), startDir,
        QStringLiteral("Simulation & Waveform Files (*.si *.SI *.wo *.WO *.vcd *.VCD);;Simulation Input (*.si *.SI);;Waveform Output (*.wo *.WO);;Timed Recording (*.vcd *.VCD);;All Files (*)"));
    if (fn.isEmpty()) return;

    QString err;
    if (!openInWindow(fn, this, &err)) {
        QMessageBox::critical(this, QStringLiteral("Error Opening File"), err);
    }
}

void WaveformWindow::onImportVcd() {
    const QString startDir = doc_.filePath.isEmpty() ? QString() : QFileInfo(doc_.filePath).absolutePath();
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Import VCD Recording"), startDir,
                                                    QStringLiteral("VCD Recordings (*.vcd *.VCD);;All Files (*)"));
    if (path.isEmpty()) return;
    QString error;
    if (!importVcd(path, &error)) QMessageBox::critical(this, QStringLiteral("Import Error"), error);
}

bool WaveformWindow::onFileSave() {
    if (doc_.filePath.isEmpty() || doc_.loadedFromWo) {
        return onFileSaveAs();
    }
    QString err;
    if (!saveDocument(&err)) {
        QMessageBox::critical(this, QStringLiteral("Save Error"), err);
        return false;
    }
    statusBar()->showMessage(QStringLiteral("Saved %1").arg(doc_.filePath), 3000);
    return true;
}

bool WaveformWindow::onFileSaveAs() {
    QString suggested = doc_.filePath;
    if (suggested.isEmpty()) {
        suggested = (doc_.header.name.isEmpty() ? QStringLiteral("design") : doc_.header.name) + QStringLiteral(".si");
    } else if (suggested.endsWith(QStringLiteral(".wo"), Qt::CaseInsensitive)) {
        QFileInfo fi(suggested);
        suggested = fi.dir().filePath(fi.completeBaseName() + QStringLiteral(".si"));
    }

    const QString fn = QFileDialog::getSaveFileName(
        this, QStringLiteral("Save Simulation Input (.SI)"), suggested,
        QStringLiteral("CUPL Simulation Files (*.si *.SI);;All Files (*)"));
    if (fn.isEmpty()) return false;
    ProjectAccess::selectedSaveFile(fn);

    QString err;
    if (!saveDocumentAs(fn, &err)) {
        QMessageBox::critical(this, QStringLiteral("Save Error"), err);
        return false;
    }
    statusBar()->showMessage(QStringLiteral("Saved %1").arg(doc_.filePath), 3000);
    return true;
}

void WaveformWindow::onDesignProperties() {
    DesignPropertiesDialog dlg(doc_.header, doc_.fileBase, this);
    if (dlg.exec() == QDialog::Accepted) {
        pushUndoSnapshot(QStringLiteral("Edit Design Properties"));
        doc_.header = dlg.headerResult();
        doc_.fileBase = dlg.baseResult();
        doc_.hasExplicitBase = (doc_.fileBase != BusRadix::Hex);
        doc_.modified = true;
        refreshCompanionTabs();
        refreshWindowTitle();
    }
}

void WaveformWindow::onExportPng() {
    const QString fn = QFileDialog::getSaveFileName(
        this, QStringLiteral("Export Waveform Image (PNG)"),
        (doc_.header.name.isEmpty() ? QStringLiteral("waveform") : doc_.header.name) + QStringLiteral(".png"),
        QStringLiteral("PNG Images (*.png);;All Files (*)"));
    if (fn.isEmpty()) return;

    QString err;
    const bool ok = timedWaveformsActive() ? currentWaveformImage(false).save(fn, "PNG")
                                         : waveformEditor_->exportPng(fn, &err);
    if (!ok) {
        if (err.isEmpty()) err = QStringLiteral("Cannot write the waveform image.");
        QMessageBox::critical(this, QStringLiteral("Export Error"), err);
        return;
    }
    statusBar()->showMessage(QStringLiteral("Exported PNG to %1").arg(fn), 4000);
}

void WaveformWindow::onExportPdf() {
    const QString fn = QFileDialog::getSaveFileName(
        this, QStringLiteral("Export Waveform Document (PDF)"),
        (doc_.header.name.isEmpty() ? QStringLiteral("waveform") : doc_.header.name) + QStringLiteral(".pdf"),
        QStringLiteral("PDF Documents (*.pdf);;All Files (*)"));
    if (fn.isEmpty()) return;

    QString err;
    bool ok;
    if (timedWaveformsActive()) {
        QPdfWriter writer(fn);
        writer.setPageOrientation(QPageLayout::Landscape);
        writer.setTitle(documentDisplayName());
        QPainter painter(&writer);
        ok = painter.isActive();
        if (ok) {
            const QImage image = currentWaveformImage(!printColors());
            const QSize size = image.size().scaled(painter.viewport().size(), Qt::KeepAspectRatio);
            painter.drawImage(QRect(painter.viewport().topLeft(), size), image);
            ok = painter.end();
        } else err = QStringLiteral("Cannot write the waveform PDF.");
    } else ok = waveformEditor_->exportPdf(fn, &err, printColors());
    if (!ok) {
        QMessageBox::critical(this, QStringLiteral("Export Error"), err);
        return;
    }
    statusBar()->showMessage(QStringLiteral("Exported PDF to %1").arg(fn), 4000);
}

bool WaveformWindow::printColors() const {
    return actPrintColors_->isChecked();
}

void WaveformWindow::setPrintColors(bool on) {
    actPrintColors_->setChecked(on);
}

QImage WaveformWindow::currentWaveformImage(bool monochrome) {
    if (!timedWaveformsActive()) return waveformEditor_->renderToImage(256, monochrome);
    const QImage image = timedWaveform_->grab().toImage();
    return monochrome ? image.convertToFormat(QImage::Format_Grayscale8) : image;
}

void WaveformWindow::onPrint() {
#ifdef FUSECRAFT_HAS_PRINTSUPPORT
    QPrinter printer(QPrinter::HighResolution);
    printer.setPageOrientation(QPageLayout::Landscape);
    QPrintDialog dlg(&printer, this);
    if (dlg.exec() != QDialog::Accepted) return;

    QPainter painter(&printer);
    if (!painter.isActive()) return;
    const QImage img = currentWaveformImage(!printColors());
    const QRect area = painter.viewport();
    const QSize scaled = img.size().scaled(area.size(), Qt::KeepAspectRatio);
    painter.drawImage(QRect(area.topLeft(), scaled), img);
#else
    QMessageBox::information(this, QStringLiteral("Print"),
                             QStringLiteral("Printing requires Qt6::PrintSupport."));
#endif
}

void WaveformWindow::onAddSignal() {
    AddSignalDialog dlg(doc_, this);
    if (dlg.exec() != QDialog::Accepted) return;

    SignalItem item;
    bool beforeSelected = false;
    QString err;
    if (!dlg.buildSignalItem(item, beforeSelected, &err)) {
        QMessageBox::warning(this, QStringLiteral("Add Signal"), err);
        return;
    }

    pushUndoSnapshot(QStringLiteral("Add Signal"));
    const int insertPos = beforeSelected ? waveformEditor_->selectedSignalIndex() : -1;
    if (!doc_.addSignal(item, insertPos, QLatin1Char('\0'), &err)) {
        undoStack_.removeLast();
        QMessageBox::warning(this, QStringLiteral("Add Signal"), err);
        return;
    }

    waveformEditor_->rebuildRows();
    refreshCompanionTabs();
    refreshWindowTitle();
}

void WaveformWindow::onRenameSignal(int sigIndex) {
    if (sigIndex < 0 || sigIndex >= doc_.signalsList.size()) return;
    const SignalItem &sig = doc_.signalsList[sigIndex];

    bool ok = false;
    const QString input = QInputDialog::getText(
        this, QStringLiteral("Rename Signal"),
        QStringLiteral("Enter new name for signal '%1' (prefix with '!' for active-low):").arg(sig.displayLabel()),
        QLineEdit::Normal, sig.displayLabel(), &ok);
    if (!ok || input.trimmed().isEmpty()) return;

    pushUndoSnapshot(QStringLiteral("Rename Signal"));
    QString err;
    if (!doc_.renameSignal(sigIndex, input, sig.activeLow, &err)) {
        undoStack_.removeLast();
        QMessageBox::warning(this, QStringLiteral("Rename Signal"), err);
        return;
    }

    waveformEditor_->rebuildRows();
    refreshCompanionTabs();
    refreshWindowTitle();
}

void WaveformWindow::onDeleteSignal(int sigIndex) {
    if (sigIndex < 0 || sigIndex >= doc_.signalsList.size()) return;
    if (doc_.signalsList.size() <= 1) {
        QMessageBox::information(this, QStringLiteral("Delete Signal"),
                                 QStringLiteral("At least one signal must remain in ORDER:."));
        return;
    }
    pushUndoSnapshot(QStringLiteral("Delete Signal"));
    doc_.deleteSignal(sigIndex);
    waveformEditor_->rebuildRows();
    refreshCompanionTabs();
    refreshWindowTitle();
}

void WaveformWindow::onMoveSignal(int fromIdx, int toIdx) {
    if (fromIdx < 0 || toIdx < 0 || fromIdx >= doc_.signalsList.size() || toIdx >= doc_.signalsList.size()) return;
    pushUndoSnapshot(QStringLiteral("Reorder Signal"));
    doc_.moveSignal(fromIdx, toIdx);
    waveformEditor_->rebuildRows();
    waveformEditor_->jumpToSignalAndVector(doc_.signalsList[toIdx].name, waveformEditor_->cursorVector());
    refreshCompanionTabs();
    refreshWindowTitle();
}

void WaveformWindow::onSetBusValue(int sigIndex, int startVec, int endVec) {
    if (sigIndex < 0 || sigIndex >= doc_.signalsList.size()) return;
    if (doc_.vectors.isEmpty()) return;

    SetBusValueDialog dlg(doc_, sigIndex, startVec, endVec, this);
    if (dlg.exec() != QDialog::Accepted) return;

    pushUndoSnapshot(QStringLiteral("Set Bus Value"));
    QString err;
    if (!doc_.setBusValueFromString(sigIndex, dlg.startVector(), dlg.endVector(),
                                    dlg.valueText(), dlg.radix(), dlg.driveAsOutput(), &err)) {
        undoStack_.removeLast();
        QMessageBox::warning(this, QStringLiteral("Invalid Bus Value"), err);
        return;
    }
    doc_.signalsList[sigIndex].displayRadix = dlg.radix();
    waveformEditor_->refreshAll();
    refreshCompanionTabs();
    refreshWindowTitle();
}

void WaveformWindow::onAddVectorsDialog() {
    AddVectorDialog dlg(waveformEditor_->cursorVector(), doc_.vectors.size(), this);
    if (dlg.exec() != QDialog::Accepted) return;

    pushUndoSnapshot(QStringLiteral("Add Vectors"));
    int pos = doc_.vectors.size();
    if (dlg.positionResult() == AddVectorDialog::Position::InsertBeforeCursor) {
        pos = waveformEditor_->cursorVector();
    } else if (dlg.positionResult() == AddVectorDialog::Position::InsertAfterCursor) {
        pos = qMin(doc_.vectors.size(), waveformEditor_->cursorVector() + 1);
    }

    const auto mode = dlg.initModeResult();
    if (mode == AddVectorDialog::InitMode::CopyNeighbor) {
        doc_.insertVector(pos, dlg.countResult(), QLatin1Char('0'), QLatin1Char('*'), true);
    } else if (mode == AddVectorDialog::InitMode::AllDontCare) {
        doc_.insertVector(pos, dlg.countResult(), QLatin1Char('X'), QLatin1Char('X'), false);
    } else {
        doc_.insertVector(pos, dlg.countResult(), QLatin1Char('0'), QLatin1Char('*'), false);
    }

    waveformEditor_->refreshAll();
    refreshCompanionTabs();
    refreshWindowTitle();
}

void WaveformWindow::onEditVectorAnnotation(int vecIndex) {
    if (vecIndex < 0 || vecIndex >= doc_.vectors.size()) return;
    VectorRow &vr = doc_.vectors[vecIndex];
    VectorAnnotationDialog dlg(vecIndex, vr.comment, vr.messagesBefore, this);
    if (dlg.exec() != QDialog::Accepted) return;

    pushUndoSnapshot(QStringLiteral("Edit Vector Annotation"));
    vr.comment = dlg.commentResult();
    vr.messagesBefore = dlg.messagesResult();
    doc_.modified = true;
    waveformEditor_->refreshAll();
    refreshCompanionTabs();
    refreshWindowTitle();
}

void WaveformWindow::onGridSizeDialog() {
    GridSizeDialog dlg(waveformEditor_->cellWidth(), waveformEditor_->rowHeight(),
                       waveformEditor_->showGrid(), waveformEditor_->wideSignals(), this);
    if (dlg.exec() != QDialog::Accepted) return;

    actWideSignals_->setChecked(dlg.wideSignals());
    actShowGrid_->setChecked(dlg.showGrid());
    waveformEditor_->setCellWidth(dlg.cellWidth());
    waveformEditor_->setRowHeight(dlg.rowHeight());
    settingsChanged();
}

void WaveformWindow::onColorsDialog() {
    WaveformColorsDialog dlg(waveformEditor_->colorTheme(), this);
    if (dlg.exec() == QDialog::Accepted) {
        followAppearance_ = false;
        const QSignalBlocker blocker(actFollowAppearance_);
        actFollowAppearance_->setChecked(false);
        waveformEditor_->setColorTheme(dlg.themeResult());
        settingsChanged();
    }
}

void WaveformWindow::onSetLibraryDialog() {
    SetLibraryDialog dlg(LibrarySetting::isDefault(customLibraryPath_) ? QString() : customLibraryPath_,
                         discoverLibraryCandidates(), appendVectorsToJedec_, usePldFilename_, this);
    if (dlg.exec() == QDialog::Accepted) {
        customLibraryPath_ = LibrarySetting::forStorage(dlg.libraryPath(), QCoreApplication::applicationDirPath());
        appendVectorsToJedec_ = dlg.appendJedecFlag();
        usePldFilename_ = dlg.usePldNameFlag();
        actAppendJed_->setChecked(appendVectorsToJedec_);
        actUsePldName_->setChecked(usePldFilename_);
        refreshLibraryLabel();
        settingsChanged();
    }
}

QString WaveformWindow::missingLibrary() const {
    const QString chosen = customLibraryPath_.trimmed();
    return !LibrarySetting::isDefault(chosen) && !QFileInfo(chosen).isFile() ? chosen : QString();
}

void WaveformWindow::refreshLibraryLabel() {
    const QString lib = resolveActiveLibrary();
    const QString missing = missingLibrary();
    libStatusLabel_->setText((lib.isEmpty()
                                  ? QStringLiteral("Lib: (not found)")
                                  : QStringLiteral("Lib: %1").arg(QFileInfo(lib).fileName())) +
                             (missing.isEmpty() ? QString() : QStringLiteral(" - chosen library missing")));
    libStatusLabel_->setToolTip(missing.isEmpty()
        ? QDir::toNativeSeparators(lib)
        : QStringLiteral("The chosen library %1 does not exist; using %2")
              .arg(QDir::toNativeSeparators(missing), QDir::toNativeSeparators(lib)));
}

void WaveformWindow::onAssignSimulatorResults() {
    pushUndoSnapshot(QStringLiteral("Assign Simulator Results"));
    doc_.assignSimulatorResults();
    waveformEditor_->refreshAll();
    refreshCompanionTabs();
    refreshWindowTitle();
    statusBar()->showMessage(QStringLiteral("Assigned simulated outputs as expected test-vector values."), 4000);
}

void WaveformWindow::onApplySiSourceEdits() {
    SimDocument parsed;
    QString err;
    if (!parsed.loadSiText(siSourceEdit_->toPlainText(), doc_.filePath, &err)) {
        QMessageBox::warning(this, QStringLiteral(".SI Parse Error"), err);
        return;
    }
    pushUndoSnapshot(QStringLiteral("Edit .SI Source"));
    parsed.filePath = doc_.filePath;
    parsed.loadedFromWo = doc_.loadedFromWo;
    parsed.modified = true;
    doc_ = std::move(parsed);
    siEditorDirty_ = false;
    waveformEditor_->setDocument(&doc_);
    refreshWindowTitle();
    statusBar()->showMessage(QStringLiteral("Applied .SI source changes to waveform view."), 3000);
}

void WaveformWindow::onOpenDesignInEditor() {
    QString design;
    if (!doc_.filePath.isEmpty()) design = companionDesign(doc_.filePath);
    if (hooks().openInEditor) {
        hooks().openInEditor(design);
    } else {
        statusBar()->showMessage(QStringLiteral("No design editor in this program."), 4000);
    }
}

void WaveformWindow::onShowQuickReference() {
    QMessageBox::information(
        this, QStringLiteral("Waveform States & Shortcuts"),
        QStringLiteral(
            "<b>CUPL Test-Vector States:</b><br>"
            "• <b>0 / 1</b> — Drive Input Low / High<br>"
            "• <b>L / H</b> — Test Expected Output Low / High<br>"
            "• <b>C / K</b> — Clock Pulse (0→1→0 rising / 1→0→1 falling)<br>"
            "• <b>Z</b> — Test High-Impedance (Tri-state)<br>"
            "• <b>X / N</b> — Don't Care / Untested<br>"
            "• <b>*</b> — Simulator Determined (CSIM computes actual output)<br>"
            "• <b>P</b> — Register Preload<br><br>"
            "<b>Interactive Editing:</b><br>"
            "• Select any cell or drag a range and press <b>0 1 C K P L H Z X *</b><br>"
            "• <b>Ctrl + Left-Click</b> sets <b>*</b> (Simulator Determined)<br>"
            "• <b>Double-Click</b> toggles scalar state or opens <b>Set Bus Value</b><br>"
            "• <b>Shift + Click</b> on ruler sets measurement reference marker<br>"
            "• <b>F9</b> runs CSIM and reloads simulated <code>.wo</code> &amp; <code>.so</code>"));
}

void WaveformWindow::onAbout() {
    if (hooks().showAbout) {
        hooks().showAbout(this);
        return;
    }
    AboutDialog dialog(
        QCoreApplication::applicationName(), QStringLiteral("fusecraft"),
        tr("Simulate programmable logic and inspect digital waveforms."),
        tr("Create and edit test vectors, run simulations and compare "
           "expected outputs of logic designs."), {}, this);
    // Closing an informational dialog has no accepted/rejected action.
    (void)dialog.exec();
}

void WaveformWindow::setHooks(const Hooks &installed) {
    hooks() = installed;
}

WaveformWindow *WaveformWindow::windowFor(const QString &path) {
    const QFileInfo target(path);
    const QString canonical = target.canonicalFilePath();
    if (canonical.isEmpty()) return nullptr;
    const bool timed = target.suffix().compare(QStringLiteral("vcd"), Qt::CaseInsensitive) == 0;
    for (WaveformWindow *w : windows()) {
        const QString current = timed ? w->timedDocument_.filePath : w->doc_.filePath;
        if (!current.isEmpty() && QFileInfo(current).canonicalFilePath() == canonical) return w;
    }
    return nullptr;
}

int WaveformWindow::importLinSimSettings() {
    // The settings of the program linsim (organization LinCUPL, application
    // linsim), where it kept them; the application itself was LinCUPL then.
    QSettings old(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("LinCUPL"),
                  QStringLiteral("linsim"));
    return importLinSimSettings(old);
}

int WaveformWindow::importLinSimSettings(QSettings &old) {
    QSettings merged;
    const QString done = kSettingsGroup + QStringLiteral("/importedLinSimSettings");
    if (merged.value(done).toBool()) return 0;
    // The old settings are read, never changed or removed, so an older
    // version installed beside this one keeps them.
    old.setFallbacksEnabled(false);
    int copied = 0;
    for (const QString &key : old.allKeys()) {
        QString target;
        if (key.startsWith(QStringLiteral("View/")) || key.startsWith(QStringLiteral("Colors/")) ||
            key.startsWith(QStringLiteral("Simulator/")) || key.startsWith(QStringLiteral("Print/"))) {
            target = kSettingsGroup + QLatin1Char('/') + key;
        } else if (key == QStringLiteral("timing/vectorPeriodNs")) {
            target = key; // shared with the timing simulation of the main window
        } else {
            continue;
        }
        if (merged.contains(target)) continue;
        merged.setValue(target, old.value(key));
        ++copied;
    }
    merged.setValue(done, true);
    return copied;
}
