#pragma once

#include "WaveformDialogs.h"
#include "SimDocument.h"
#include "WaveformView.h"
#include "../common/vcd_document.h"
#include "../fusecraft/device_library.h"

#include <QMainWindow>

#include <functional>

class QAction;
class CuplHighlighter;
class QToolBar;
class QDockWidget;
class QComboBox;
class QLabel;
class QListWidget;
class QMenu;
class QPlainTextEdit;
class QScreen;
class QSettings;
class QSplitter;
class QStackedWidget;
class QTabWidget;
class PinDiagram;
class TimingWidget;
class TimedWaveformView;
class TimingSimulationRunner;

// The waveform editor of FuseCraft: the test vectors of a .si file, the
// simulated outputs of a .wo file or a timed .vcd recording, with the
// simulation listing, the source and the timing report.  Each document has a
// top-level window of its own, with its own menus.
class WaveformWindow : public QMainWindow {
    Q_OBJECT

public:
    // What the windows ask of the rest of the application: to show a design
    // in the editor (empty: just show the editor) and the About box.
    struct Hooks {
        std::function<void(const QString &design)> openInEditor;
        std::function<void(QWidget *parent)> showAbout;
    };
    static void setHooks(const Hooks &hooks);

    // Copies the settings of the former program linsim into the
    // application's settings, once, where the application has none of its
    // own; the old settings are left as they are.  Returns how many values
    // were copied.
    static int importLinSimSettings();
    // The same from the given settings (the self-test's own).
    static int importLinSimSettings(QSettings &old);
    // The window that shows path (its .si/.wo document, or its .vcd
    // recording), or nullptr.
    static WaveformWindow *windowFor(const QString &path);

    explicit WaveformWindow(QWidget *parent = nullptr);
    ~WaveformWindow() override;

    // Every document has its own top-level window.  windows() lists them in
    // the order they were opened; newWindow() shows a new one that deletes
    // itself when closed, placed next to placeNear.
    static QList<WaveformWindow *> windows();
    static WaveformWindow *newWindow(WaveformWindow *placeNear = nullptr);
    // Opens path in the window that already shows it, in origin when that
    // holds no document, or else in a new window.  Returns the window, or
    // nullptr when the file cannot be read.
    static WaveformWindow *openInWindow(const QString &path, WaveformWindow *origin, QString *errorOut = nullptr);
    // Window > Cascade / Tile: arranges the visible waveform windows on the
    // available area of screen.  Not offered where the platform does not let
    // applications place windows (Wayland).
    static void arrangeWindows(bool tile, QScreen *screen);
    static bool canArrangeWindows();
    // File > Save All: saves the document of every window with unsaved
    // changes.  Interactively an untitled document asks for a file name;
    // otherwise it cannot be saved and counts as a failure.
    static bool saveAll(bool interactive = true, QString *errorOut = nullptr);
    bool hasUnsavedChanges() const { return doc_.modified || siEditorDirty_; }

    // True while the window holds no document: an untitled, unchanged one.
    bool isUntouched() const;
    QString documentDisplayName() const;

    bool openDocument(const QString &path, QString *errorOut = nullptr);
    bool importVcd(const QString &path, QString *errorOut = nullptr);
    bool timedWaveformsActive() const;
    void showVectorWaveforms();
    bool saveDocument(QString *errorOut = nullptr);
    bool saveDocumentAs(const QString &path, QString *errorOut = nullptr);

    bool runSimulation(bool compileFirst = false, bool interactive = true, QString *logOut = nullptr);
    bool runTimingSimulation(quint64 vectorPeriodPs = 100000, bool interactive = true,
                             QString *errorOut = nullptr);

    SimDocument &document() { return doc_; }
    const SimDocument &document() const { return doc_; }
    WaveformEditorWidget *waveformEditor() const { return waveformEditor_; }
    TimingWidget *timingView() const { return timingView_; }
    TimedWaveformView *timedWaveformView() const { return timedWaveform_; }

    QString soListingText() const;
    QString siSourceText() const;
    QTabWidget *viewTabs() const { return centralTabs_; }
    QPlainTextEdit *soListingEditor() const { return soListingView_; }
    QPlainTextEdit *siSourceEditor() const { return siSourceEdit_; }

    // Find in the current tab: the waveform editor searches for target, the
    // .SO and .SI tabs for text.  Returns whether something was found.
    bool find(const QString &needle, FindDialog::Target target, bool caseSensitive,
              bool wholeWords, bool backward);
    FindDialog *findDialog();

    // File > Print Colors: whether Print and PDF export are in colour.
    bool navigateMismatch(bool backward);

    bool printColors() const;
    void setPrintColors(bool on);

    static QString findCliBinary(const QString &name);
    static QStringList discoverLibraryCandidates();
    // The library chosen in Simulator Library & Options if it no longer
    // exists (the window then uses the default library), else empty.
    QString missingLibrary() const;
    QString resolveActiveLibrary() const;
    void setCustomLibraryPath(const QString &libPath) { customLibraryPath_ = libPath; }

protected:
    void closeEvent(QCloseEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void setupUi();
    void setupMenusAndToolbar();
    // Settings are kept in QSettings as soon as they change.  The colours,
    // the library, the simulator flags and Print Colors are shared by all
    // windows; the view (grid, zoom, row height) is per window and the last
    // change is what a new window starts with.
    void loadSettings();
    void loadSharedSettings();
    void saveSettings() const;
    void settingsChanged();
    void refreshLibraryLabel();
    void refreshAppearance();
    void refreshWorkspaceHeader();
    void setRunStatus(const QString &text, const QString &tone = QString());

    void adoptDocument(SimDocument &&doc);
    void adoptTimedDocument(VcdDocument &&doc);
    void setWaveformMode(bool timed);
    QImage currentWaveformImage(bool monochrome);
    void rebuildWindowList();

    bool maybeSaveInteractive();
    void pushUndoSnapshot(const QString &description);
    void undo();
    void redo();

    void copySelectedVectors();
    void pasteVectors();

    void onFind();
    bool findNext(bool backward);
    void updateFindScope();

    void refreshWindowTitle();
    void refreshCompanionTabs();
    void refreshTimingReport();
    void refreshSignalDefinitionPane(int sigIndex);
    void populateDiagnosticsFromLog(const QString &logText, bool succeeded = false);

    // Menu/Dialog handlers
    void onFileNew();
    void onFileOpen();
    void onImportVcd();
    void onRunTimingSimulation();
    bool onFileSave();
    bool onFileSaveAs();
    void onDesignProperties();
    void onExportPng();
    void onExportPdf();
    void onPrint();

    void onAddSignal();
    void onRenameSignal(int sigIndex);
    void onDeleteSignal(int sigIndex);
    void onMoveSignal(int fromIdx, int toIdx);
    void onSetBusValue(int sigIndex, int startVec, int endVec);
    void onAddVectorsDialog();
    void onEditVectorAnnotation(int vecIndex);

    void onGridSizeDialog();
    void onColorsDialog();
    void onSetLibraryDialog();
    void onAssignSimulatorResults();
    void onApplySiSourceEdits();
    void onOpenDesignInEditor();
    void onShowQuickReference();
    void onAbout();

    SimDocument doc_;
    VcdDocument timedDocument_;
    QVector<SimDocument> undoStack_;
    QVector<SimDocument> redoStack_;
    QVector<VectorRow> vectorClipboard_;

    QString customLibraryPath_;
    bool appendVectorsToJedec_ = false;
    bool usePldFilename_ = false;
    bool simulateJedec_ = false;
    bool loadingSettings_ = false;
    bool simulationRunning_ = false;
    bool timingInteractive_ = false;
    bool closeAfterTiming_ = false;
    bool followAppearance_ = true;
    bool siEditorDirty_ = false;
    bool syncingSiEditor_ = false;

    QTabWidget *centralTabs_ = nullptr;
    QWidget *wavePage_ = nullptr;
    QWidget *vectorPage_ = nullptr;
    QStackedWidget *waveformStack_ = nullptr;
    QComboBox *waveformMode_ = nullptr;
    TimedWaveformView *timedWaveform_ = nullptr;
    QList<QAction *> vectorActions_;
    QWidget *siPage_ = nullptr;
    QWidget *timingPage_ = nullptr;
    TimingWidget *timingView_ = nullptr;
    PinDiagram *timingPinDiagram_ = nullptr;
    DeviceLibrary timingDeviceLibrary_;
    QToolBar *waveformToolbar_ = nullptr;
    QLabel *designTitle_ = nullptr;
    QLabel *designDetails_ = nullptr;
    QLabel *runStatus_ = nullptr;
    QLabel *mismatchLabel_ = nullptr;
    CuplHighlighter *listingHighlighter_ = nullptr;
    CuplHighlighter *sourceHighlighter_ = nullptr;
    QSplitter *waveSplitter_ = nullptr;
    WaveformEditorWidget *waveformEditor_ = nullptr;
    QPlainTextEdit *sigDefView_ = nullptr;
    QPlainTextEdit *soListingView_ = nullptr;
    QPlainTextEdit *siSourceEdit_ = nullptr;

    QDockWidget *simConsoleDock_ = nullptr;
    QPlainTextEdit *simConsoleOut_ = nullptr;
    QListWidget *diagList_ = nullptr;
    FindDialog *findDialog_ = nullptr;

    QLabel *cursorStatusLabel_ = nullptr;
    QLabel *libStatusLabel_ = nullptr;

    QAction *actUndo_ = nullptr;
    QAction *actFollowAppearance_ = nullptr;
    QAction *actPreviousMismatch_ = nullptr;
    QAction *actNextMismatch_ = nullptr;
    QAction *actSimulate_ = nullptr;
    QAction *actCompileSimulate_ = nullptr;
    QAction *actTimingSimulate_ = nullptr;
    QAction *actCancelTiming_ = nullptr;
    TimingSimulationRunner *timingRunner_ = nullptr;
    QAction *actRedo_ = nullptr;
    QAction *actFindNext_ = nullptr;
    QAction *actFindPrev_ = nullptr;
    QAction *actPrintColors_ = nullptr;
    QAction *actShowGrid_ = nullptr;
    QAction *actWideSignals_ = nullptr;
    QAction *actShowSigDef_ = nullptr;
    QAction *actAppendJed_ = nullptr;
    QAction *actUsePldName_ = nullptr;
    QAction *actSimulateJedec_ = nullptr;

    QMenu *windowMenu_ = nullptr;
    QAction *windowListEnd_ = nullptr;
    QList<QAction *> windowListActions_;
};
