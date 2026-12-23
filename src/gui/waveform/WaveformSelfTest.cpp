#include "WaveformSelfTest.h"
#include "WaveformWindow.h"
#include "SimDocument.h"
#include "WaveformView.h"
#include "TimedWaveformView.h"
#include "../common/timing_widget.h"
#include "../common/timing_runner.h"
#include "../common/project_access.h"
#include "../common/source_tree.h"
#include "../fusecraft/verilog_project.h"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QPointer>
#include <QScreen>
#include <QSet>
#include <QSettings>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>
#include <QTreeWidget>
#include <QWheelEvent>

#include <algorithm>
#include <cstdio>

namespace {

struct TestStats {
    int passed = 0;
    int failed = 0;

    void check(bool cond, const QString &desc, const QString &detail = QString()) {
        if (cond) {
            ++passed;
            std::fprintf(stdout, "  [PASS] %s\n", desc.toUtf8().constData());
        } else {
            ++failed;
            if (detail.isEmpty()) {
                std::fprintf(stderr, "  [FAIL] %s\n", desc.toUtf8().constData());
            } else {
                std::fprintf(stderr, "  [FAIL] %s -- %s\n",
                             desc.toUtf8().constData(),
                             detail.toUtf8().constData());
            }
        }
    }
};

// FuseCraft's own designs and test vectors for the self-tests:
// $FUSECRAFT_SELFTEST_DESIGNS, else tests/gui_designs of the source tree.
QString locateSelfTestDesignsDir() {
    QStringList candidates;
    const QString env = qEnvironmentVariable("FUSECRAFT_SELFTEST_DESIGNS");
    if (!env.isEmpty()) {
        candidates.append(env);
    }
    if (!SourceTree::root().isEmpty()) {
        candidates.append(QDir(SourceTree::root()).filePath(QStringLiteral("tests/gui_designs")));
    }
    for (const QString &cand : candidates) {
        QDir d(cand);
        if (d.exists() && QFileInfo::exists(d.filePath(QStringLiteral("COUNT10.SI")))) {
            return d.canonicalPath();
        }
    }
    return QString();
}

bool copyFileCaseInsensitive(const QString &srcDir, const QString &fileName, const QString &dstDir) {
    QDir sd(srcDir);
    QString actualName;
    for (const QString &entry : sd.entryList(QDir::Files | QDir::Readable)) {
        if (entry.compare(fileName, Qt::CaseInsensitive) == 0) {
            actualName = entry;
            break;
        }
    }
    if (actualName.isEmpty()) return false;
    const QString dstPath = QDir(dstDir).filePath(actualName);
    QFile::remove(dstPath);
    return QFile::copy(sd.filePath(actualName), dstPath);
}

} // namespace

int runWaveformSelfTest() {
    std::fprintf(stdout, "=== Waveform editor self-test ===\n");
    TestStats st;

    QTemporaryDir tempDir;
    st.check(tempDir.isValid(), QStringLiteral("Create isolated temporary test workspace"));
    if (!tempDir.isValid()) {
        return 1;
    }

    // Isolate QSettings inside tempDir so self-test never touches or depends on user settings
    const QString settingsDir = QDir(tempDir.path()).filePath(QStringLiteral("settings"));
    QDir().mkpath(settingsDir);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir);
    {
        QSettings probe;
        st.check(QFileInfo(probe.fileName()).absoluteFilePath().startsWith(QFileInfo(settingsDir).absoluteFilePath()),
                 QStringLiteral("Isolate QSettings to temporary IniFormat directory"),
                 probe.fileName());
    }

    // The settings of the former program linsim are taken over once, where
    // the application has none of its own, and are left in place.
    {
        // In the self-test's settings directory, never in the user's.
        QSettings old(QSettings::IniFormat, QSettings::UserScope,
                      QCoreApplication::organizationName(), QStringLiteral("linsim"));
        st.check(QFileInfo(old.fileName()).absoluteFilePath().startsWith(QFileInfo(settingsDir).absoluteFilePath()),
                 QStringLiteral("The old LinSim settings of the self-test are isolated too"), old.fileName());
        if (!QFileInfo(old.fileName()).absoluteFilePath().startsWith(QFileInfo(settingsDir).absoluteFilePath()))
            return 1;
        old.setValue(QStringLiteral("View/cellWidth"), 52);
        old.setValue(QStringLiteral("View/showGrid"), false);
        old.setValue(QStringLiteral("Simulator/appendJedec"), true);
        old.setValue(QStringLiteral("Print/colors"), false);
        old.setValue(QStringLiteral("timing/vectorPeriodNs"), 250.0);
        old.setValue(QStringLiteral("Unrelated/key"), 1);
        old.sync();
        QSettings merged;
        merged.setValue(QStringLiteral("waveformEditor/View/showGrid"), true);
        const int copied = WaveformWindow::importLinSimSettings(old);
        merged.sync();
        st.check(copied == 4 && merged.value(QStringLiteral("waveformEditor/View/cellWidth")).toInt() == 52 &&
                     merged.value(QStringLiteral("waveformEditor/View/showGrid")).toBool() &&
                     merged.value(QStringLiteral("waveformEditor/Simulator/appendJedec")).toBool() &&
                     !merged.value(QStringLiteral("waveformEditor/Print/colors")).toBool() &&
                     merged.value(QStringLiteral("timing/vectorPeriodNs")).toDouble() == 250.0 &&
                     !merged.contains(QStringLiteral("Unrelated/key")) &&
                     !merged.contains(QStringLiteral("waveformEditor/Unrelated/key")),
                 QStringLiteral("LinSim settings are taken over where the application has none of its own"),
                 QString::number(copied));
        old.setValue(QStringLiteral("View/rowHeight"), 61);
        old.sync();
        st.check(WaveformWindow::importLinSimSettings(old) == 0 &&
                     !merged.contains(QStringLiteral("waveformEditor/View/rowHeight")) &&
                     old.value(QStringLiteral("View/cellWidth")).toInt() == 52 &&
                     old.contains(QStringLiteral("Unrelated/key")),
                 QStringLiteral("LinSim settings are taken over only once and are never removed"));
        old.clear();
        merged.remove(QStringLiteral("waveformEditor"));
        merged.remove(QStringLiteral("timing"));
    }

    // 0. Discover sibling CLI tools & device libraries (hard-required, never silently skipped)
    const QString cuplBin = WaveformWindow::findCliBinary(QStringLiteral("cupl"));
    const QString csimBin = WaveformWindow::findCliBinary(QStringLiteral("csim"));
    const QStringList libs = WaveformWindow::discoverLibraryCandidates();
    const QString examplesDir = locateSelfTestDesignsDir();

    st.check(!cuplBin.isEmpty(), QStringLiteral("Locate sibling 'cupl' compiler binary"), cuplBin);
    st.check(!csimBin.isEmpty(), QStringLiteral("Locate sibling 'csim' simulator binary"), csimBin);
    st.check(!libs.isEmpty(), QStringLiteral("Locate CUPL device library (.dl)"),
             libs.isEmpty() ? QStringLiteral("none") : libs.first());
    st.check(!examplesDir.isEmpty(), QStringLiteral("Locate self-test designs (.PLD/.SI)"), examplesDir);

    if (cuplBin.isEmpty() || csimBin.isEmpty() || libs.isEmpty() || examplesDir.isEmpty()) {
        std::fprintf(stderr, "Self-test aborted due to missing required tools/designs.\n");
        return 1;
    }

    // Saving a .si keeps the line ends it had when it was loaded
    for (const QByteArray &ending : { QByteArray("\r\n"), QByteArray("\n") }) {
        const QString path = QDir(tempDir.path()).filePath(QStringLiteral("ends.si"));
        QFile out(path);
        if (out.open(QIODevice::WriteOnly)) {
            QByteArray text = "Name ends;\nPartno x;\nDevice g16v8;\n/* note */\nORDER: a, y;\nVECTORS:\n0 L\n1 H\n";
            text.replace("\n", ending);
            out.write(text);
        }
        out.close();
        SimDocument doc;
        QString err;
        const bool ok = doc.loadFile(path, &err) && doc.saveSiFile(path, &err);
        QFile in(path);
        const QByteArray back = in.open(QIODevice::ReadOnly) ? in.readAll() : QByteArray();
        const bool crlf = ending == "\r\n";
        const bool kept = back.contains("VECTORS") &&
                          (crlf ? back.count("\r\n") == back.count('\n') && back.count("\r\n") == back.count('\r')
                                : !back.contains('\r'));
        st.check(ok && kept, crlf ? QStringLiteral("Saving a CR LF .si keeps CR LF")
                                  : QStringLiteral("Saving an LF .si keeps LF"),
                 err.isEmpty() ? QString::fromLatin1(back.toPercentEncoding()) : err);
    }

    // 1. Parser validation across all self-test .SI files, synthetic edge cases & corrupt inputs
    {
        SimDocument missingDoc;
        QString err;
        st.check(!missingDoc.loadFile(QDir(tempDir.path()).filePath(QStringLiteral("does_not_exist.si")), &err),
                 QStringLiteral("Reject missing file path cleanly"));

        SimDocument binaryDoc;
        st.check(!binaryDoc.loadFile(libs.first(), &err),
                 QStringLiteral("Reject binary .dl file cleanly without crash"));

        // Sweep every .SI/.si file of the self-test designs
        QDir exDir(examplesDir);
        const QStringList allSiFiles = exDir.entryList(
            {QStringLiteral("*.si"), QStringLiteral("*.SI")}, QDir::Files | QDir::Readable, QDir::Name);
        int parsedSiCount = 0;
        int roundTripSiCount = 0;
        QString firstSweepErr;
        QString firstRtErr;
        for (const QString &fn : allSiFiles) {
            const QString fullPath = exDir.filePath(fn);
            SimDocument d;
            QString sErr;
            if (d.loadFile(fullPath, &sErr) && !d.signalsList.isEmpty() && !d.vectors.isEmpty()) {
                ++parsedSiCount;

                // Also verify serializeSi -> loadSiText round-trip across all of them (including GATES.SI & ROULETTE.si)
                SimDocument rtDoc;
                QString rErr;
                const QString serialized = d.serializeSi(fullPath);
                bool rtOk = rtDoc.loadSiText(serialized, fullPath, &rErr) &&
                            rtDoc.allOrderedPins() == d.allOrderedPins() &&
                            rtDoc.vectors.size() == d.vectors.size();
                if (rtOk) {
                    const QStringList pins = d.allOrderedPins();
                    for (int v = 0; v < d.vectors.size() && rtOk; ++v) {
                        for (const QString &pin : pins) {
                            if (rtDoc.pinState(v, pin) != d.pinState(v, pin)) {
                                rtOk = false;
                                rErr = QStringLiteral("Pin '%1' mismatch at vector %2 (%3 vs %4)")
                                           .arg(pin)
                                           .arg(v + 1)
                                           .arg(rtDoc.pinState(v, pin))
                                           .arg(d.pinState(v, pin));
                                break;
                            }
                        }
                    }
                }
                if (rtOk) {
                    ++roundTripSiCount;
                } else if (firstRtErr.isEmpty()) {
                    firstRtErr = QStringLiteral("%1: %2").arg(fn, rErr);
                }
            } else if (firstSweepErr.isEmpty()) {
                firstSweepErr = QStringLiteral("%1: %2").arg(fn, sErr);
            }
        }
        st.check(!allSiFiles.isEmpty() && parsedSiCount == allSiFiles.size(),
                 QStringLiteral("Parse 100%% of self-test .SI files (%1/%2)")
                     .arg(parsedSiCount)
                     .arg(allSiFiles.size()),
                 firstSweepErr);
        st.check(!allSiFiles.isEmpty() && roundTripSiCount == allSiFiles.size(),
                 QStringLiteral("Round-trip serializeSi -> loadSiText on 100%% of self-test .SI files (%1/%2)")
                     .arg(roundTripSiCount)
                     .arg(allSiFiles.size()),
                 firstRtErr);

        // COUNT10.SI: %N spacing, !oe active-low, Q3..Q0 range bus, 'C' clock, 'Z' tristate, /*...*/ comments
        SimDocument count10;
        const bool okCount10 = count10.loadFile(exDir.filePath(QStringLiteral("COUNT10.SI")), &err);
        st.check(okCount10, QStringLiteral("Parse COUNT10.SI"), err);
        if (okCount10) {
            st.check(count10.signalsList.size() == 6,
                     QStringLiteral("COUNT10.SI has 6 ORDER items (clk, clr, dir, !oe, Q3..Q0, carry)"),
                     QString::number(count10.signalsList.size()));
            st.check(count10.signalsList[3].activeLow &&
                         count10.signalsList[3].name.compare(QStringLiteral("oe"), Qt::CaseInsensitive) == 0,
                     QStringLiteral("COUNT10.SI tracks '!oe' active-low polarity"));
            st.check(count10.signalsList[4].isBus() && count10.signalsList[4].width() == 4,
                     QStringLiteral("COUNT10.SI expands Q3..Q0 into 4-bit RangeBus"));
            bool hasSpacing = false;
            for (const auto &s : count10.signalsList) {
                if (s.spacingAfter > 0) hasSpacing = true;
            }
            st.check(hasSpacing, QStringLiteral("COUNT10.SI preserves %N spacing tokens in ORDER:"));
            st.check(count10.vectors.size() == 24,
                     QStringLiteral("COUNT10.SI parses all 24 test vectors"),
                     QString::number(count10.vectors.size()));

            bool sawClock = false, sawTristate = false, sawComment = false;
            for (int v = 0; v < count10.vectors.size(); ++v) {
                if (count10.pinState(v, QStringLiteral("clk")) == QLatin1Char('C')) sawClock = true;
                if (count10.pinState(v, QStringLiteral("Q0")) == QLatin1Char('Z')) sawTristate = true;
                if (!count10.vectors[v].comment.isEmpty()) sawComment = true;
            }
            st.check(sawClock && sawTristate && sawComment,
                     QStringLiteral("COUNT10.SI parses C clock, Z tristate, and /*...*/ vector comments"));
        }

        // BARREL22.si: companion .PLD FIELD discovery, single-quoted input hex '80', double-quoted output hex "80"
        SimDocument barrel;
        const bool okBarrel = barrel.loadFile(exDir.filePath(QStringLiteral("BARREL22.si")), &err);
        st.check(okBarrel, QStringLiteral("Parse BARREL22.si with companion BARREL22.PLD FIELD metadata"), err);
        if (okBarrel) {
            st.check(barrel.signalsList.size() == 6 &&
                         barrel.signalsList[3].isBus() && barrel.signalsList[3].width() == 3 &&
                         barrel.signalsList[4].isBus() && barrel.signalsList[4].width() == 8 &&
                         barrel.signalsList[5].isBus() && barrel.signalsList[5].width() == 8,
                     QStringLiteral("BARREL22.si resolves PLD FIELDs (shift[3], input[8], output[8])"));
            // Vector 1 is: C 0 1  '0' '80'  "80"   /* shift 0 */
            st.check(barrel.vectors.size() >= 2 &&
                         barrel.pinState(1, QStringLiteral("D7")) == QLatin1Char('1') &&
                         barrel.pinState(1, QStringLiteral("D0")) == QLatin1Char('0') &&
                         barrel.pinState(1, QStringLiteral("Q7")) == QLatin1Char('H') &&
                         barrel.pinState(1, QStringLiteral("Q0")) == QLatin1Char('L'),
                     QStringLiteral("BARREL22.si expands '80' -> 10000000 and \"80\" -> HLLLLLLL"));
        }

        // GATES.SI: $MSG directives
        SimDocument gates;
        const bool okGates = gates.loadFile(exDir.filePath(QStringLiteral("GATES.SI")), &err);
        bool hasMsg = !gates.trailingMessages.isEmpty();
        for (const auto &vr : gates.vectors) {
            if (!vr.messagesBefore.isEmpty()) hasMsg = true;
        }
        st.check(okGates && hasMsg, QStringLiteral("Parse GATES.SI including $MSG directives"), err);

        // ADDER.SI: C3..C1 bus with '***' simulator-determined states
        SimDocument adder;
        const bool okAdder = adder.loadFile(exDir.filePath(QStringLiteral("ADDER.SI")), &err);
        st.check(okAdder && !adder.vectors.isEmpty() &&
                     adder.pinState(0, QStringLiteral("C3")) == QLatin1Char('*'),
                 QStringLiteral("Parse ADDER.SI with '*' simulator-determined bus states"), err);

        // CNT10.SI: 985-vector CPLD simulation file
        SimDocument cnt10;
        const bool okCnt10 = cnt10.loadFile(exDir.filePath(QStringLiteral("CNT10.SI")), &err);
        st.check(okCnt10 && cnt10.vectors.size() == 985,
                 QStringLiteral("Parse CNT10.SI large 985-vector CPLD test suite"), err);

        // ROULETTE.si, XORCOM.SI & Join2500.si (multi-ORDER + Ctrl-Z end of file)
        SimDocument roulette, xorcom, join2500;
        st.check(roulette.loadFile(exDir.filePath(QStringLiteral("ROULETTE.si")), &err) &&
                     !roulette.signalsList.isEmpty(),
                 QStringLiteral("Parse ROULETTE.si ascending active-low !L0..L19 range"), err);
        st.check(xorcom.loadFile(exDir.filePath(QStringLiteral("XORCOM.SI")), &err),
                 QStringLiteral("Parse XORCOM.SI multi-line commented ORDER:"), err);
        st.check(join2500.loadFile(exDir.filePath(QStringLiteral("Join2500.si")), &err) &&
                     join2500.vectors.size() == 8,
                 QStringLiteral("Parse Join2500.si multiple ORDER:/VECTORS: sections & Ctrl-Z end of file"), err);

        // Synthetic .SI-local FIELD, BASE: octal, 'P' preload, 'K' falling clock & $REPEAT
        const QString synthSi = QStringLiteral(
            "Name SynthTest;\n"
            "Device g16v8a;\n"
            "BASE: octal;\n"
            "FIELD addr = [A2..0];\n"
            "ORDER: clk, %1, addr, %2, !cs, Q1..Q0;\n"
            "VECTORS:\n"
            "$MSG \"Preload test\";\n"
            "K '5' 0 PP /* preload outputs */\n"
            "$REPEAT 2;\n"
            "C '7' 1 \"3\" /* octal 7 = 111, 3 = HH */\n");
        SimDocument synthDoc;
        const bool okSynth = synthDoc.loadSiText(synthSi, QString(), &err);
        st.check(okSynth &&
                     synthDoc.fileBase == BusRadix::Octal &&
                     synthDoc.fields.contains(QStringLiteral("addr")) &&
                     synthDoc.fields[QStringLiteral("addr")].definedInSi &&
                     synthDoc.vectors.size() == 3 &&
                     synthDoc.pinState(0, QStringLiteral("clk")) == QLatin1Char('K') &&
                     synthDoc.pinState(0, QStringLiteral("Q1")) == QLatin1Char('P') &&
                     synthDoc.pinState(1, QStringLiteral("A2")) == QLatin1Char('1') &&
                     synthDoc.pinState(1, QStringLiteral("Q0")) == QLatin1Char('H') &&
                     synthDoc.serializeSi().contains(QStringLiteral("FIELD addr = [A2,A1,A0];")) &&
                     synthDoc.serializeSi().contains(QStringLiteral("BASE: octal;"), Qt::CaseInsensitive),
                 QStringLiteral("Parse & serialize local FIELD, BASE: octal, K, P, and $REPEAT"), err);
    }

    // A quoted hex vector value that starts with 0B is hex, as csim reads it
    {
        const QString hexSi = QStringLiteral(
            "Name HexB;\n"
            "Device g16v8a;\n"
            "ORDER: D11..D0;\n"
            "VECTORS:\n"
            "'0B3F'\n"
            "'0B'\n");
        SimDocument hexDoc;
        QString err;
        const bool okHex = hexDoc.loadSiText(hexSi, QString(), &err);
        st.check(okHex && hexDoc.vectors.size() == 2 && !hexDoc.signalsList.isEmpty() &&
                     hexDoc.formatBusValue(hexDoc.signalsList[0], 0, BusRadix::Hex, false) == QStringLiteral("B3F") &&
                     hexDoc.formatBusValue(hexDoc.signalsList[0], 1, BusRadix::Hex, false) == QStringLiteral("00B"),
                 QStringLiteral("Hex vector values '0B3F' and '0B' are hex, not 0b binary literals"), err);
    }

    // 2. End-to-end WaveformWindow + cupl + csim execution & .WO / .SO loading
    const QString workDir = QDir(tempDir.path()).filePath(QStringLiteral("sim_work"));
    QDir().mkpath(workDir);

    copyFileCaseInsensitive(examplesDir, QStringLiteral("COUNT10.PLD"), workDir);
    copyFileCaseInsensitive(examplesDir, QStringLiteral("COUNT10.SI"), workDir);
    copyFileCaseInsensitive(examplesDir, QStringLiteral("BARREL22.PLD"), workDir);
    copyFileCaseInsensitive(examplesDir, QStringLiteral("BARREL22.si"), workDir);
    copyFileCaseInsensitive(examplesDir, QStringLiteral("LOOKUP.PLD"), workDir);
    copyFileCaseInsensitive(examplesDir, QStringLiteral("LOOKUP.SI"), workDir);
    copyFileCaseInsensitive(examplesDir, QStringLiteral("ADDER.PLD"), workDir);
    copyFileCaseInsensitive(examplesDir, QStringLiteral("ADDER.SI"), workDir);
    copyFileCaseInsensitive(examplesDir, QStringLiteral("GATES.PLD"), workDir);
    copyFileCaseInsensitive(examplesDir, QStringLiteral("GATES.SI"), workDir);

    WaveformWindow win;
    win.resize(1200, 760);

    const QString count10Si = SimDocument::findCompanionFile(
        QDir(workDir).filePath(QStringLiteral("COUNT10.SI")), QStringLiteral(".si"));
    QString err;
    st.check(win.openDocument(count10Si, &err), QStringLiteral("Open COUNT10.SI in WaveformWindow"), err);

    // A trackpad can provide precise pixels with no wheel angle. Preserve
    // each axis, and keep the vector under the pointer fixed while zooming.
    {
        SimDocument wheelDoc = win.document();
        WaveformEditorWidget editor;
        editor.resize(620, 180);
        editor.setDocument(&wheelDoc);
        editor.setRowHeight(48);
        editor.show();
        QApplication::processEvents();
        auto *horizontal = editor.findChild<QScrollBar *>(QStringLiteral("WaveformHorizontalScroll"));
        auto *vertical = editor.findChild<QScrollBar *>(QStringLiteral("WaveformVerticalScroll"));
        horizontal->setValue(40);
        vertical->setValue(40);
        const QPointF pos(450, 80);
        const QPointF global = editor.mapToGlobal(pos.toPoint());
        QWheelEvent scroll(pos, global, QPoint(-37, -23), QPoint(), Qt::NoButton,
                           Qt::NoModifier, Qt::ScrollUpdate, false);
        QApplication::sendEvent(&editor, &scroll);
        st.check(horizontal->value() == 77 && vertical->value() == 63,
                 QStringLiteral("Trackpad pixel deltas scroll both waveform axes precisely"));
        QWheelEvent shift(pos, global, QPoint(0, -11), QPoint(), Qt::NoButton,
                          Qt::ShiftModifier, Qt::ScrollUpdate, false);
        QApplication::sendEvent(&editor, &shift);
        st.check(horizontal->value() == 88 && vertical->value() == 63,
                 QStringLiteral("Shift-trackpad scrolls horizontally without vertical movement"));
        const int anchor = qRound(pos.x()) - horizontal->x();
        const qreal vector = qreal(horizontal->value() + anchor) / editor.cellWidth();
        const int oldWidth = editor.cellWidth();
        QWheelEvent zoom(pos, global, QPoint(0, 60), QPoint(), Qt::NoButton,
                         Qt::ControlModifier, Qt::ScrollBegin, false);
        QApplication::sendEvent(&editor, &zoom);
        st.check(editor.cellWidth() > oldWidth &&
                     qAbs(horizontal->value() + anchor - vector * editor.cellWidth()) <= 0.51,
                 QStringLiteral("Trackpad zoom preserves the vector under the pointer"),
                 QStringLiteral("width %1 -> %2, anchor %3, vector %4, scroll %5")
                     .arg(oldWidth).arg(editor.cellWidth()).arg(anchor).arg(vector).arg(horizontal->value()));
        QWheelEvent wheel(pos, global, QPoint(), QPoint(0, 120), Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(&editor, &wheel);
        st.check(vertical->value() == 3,
                 QStringLiteral("Conventional wheel scrolling remains available"));
    }

    // Exercise the real Appearance actions, including their style sheets.
    // Formatting-only highlighter changes must not dirty the source text.
    {
        auto *appearance = win.findChild<QMenu *>(QStringLiteral("AppearanceMenu"));
        QAction *restore = nullptr;
        for (QAction *action : appearance->actions()) if (action->isChecked()) restore = action;
        auto changeAppearance = [&](const QString &mode) {
            for (QAction *action : appearance->actions()) {
                if (action->data().toString() == mode) action->trigger();
            }
            QApplication::processEvents();
        };
        changeAppearance(QStringLiteral("light"));
        st.check(win.waveformEditor()->colorTheme().canvasBg.lightness() > 128,
                 QStringLiteral("Default waveform follows light application appearance"));
        changeAppearance(QStringLiteral("dark"));
        st.check(win.waveformEditor()->colorTheme().canvasBg.lightness() < 128,
                 QStringLiteral("Default waveform follows dark application appearance"));
        st.check(!win.hasUnsavedChanges(),
                 QStringLiteral("Appearance and syntax highlighting do not modify the source"));
        QSettings settings;
        settings.beginGroup(QStringLiteral("waveformEditor"));
        WaveformColorTheme custom;
        custom.canvasBg = QColor(40, 10, 50);
        custom.save(settings);
        settings.setValue(QStringLiteral("View/followAppearance"), false);
        {
            WaveformWindow customWindow;
            changeAppearance(QStringLiteral("light"));
            st.check(customWindow.waveformEditor()->colorTheme().canvasBg == custom.canvasBg,
                     QStringLiteral("Appearance changes preserve custom waveform colors"));
        }
        settings.remove(QStringLiteral("Colors"));
        settings.remove(QStringLiteral("View/followAppearance"));
        if (restore) restore->trigger();
        QApplication::processEvents();
    }

    // Exercise the real menu connections and modal event loops, not only the
    // document/parser APIs. Cancel each dialog without modifying the design.
    for (const QString &label : {
             QStringLiteral("Design Properties..."),
             QStringLiteral("Add Signal / Bus..."),
             QStringLiteral("Add Vectors..."),
             QStringLiteral("Grid Size..."),
             QStringLiteral("Waveform Colors..."),
             QStringLiteral("Set Library..."),
             QStringLiteral("Run Timing Simulation..."),
             QStringLiteral("Waveform States Shortcuts...")}) {
        QAction *action = nullptr;
        for (QAction *candidate : win.findChildren<QAction *>()) {
            QString text = candidate->text();
            if (text.remove(QLatin1Char('&')).simplified() == label) {
                action = candidate;
                break;
            }
        }
        bool opened = false;
        bool nanosecondPeriod = false;
        QTimer closer;
        closer.setSingleShot(true);
        QObject::connect(&closer, &QTimer::timeout, &win, [&]() {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                opened = !dialog->grab().isNull();
                if (auto *period = dialog->findChild<QDoubleSpinBox *>())
                    nanosecondPeriod = period->value() == 100.0 && period->minimum() == 0.004 && period->decimals() == 3;
                dialog->reject();
            }
        });
        if (action) {
            closer.start(0);
            action->trigger();
            closer.stop();
        }
        st.check(opened, QStringLiteral("Open and dismiss menu dialog: %1").arg(label));
        if (label == QStringLiteral("Run Timing Simulation..."))
            st.check(nanosecondPeriod, QStringLiteral("Timing period dialog uses nanoseconds with picosecond precision"));
    }

    QString simLog;
    const bool simCount10Ok = win.runSimulation(true, false, &simLog);
    st.check(simCount10Ok, QStringLiteral("Compile & Simulate COUNT10 via cupl + csim -lw"), simLog);

    const QString captureDir = qEnvironmentVariable("FUSECRAFT_WORKSPACE_CAPTURE_DIR");
    if (!captureDir.isEmpty() && simCount10Ok) {
        QDir().mkpath(captureDir);
        const bool wasVisible = win.isVisible();
        const QSize oldSize = win.size();
        QPointer<QWidget> oldActive = QApplication::activeWindow();
        QPointer<QWidget> oldFocus = QApplication::focusWidget();
        win.resize(1280, 820);
        win.show();
        win.waveformEditor()->setAllBusesExpanded(true);
        win.waveformEditor()->zoomFit();
        auto *appearance = win.findChild<QMenu *>(QStringLiteral("AppearanceMenu"));
        QAction *restore = nullptr;
        if (appearance) {
            for (QAction *action : appearance->actions()) if (action->isChecked()) restore = action;
            for (const QString &mode : {QStringLiteral("light"), QStringLiteral("dark")}) {
                for (QAction *action : appearance->actions()) {
                    if (action->data().toString() != mode) continue;
                    action->trigger();
                    QApplication::processEvents();
                    const QString file = QDir(captureDir).filePath(QStringLiteral("waveforms-%1.png").arg(mode));
                    st.check(win.grab().save(file), QStringLiteral("Capture %1 workspace").arg(mode), file);
                }
            }
            if (restore) restore->trigger();
        }
        win.resize(oldSize);
        win.setVisible(wasVisible);
        if (oldActive) oldActive->activateWindow();
        if (oldFocus) oldFocus->setFocus();
    }

    // A fuse-map run must not require or regenerate the ABS, even with
    // a companion source available. Missing JEDEC is a separate error.
    {
        QAction *mode = win.findChild<QAction *>(QStringLiteral("simulateJedec"));
        const QString abs = SimDocument::findCompanionFile(count10Si, QStringLiteral(".abs"));
        const QString jed = SimDocument::findCompanionFile(count10Si, QStringLiteral(".jed"));
        const bool savedAbs = !abs.isEmpty() && QFile::rename(abs, abs + QStringLiteral(".saved"));
        st.check(mode && savedAbs && !jed.isEmpty(), QStringLiteral("Prepare JEDEC-only simulation"));
        if (mode && savedAbs && !jed.isEmpty()) {
            mode->setChecked(true);
            st.check(win.runSimulation(false, false, &simLog) &&
                         simLog.contains(QStringLiteral("-lwf")) && !QFileInfo::exists(abs),
                     QStringLiteral("JEDEC mode runs csim -f without rebuilding ABS"), simLog);
            const bool savedJed = QFile::rename(jed, jed + QStringLiteral(".saved"));
            st.check(savedJed && !win.runSimulation(false, false, &simLog) &&
                         simLog.contains(QStringLiteral("No companion JEDEC file")),
                     QStringLiteral("JEDEC mode reports a missing fuse map"), simLog);
            if (savedJed) QFile::rename(jed + QStringLiteral(".saved"), jed);
            mode->setChecked(false);
        }
        if (savedAbs) QFile::rename(abs + QStringLiteral(".saved"), abs);
    }

    const QString count10Wo = SimDocument::findCompanionFile(count10Si, QStringLiteral(".wo"));
    st.check(!count10Wo.isEmpty() && QFileInfo::exists(count10Wo),
             QStringLiteral("COUNT10.wo generated on disk"));
    st.check(win.soListingText().contains(QStringLiteral("CSIM"), Qt::CaseInsensitive) &&
                 win.soListingText().contains(QStringLiteral("0001:")),
             QStringLiteral(".SO Simulation Listing tab populated after simulation"));
    st.check(win.siSourceText().contains(QStringLiteral("ORDER:"), Qt::CaseInsensitive) &&
                 win.siSourceText().contains(QStringLiteral("VECTORS:"), Qt::CaseInsensitive),
             QStringLiteral(".SI Simulation Source tab synchronized"));

    // Direct .WO file load verification (#WAVEFORM, #H, #F, #V)
    {
        SimDocument woDoc;
        const bool woLoaded = woDoc.loadFile(count10Wo, &err);
        st.check(woLoaded && woDoc.loadedFromWo &&
                     woDoc.signalsList.size() == win.document().signalsList.size() &&
                     woDoc.vectors.size() == win.document().vectors.size(),
                 QStringLiteral("Direct .WO (#WAVEFORM/#H/#F/#V) parser matches .SI structure"), err);
    }

    // Simulate BARREL22.si and verify round-trip save does NOT emit duplicate PLD FIELDs
    const QString barrelSi = SimDocument::findCompanionFile(
        QDir(workDir).filePath(QStringLiteral("BARREL22.si")), QStringLiteral(".si"));
    st.check(win.openDocument(barrelSi, &err), QStringLiteral("Open BARREL22.si in WaveformWindow"), err);
    st.check(win.runSimulation(true, false, &simLog),
             QStringLiteral("Compile & Simulate BARREL22.si via cupl + csim -lw"), simLog);
    st.check(win.document().signalsList.size() == 6 &&
                 win.document().signalsList[3].isBus() &&
                 win.document().signalsList[4].isBus() &&
                 win.document().signalsList[5].isBus(),
             QStringLiteral("BARREL22 bus groupings (shift, input, output) preserved across .wo reload"));

    // Save BARREL22.si round-trip and re-simulate (verifies no [0015sa] duplicate FIELD error!)
    win.document().modified = true;
    st.check(win.saveDocument(&err), QStringLiteral("Round-trip save BARREL22.si"), err);
    st.check(win.runSimulation(false, false, &simLog),
             QStringLiteral("Re-simulate round-trip saved BARREL22.si cleanly (no duplicate FIELD)"), simLog);

    // Simulate LOOKUP.SI and ADDER.SI (where ADDER C3..C1 outputs in .SI are '***' simulator-determined)
    const QString lookupSi = SimDocument::findCompanionFile(
        QDir(workDir).filePath(QStringLiteral("LOOKUP.SI")), QStringLiteral(".si"));
    st.check(win.openDocument(lookupSi, &err) && win.runSimulation(true, false, &simLog),
             QStringLiteral("Compile & Simulate LOOKUP.SI cleanly"), simLog);

    const QString adderSi = SimDocument::findCompanionFile(
        QDir(workDir).filePath(QStringLiteral("ADDER.SI")), QStringLiteral(".si"));
    st.check(win.openDocument(adderSi, &err), QStringLiteral("Open ADDER.SI in WaveformWindow"), err);
    st.check(win.runSimulation(true, false, &simLog),
             QStringLiteral("Compile & Simulate ADDER.SI ('***' outputs computed by csim)"), simLog);
    {
        const QChar c3Computed = win.document().pinState(0, QStringLiteral("C3"));
        st.check(c3Computed == QLatin1Char('L') || c3Computed == QLatin1Char('H'),
                 QStringLiteral("ADDER.SI '*' output C3 updated to concrete L/H from simulated .wo"),
                 QString(c3Computed));
    }

    // Round-trip save GATES.SI (contains "Order:" and "Vectors:" inside /* ... */ comments) and simulate via cupl+csim
    const QString gatesSi = SimDocument::findCompanionFile(
        QDir(workDir).filePath(QStringLiteral("GATES.SI")), QStringLiteral(".si"));
    st.check(win.openDocument(gatesSi, &err), QStringLiteral("Open GATES.SI in WaveformWindow"), err);
    const int gatesVecCount = win.document().vectors.size();
    win.document().modified = true;
    st.check(gatesVecCount == 9 && win.saveDocument(&err) && win.openDocument(gatesSi, &err) &&
                 win.document().vectors.size() == gatesVecCount,
             QStringLiteral("Round-trip save & reload GATES.SI preserves all 9 vectors"), err);
    st.check(win.runSimulation(true, false, &simLog) && win.document().vectors.size() == gatesVecCount,
             QStringLiteral("Compile & Simulate round-trip saved GATES.SI (9 vectors)"), simLog);

    // 3. Expected-output mismatch (#E) detection & Assign Simulator Results
    st.check(win.openDocument(count10Si, &err), QStringLiteral("Re-open COUNT10.SI for mismatch & editing tests"), err);
    {
        // Vector 0 has clr=1 -> carry is actually L; set expected carry='H' to trigger [0019sa] / #E
        win.document().setPinState(0, QStringLiteral("carry"), QLatin1Char('H'));
        const bool mismatchRun = win.runSimulation(false, false, &simLog);
        const SimError *simErr = win.document().findError(0, QStringLiteral("carry"));
        st.check(!mismatchRun && simErr != nullptr && simErr->expected == QLatin1Char('H'),
                 QStringLiteral("Detect CSIM [0019sa] mismatch and parse #E line on 'carry'"), simLog);

        {
            WaveformWindow navigation;
            navigation.document() = win.document();
            for (VectorRow &row : navigation.document().vectors) row.errors.clear();
            SimError mismatch;
            mismatch.pinName = QStringLiteral("carry");
            navigation.document().vectors[0].errors.append(mismatch);
            navigation.document().vectors[3].errors.append(mismatch);
            navigation.waveformEditor()->setDocument(&navigation.document());
            st.check(navigation.navigateMismatch(false) && navigation.waveformEditor()->cursorVector() == 3 &&
                         navigation.navigateMismatch(false) && navigation.waveformEditor()->cursorVector() == 0 &&
                         navigation.navigateMismatch(true) && navigation.waveformEditor()->cursorVector() == 3,
                     QStringLiteral("Mismatch navigation advances and wraps in both directions"));
        }

        // Re-simulating BEFORE Assign Simulator Results must STILL fail (must NOT overwrite expected 'H' in .SI)
        const bool secondMismatchRun = win.runSimulation(false, false, &simLog);
        const SimError *simErr2 = win.document().findError(0, QStringLiteral("carry"));
        st.check(!secondMismatchRun && simErr2 != nullptr && simErr2->expected == QLatin1Char('H'),
                 QStringLiteral("Re-simulating before Assign Simulator Results preserves expected 'H' & fails"),
                 simLog);

        // Assign simulator results clears #E and adopts simulated L/H outputs; re-simulation now passes!
        win.document().assignSimulatorResults();
        st.check(win.document().findError(0, QStringLiteral("carry")) == nullptr &&
                     win.document().pinState(0, QStringLiteral("carry")) == QLatin1Char('L'),
                 QStringLiteral("Assign Simulator Results resolves mismatch to actual 'L'"));
        st.check(win.runSimulation(false, false, &simLog),
                 QStringLiteral("Re-simulating after Assign Simulator Results passes cleanly"), simLog);
    }

    // 4. Interactive Waveform Editing + Round-Trip .SI Save + Re-Simulation
    {
        SimDocument &doc = win.document();
        WaveformEditorWidget *ed = win.waveformEditor();

        // Find Q3..Q0 bus index
        int qBusIdx = -1;
        for (int i = 0; i < doc.signalsList.size(); ++i) {
            if (doc.signalsList[i].isBus()) {
                qBusIdx = i;
                break;
            }
        }
        st.check(qBusIdx >= 0, QStringLiteral("Locate Q3..Q0 bus in COUNT10"));

        // Set bus value in Hex/Bin, test overflow rejection & leading-zero padding, and test formatting
        if (qBusIdx >= 0) {
            QString ovfErr;
            st.check(!doc.setBusValueFromString(qBusIdx, 1, 1, QStringLiteral("1F"), BusRadix::Hex, true, &ovfErr) &&
                         !doc.setBusValueFromString(qBusIdx, 1, 1, QStringLiteral("99"), BusRadix::Decimal, true, &ovfErr) &&
                         !doc.setBusValueFromString(qBusIdx, 1, 1, QStringLiteral("16"), BusRadix::Decimal, true, &ovfErr),
                     QStringLiteral("SetBusValue rejects non-zero overflow ('1F' hex, '99'/'16' dec) on 4-bit bus"));
            st.check(doc.setBusValueFromString(qBusIdx, 1, 1, QStringLiteral("015"), BusRadix::Decimal, true, &err) &&
                         doc.setBusValueFromString(qBusIdx, 1, 1, QStringLiteral("0A"), BusRadix::Hex, true, &err),
                     QStringLiteral("SetBusValue accepts leading-zero padded values ('015' dec, '0A' hex) on 4-bit bus"), err);
            // In hex, "0B" is the value 0x0B, not an empty 0b binary literal;
            // other radices still take 0b as a binary prefix.
            st.check(doc.setBusValueFromString(qBusIdx, 1, 1, QStringLiteral("0B"), BusRadix::Hex, true, &err) &&
                         doc.formatBusValue(doc.signalsList[qBusIdx], 1, BusRadix::Hex, false) == QStringLiteral("B") &&
                         doc.setBusValueFromString(qBusIdx, 1, 1, QStringLiteral("0b0110"), BusRadix::Decimal, true, &err) &&
                         doc.formatBusValue(doc.signalsList[qBusIdx], 1, BusRadix::Hex, false) == QStringLiteral("6") &&
                         doc.setBusValueFromString(qBusIdx, 1, 1, QStringLiteral("0x0C"), BusRadix::Hex, true, &err) &&
                         doc.formatBusValue(doc.signalsList[qBusIdx], 1, BusRadix::Hex, false) == QStringLiteral("C"),
                     QStringLiteral("SetBusValue reads hex '0B' as 0x0B; '0b' stays binary outside hex"), err);
            st.check(doc.setBusValueFromString(qBusIdx, 1, 1, QStringLiteral("0A"), BusRadix::Hex, true, &err) &&
                         doc.formatBusValue(doc.signalsList[qBusIdx], 1, BusRadix::Hex, false) == QStringLiteral("A") &&
                         doc.formatBusValue(doc.signalsList[qBusIdx], 1, BusRadix::Decimal, false) == QStringLiteral("10") &&
                         doc.formatBusValue(doc.signalsList[qBusIdx], 1, BusRadix::Octal, false) == QStringLiteral("12") &&
                         doc.formatBusValue(doc.signalsList[qBusIdx], 1, BusRadix::Binary, false) == QStringLiteral("1010"),
                     QStringLiteral("Format bus value accurately across Hex / Dec / Oct / Bin"));

            // Set outputs on vectors 1..4 to '*' (simulator-determined) so CSIM computes them!
            for (int v = 1; v <= 4 && v < doc.vectors.size(); ++v) {
                for (const QString &m : doc.signalsList[qBusIdx].members) {
                    doc.setPinState(v, m, QLatin1Char('*'));
                }
                doc.setPinState(v, QStringLiteral("carry"), QLatin1Char('*'));
            }
        }

        // Vector insert, duplicate, delete
        const int origVecCount = doc.vectors.size();
        doc.duplicateVector(origVecCount - 1);
        doc.insertVector(origVecCount + 1, 1, QLatin1Char('0'), QLatin1Char('*'), false);
        st.check(doc.vectors.size() == origVecCount + 2,
                 QStringLiteral("Duplicate & insert test vectors"));
        doc.deleteVectors(origVecCount, origVecCount + 1);
        st.check(doc.vectors.size() == origVecCount,
                 QStringLiteral("Delete test vectors restores vector count"));

        // Signal add, rename, move, delete
        const int origSigCount = doc.signalsList.size();
        SignalItem auxSig;
        auxSig.kind = SignalItem::Kind::Scalar;
        auxSig.name = QStringLiteral("aux_in");
        auxSig.members = {QStringLiteral("aux_in")};
        st.check(doc.addSignal(auxSig, -1, QLatin1Char('0'), &err) &&
                     doc.renameSignal(origSigCount, QStringLiteral("!aux_ren"), false, &err),
                 QStringLiteral("Add and rename signal with '!' active-low prefix"), err);
        doc.moveSignal(origSigCount, 0);
        st.check(doc.signalsList[0].name == QStringLiteral("aux_ren") && doc.signalsList[0].activeLow,
                 QStringLiteral("Reorder signal in ORDER: list"));
        doc.deleteSignal(0);
        st.check(doc.signalsList.size() == origSigCount,
                 QStringLiteral("Delete temporary signal cleanly"));

        ed->rebuildRows();

        // Save edited COUNT10.SI, reload into fresh SimDocument to verify round-trip, then re-run CSIM!
        st.check(win.saveDocument(&err), QStringLiteral("Save edited COUNT10.SI to disk"), err);

        SimDocument reloaded;
        st.check(reloaded.loadFile(count10Si, &err) &&
                     reloaded.vectors.size() == origVecCount &&
                     reloaded.pinState(2, QStringLiteral("Q3")) == QLatin1Char('*'),
                 QStringLiteral("Reload saved COUNT10.SI preserves '*' edits & vector count"), err);

        st.check(win.runSimulation(false, false, &simLog),
                 QStringLiteral("Re-simulate round-trip edited COUNT10.SI via csim (exit 0)"), simLog);
        st.check(win.document().pinState(2, QStringLiteral("Q3")) == QLatin1Char('L') ||
                     win.document().pinState(2, QStringLiteral("Q3")) == QLatin1Char('H'),
                 QStringLiteral("CSIM computes concrete L/H outputs for edited '*' vectors"));
    }

    // 5. Offscreen Waveform Rendering (QImage) & PNG / PDF Export
    {
        WaveformEditorWidget *ed = win.waveformEditor();
        ed->setAllBusesExpanded(true);
        ed->zoomIn();
        ed->setWideSignals(true);
        ed->setShowGrid(true);

        // Exercise falling clock 'K', preload 'P', and don't-care 'X' in offscreen paint
        if (win.document().vectors.size() >= 4) {
            win.document().setPinState(1, QStringLiteral("clk"), QLatin1Char('K'));
            win.document().setPinState(2, QStringLiteral("dir"), QLatin1Char('X'));
            win.document().setPinState(3, QStringLiteral("Q0"), QLatin1Char('P'));
        }
        ed->refreshAll();

        const QImage img = ed->renderToImage(24);
        st.check(!img.isNull() && img.width() > 300 && img.height() > 150,
                 QStringLiteral("Render waveform widget to offscreen QImage"),
                 QStringLiteral("%1x%2").arg(img.width()).arg(img.height()));

        QSet<QRgb> uniqueColors;
        if (!img.isNull()) {
            const int stepX = qMax(1, img.width() / 80);
            const int stepY = qMax(1, img.height() / 60);
            for (int y = 0; y < img.height(); y += stepY) {
                for (int x = 0; x < img.width(); x += stepX) {
                    uniqueColors.insert(img.pixel(x, y));
                }
            }
        }
        st.check(uniqueColors.size() >= 6,
                 QStringLiteral("Offscreen waveform image contains multi-color traces, headers & grid"),
                 QStringLiteral("%1 distinct sampled colors").arg(uniqueColors.size()));

        const QString pngPath = QDir(tempDir.path()).filePath(QStringLiteral("count10_wave.png"));
        const bool pngOk = ed->exportPng(pngPath, &err);
        QImage reloadedPng(pngPath);
        st.check(pngOk && QFileInfo(pngPath).size() > 1000 && !reloadedPng.isNull(),
                 QStringLiteral("Export waveform to valid PNG image"), err);

        const QString pdfPath = QDir(tempDir.path()).filePath(QStringLiteral("count10_wave.pdf"));
        const bool pdfOk = ed->exportPdf(pdfPath, &err);
        QFile pdfFile(pdfPath);
        QByteArray pdfMagic;
        if (pdfFile.open(QIODevice::ReadOnly)) {
            pdfMagic = pdfFile.read(5);
        }
        st.check(pdfOk && QFileInfo(pdfPath).size() > 500 && pdfMagic == QByteArray("%PDF-"),
                 QStringLiteral("Export waveform to valid PDF document"), err);
    }

    // 6. Find: signal names, bus members, vector numbers, comments and text tabs
    {
        const QString findDir = QDir(tempDir.path()).filePath(QStringLiteral("find_work"));
        QDir().mkpath(findDir);
        copyFileCaseInsensitive(examplesDir, QStringLiteral("COUNT10.SI"), findDir);
        const QString findSi = SimDocument::findCompanionFile(
            QDir(findDir).filePath(QStringLiteral("COUNT10.SI")), QStringLiteral(".si"));
        st.check(win.openDocument(findSi, &err), QStringLiteral("Open pristine COUNT10.SI for Find"), err);
        win.viewTabs()->setCurrentIndex(0);
        WaveformEditorWidget *ed = win.waveformEditor();
        const SimDocument &doc = win.document();
        using Target = FindDialog::Target;

        auto selectedRow = [ed]() {
            int r0, r1;
            ed->selectedRowRange(r0, r1);
            return ed->visibleRows().value(r1);
        };
        auto selectedName = [&]() {
            const VisibleWaveformRow row = selectedRow();
            if (row.sigIndex < 0) return QString();
            const SignalItem &sig = doc.signalsList[row.sigIndex];
            return row.isBusMember() ? sig.members[row.memberIndex] : sig.name;
        };

        st.check(win.find(QStringLiteral("carry"), Target::SignalName, false, false, false) &&
                     selectedName() == QStringLiteral("carry"),
                 QStringLiteral("Find signal 'carry' selects its row"), selectedName());
        st.check(win.find(QStringLiteral("CL"), Target::SignalName, false, false, false) &&
                     selectedName() == QStringLiteral("clk") &&
                     win.find(QStringLiteral("CL"), Target::SignalName, false, false, false) &&
                     selectedName() == QStringLiteral("clr") &&
                     win.find(QStringLiteral("CL"), Target::SignalName, false, false, true) &&
                     selectedName() == QStringLiteral("clk"),
                 QStringLiteral("Find Next / Previous wrap through matching signals (clk, clr, clk)"),
                 selectedName());
        st.check(!win.find(QStringLiteral("CL"), Target::SignalName, true, false, false),
                 QStringLiteral("Find with Match case rejects 'CL' for 'clk'"));
        st.check(win.find(QStringLiteral("Q1"), Target::SignalName, false, true, false) &&
                     selectedName() == QStringLiteral("Q1") && selectedRow().isBusMember(),
                 QStringLiteral("Find bus member 'Q1' expands the bus and selects the member row"),
                 selectedName());
        st.check(!win.find(QStringLiteral("nosuchsignal"), Target::SignalName, false, false, false),
                 QStringLiteral("Find reports a missing signal name"));

        st.check(win.find(QStringLiteral("7"), Target::VectorNumber, false, false, false) &&
                     ed->cursorVector() == 6,
                 QStringLiteral("Find vector number 7 moves the cursor to vector 7"),
                 QString::number(ed->cursorVector() + 1));
        st.check(!win.find(QStringLiteral("999"), Target::VectorNumber, false, false, false),
                 QStringLiteral("Find rejects a vector number past the end"));

        ed->selectVector(0);
        const bool carry1 = win.find(QStringLiteral("carry"), Target::VectorText, false, false, false) &&
                            ed->cursorVector() == 9;
        const bool carry2 = win.find(QStringLiteral("carry"), Target::VectorText, false, false, false) &&
                            ed->cursorVector() == 20;
        const bool carry3 = win.find(QStringLiteral("carry"), Target::VectorText, false, false, false) &&
                            ed->cursorVector() == 9;
        const bool carryBack = win.find(QStringLiteral("carry"), Target::VectorText, false, false, true) &&
                               ed->cursorVector() == 20;
        st.check(carry1 && carry2 && carry3 && carryBack,
                 QStringLiteral("Find vector comment 'carry' steps through vectors 10, 21 and wraps"),
                 QString::number(ed->cursorVector() + 1));

        win.viewTabs()->setCurrentWidget(win.siSourceEditor()->parentWidget());
        QPlainTextEdit *siEd = win.siSourceEditor();
        siEd->moveCursor(QTextCursor::Start);
        st.check(win.find(QStringLiteral("vectors:"), Target::SignalName, false, false, false) &&
                     siEd->textCursor().selectedText().compare(QStringLiteral("VECTORS:"), Qt::CaseInsensitive) == 0,
                 QStringLiteral("Find in the .SI tab selects the text in the editor"),
                 siEd->textCursor().selectedText());
        st.check(!win.find(QStringLiteral("nosuchtext"), Target::SignalName, false, false, false),
                 QStringLiteral("Find in the .SI tab reports missing text"));

        // The menu path: Find Next without a search opens the Find box, then
        // Find Next searches with its text.
        win.viewTabs()->setCurrentIndex(0);
        QAction *findNextAct = nullptr;
        for (QAction *a : win.findChildren<QAction *>()) {
            if (a->text().remove(QLatin1Char('&')) == QStringLiteral("Find Next")) findNextAct = a;
        }
        st.check(findNextAct != nullptr && findNextAct->shortcuts().contains(QKeySequence(Qt::Key_F3)),
                 QStringLiteral("Edit menu has Find Next on F3"));
        if (findNextAct) {
            findNextAct->trigger();
            FindDialog *dlg = win.findDialog();
            st.check(dlg->isVisible(), QStringLiteral("Find Next without a search opens the Find box"));
            dlg->setText(QStringLiteral("dir"));
            dlg->setTarget(Target::SignalName);
            findNextAct->trigger();
            st.check(selectedName() == QStringLiteral("dir"),
                     QStringLiteral("Find Next from the menu finds the Find box text"), selectedName());
            dlg->close();
        }

        QFile timingFile(QDir(findDir).filePath(QStringLiteral("COUNT10.FIT")));
        const bool timingWritten = timingFile.open(QIODevice::WriteOnly) && timingFile.write(
            "** Path Delays **\n"
            "Timing model : ATF1504AS(L), speed grade -7\n"
            "Outputs\n"
            "Pin Output Type Slew tPD from tCO clock tAO from tOE tOD OE\n"
            "14 carry C fast 7.5 dir - - - - - - on\n") > 0;
        timingFile.close();
        st.check(timingWritten && win.openDocument(findSi, &err),
                 QStringLiteral("Load companion timing report"), err);
        TimingWidget *timing = win.timingView();
        st.check(win.viewTabs()->tabText(1) == QStringLiteral("Timing") &&
                     timing->report().paths.size() == 5 &&
                     timing->report().paths.first().from == QStringLiteral("dir"),
                 QStringLiteral("Timing follows Waveforms and preserves report endpoints"));
        win.viewTabs()->setCurrentWidget(timing->parentWidget());
        QTreeWidget *paths = timing->findChild<QTreeWidget *>(QStringLiteral("TimingPaths"));
        QStringList pathNames;
        const auto connection = QObject::connect(timing, &TimingWidget::pathSelected,
            [&pathNames](const QStringList &names, const QStringList &) { pathNames = names; });
        if (paths && paths->topLevelItemCount()) paths->setCurrentItem(paths->topLevelItem(0));
        st.check(pathNames.contains(QStringLiteral("dir")) && pathNames.contains(QStringLiteral("carry")),
                 QStringLiteral("Timing row selection exposes both connected signals"));
        QObject::disconnect(connection);

        const QString vcdPath = QDir(findDir).filePath(QStringLiteral("recording.VCD"));
        QFile vcd(vcdPath);
        const QByteArray recording = "$timescale 1 ps $end\n$scope module top $end\n"
            "$var wire 1 ! dir $end\n$var wire 1 ? carry $end\n$upscope $end\n"
            "$enddefinitions $end\n$dumpvars\n0!\nx?\n$end\n#10\n1!\n#17\n1?\n#30\n";
        const bool vcdWritten = vcd.open(QIODevice::WriteOnly) && vcd.write(recording) == recording.size();
        vcd.close();
        const QString vectorsBefore = win.document().serializeSi();
        const QString sourceBefore = win.siSourceText();
        const QString stimulusPath = win.document().filePath;
        win.document().modified = true;
        st.check(vcdWritten && win.openDocument(vcdPath, &err) && win.timedWaveformsActive() &&
                     win.document().serializeSi() == vectorsBefore && win.siSourceText() == sourceBefore &&
                     win.document().filePath == stimulusPath && win.hasUnsavedChanges(),
                 QStringLiteral("Import VCD preserves unsaved editable vectors and source text"), err);
        st.check(win.timedWaveformView()->document() &&
                     win.timedWaveformView()->document()->formatTime(17) == QStringLiteral("17 ps"),
                 QStringLiteral("Imported waveforms retain physical timestamps"));
        timing->pathSelected({QStringLiteral("dir"), QStringLiteral("carry")}, {});
        st.check(win.timedWaveformView()->selectedSignals() ==
                     QStringList{QStringLiteral("top.dir"), QStringLiteral("top.carry")},
                 QStringLiteral("Timing paths select imported waveform signals"));
        st.check(!win.saveDocumentAs(vcdPath, &err) && vcd.open(QIODevice::ReadOnly) &&
                     vcd.readAll() == recording,
                 QStringLiteral("Saving vectors cannot overwrite a VCD recording"));
        vcd.close();
        const QString invalidPath = QDir(findDir).filePath(QStringLiteral("invalid.vcd"));
        QFile invalid(invalidPath);
        if (invalid.open(QIODevice::WriteOnly)) { invalid.write("$timescale 1 ns"); invalid.close(); }
        st.check(!win.importVcd(invalidPath, &err) && win.timedWaveformsActive() &&
                     win.timedWaveformView()->document()->endTime == 30 &&
                     win.document().serializeSi() == vectorsBefore,
                 QStringLiteral("Invalid VCD preserves both the current recording and vectors"));
        st.check(WaveformWindow::openInWindow(vcdPath, &win, &err) == &win,
                 QStringLiteral("Reopening an imported recording reuses its window"), err);
        win.showVectorWaveforms();
        st.check(!win.timedWaveformsActive() && win.document().serializeSi() == vectorsBefore,
                 QStringLiteral("Returning to editable waveforms preserves the vector workflow"));
        win.document().modified = false;
        win.viewTabs()->setCurrentIndex(0);
    }

    // 7. Print Colors: colour and black-and-white rendering for Print / PDF
    {
        WaveformEditorWidget *ed = win.waveformEditor();
        SimDocument &doc = win.document();
        ed->setAllBusesExpanded(true);
        if (doc.vectors.size() >= 6) {
            doc.setPinState(1, QStringLiteral("clk"), QLatin1Char('K'));
            doc.setPinState(2, QStringLiteral("dir"), QLatin1Char('X'));
            doc.setPinState(3, QStringLiteral("Q0"), QLatin1Char('P'));
            doc.setPinState(4, QStringLiteral("Q1"), QLatin1Char('*'));
            SimError mismatch;
            mismatch.expected = QLatin1Char('H');
            mismatch.pinName = QStringLiteral("carry");
            doc.vectors[5].errors.append(mismatch);
        }
        doc.signalsList[0].customColor = QColor(255, 0, 0);
        ed->refreshAll();

        const QImage colorImg = ed->renderToImage(24, false);
        const QImage monoImg = ed->renderToImage(24, true);
        auto isGray = [](QRgb px) {
            return qAbs(qRed(px) - qGreen(px)) <= 6 && qAbs(qGreen(px) - qBlue(px)) <= 6;
        };
        int colorPixels = 0;
        for (int y = 0; y < colorImg.height(); ++y) {
            for (int x = 0; x < colorImg.width(); ++x) {
                if (!isGray(colorImg.pixel(x, y))) ++colorPixels;
            }
        }
        int monoColorPixels = 0, darkPixels = 0, whitePixels = 0;
        QSet<int> grays;
        for (int y = 0; y < monoImg.height(); ++y) {
            for (int x = 0; x < monoImg.width(); ++x) {
                const QRgb px = monoImg.pixel(x, y);
                if (!isGray(px)) ++monoColorPixels;
                if (qGray(px) < 64) ++darkPixels;
                if (qGray(px) == 255) ++whitePixels;
                grays.insert(qGray(px) / 16);
            }
        }
        st.check(colorPixels > 1000, QStringLiteral("Colour print image uses colours"),
                 QStringLiteral("%1 coloured pixels").arg(colorPixels));
        st.check(monoImg.size() == colorImg.size() && monoColorPixels == 0,
                 QStringLiteral("Black-and-white print image has no colour, also for a custom signal colour"),
                 QStringLiteral("%1 coloured pixels").arg(monoColorPixels));
        st.check(darkPixels > 1000 && whitePixels > monoImg.width() * monoImg.height() / 3 && grays.size() >= 4,
                 QStringLiteral("Black-and-white print image draws dark traces on white with grey patterns"),
                 QStringLiteral("%1 dark, %2 white, %3 grey levels").arg(darkPixels).arg(whitePixels).arg(grays.size()));
        st.check(ed->renderToImage(24, false) == colorImg,
                 QStringLiteral("Colour rendering is unchanged after a black-and-white render"));

        const QString monoPdf = QDir(tempDir.path()).filePath(QStringLiteral("count10_bw.pdf"));
        QFile::remove(monoPdf);
        st.check(ed->exportPdf(monoPdf, &err, false) && QFileInfo(monoPdf).size() > 500,
                 QStringLiteral("Export waveform to black-and-white PDF"), err);

        st.check(win.printColors(), QStringLiteral("Print Colors is on by default"));
        win.setPrintColors(false);
        {
            WaveformWindow other;
            st.check(!other.printColors(), QStringLiteral("Print Colors setting persists in QSettings"));
        }
        win.setPrintColors(true);
        doc.signalsList[0].customColor = QColor();
    }

    // 8. Several documents: one top-level window per document
    {
        auto actionIn = [](QWidget *w, const QString &label) -> QAction * {
            for (QAction *a : w->findChildren<QAction *>()) {
                if (a->text().remove(QLatin1Char('&')) == label) return a;
            }
            return nullptr;
        };
        st.check(WaveformWindow::windows() == QList<WaveformWindow *>{&win},
                 QStringLiteral("The self-test window is the only waveform window"),
                 QString::number(WaveformWindow::windows().size()));

        const QString multiDir = QDir(tempDir.path()).filePath(QStringLiteral("multi_work"));
        QDir().mkpath(multiDir);
        copyFileCaseInsensitive(examplesDir, QStringLiteral("GATES.SI"), multiDir);
        copyFileCaseInsensitive(examplesDir, QStringLiteral("ADDER.SI"), multiDir);
        const QString gatesPath = SimDocument::findCompanionFile(
            QDir(multiDir).filePath(QStringLiteral("GATES.SI")), QStringLiteral(".si"));
        const QString adderPath = SimDocument::findCompanionFile(
            QDir(multiDir).filePath(QStringLiteral("ADDER.SI")), QStringLiteral(".si"));

        // win holds COUNT10.SI, so GATES.SI opens in a second window.
        const QString winPath = win.document().filePath;
        QPointer<WaveformWindow> second = WaveformWindow::openInWindow(gatesPath, &win, &err);
        st.check(second && second != &win && WaveformWindow::windows().size() == 2 &&
                     second->isVisible() && second->testAttribute(Qt::WA_DeleteOnClose) &&
                     second->document().filePath == gatesPath && win.document().filePath == winPath,
                 QStringLiteral("Opening a file from a window with a document opens a second window"), err);
        st.check(WaveformWindow::openInWindow(gatesPath, &win, &err) == second &&
                     WaveformWindow::windows().size() == 2,
                 QStringLiteral("Opening a file that is already open switches to its window"));

        // An untitled, unchanged window is reused.
        QPointer<WaveformWindow> empty = WaveformWindow::newWindow(&win);
        st.check(empty && empty->isUntouched() &&
                     WaveformWindow::openInWindow(adderPath, empty, &err) == empty &&
                     WaveformWindow::windows().size() == 3,
                 QStringLiteral("Opening a file from an empty window uses that window"), err);

        if (second) {
            // Edits and undo stay in their own window.
            QAction *winUndo = actionIn(&win, QStringLiteral("Undo"));
            QAction *secondUndo = actionIn(second, QStringLiteral("Undo"));
            const bool winUndoBefore = winUndo && winUndo->isEnabled();
            const QChar winState = win.document().pinState(0, win.document().allOrderedPins().first());
            second->waveformEditor()->selectAll();
            second->waveformEditor()->applyStateToSelection(QLatin1Char('X'));
            st.check(secondUndo && secondUndo->isEnabled() && winUndo &&
                         winUndo->isEnabled() == winUndoBefore && second->document().modified &&
                         win.document().pinState(0, win.document().allOrderedPins().first()) == winState,
                     QStringLiteral("Edits and undo of one window leave the other window alone"));
            if (secondUndo) secondUndo->trigger();
            st.check(!second->document().modified,
                     QStringLiteral("Undo in the second window restores its own document"));

            // Window menu lists all windows and marks the current one.
            QMenu *winMenu = nullptr;
            for (QAction *a : win.menuBar()->actions()) {
                if (a->text().remove(QLatin1Char('&')) == QStringLiteral("Window")) winMenu = a->menu();
            }
            QStringList listed;
            QString checked;
            if (winMenu) {
                emit winMenu->aboutToShow();
                for (QAction *a : winMenu->actions()) {
                    QString text = a->text().remove(QLatin1Char('&'));
                    if (text.endsWith(QStringLiteral(" *"))) text.chop(2);
                    if (text.endsWith(QStringLiteral(".SI"), Qt::CaseInsensitive)) {
                        listed.append(text);
                        if (a->isChecked()) checked = text;
                    }
                }
            }
            st.check(listed.size() == 3 && listed[1].endsWith(QFileInfo(gatesPath).fileName()) &&
                         checked == listed[0],
                     QStringLiteral("Window menu lists every waveform window and checks the current one"),
                     listed.join(QStringLiteral(", ")));

            // Shared settings reach the other windows.
            win.setPrintColors(false);
            st.check(!second->printColors() && !empty->printColors(),
                     QStringLiteral("Print Colors changed in one window applies to all windows"));
            win.setPrintColors(true);

            // Cascade and Tile on the screen's available area.
            win.show();
            QScreen *scr = win.screen();
            const QRect area = scr->availableGeometry();
            WaveformWindow::arrangeWindows(true, scr);
            const QRect g1 = win.frameGeometry(), g2 = second->frameGeometry(), g3 = empty->frameGeometry();
            st.check(WaveformWindow::canArrangeWindows() && g1.topLeft() == area.topLeft() &&
                         g1.topLeft() != g2.topLeft() && g2.topLeft() != g3.topLeft() &&
                         area.contains(g2.topLeft()) && area.contains(g3.topLeft()),
                     QStringLiteral("Tile places the windows side by side on the available screen area"),
                     QStringLiteral("%1,%2 %3,%4 %5,%6").arg(g1.x()).arg(g1.y()).arg(g2.x()).arg(g2.y()).arg(g3.x()).arg(g3.y()));
            WaveformWindow::arrangeWindows(false, scr);
            QList<QPoint> corners = {win.frameGeometry().topLeft(), second->frameGeometry().topLeft(),
                                     empty->frameGeometry().topLeft()};
            std::sort(corners.begin(), corners.end(),
                      [](const QPoint &a, const QPoint &b) { return a.x() < b.x(); });
            const QPoint d1 = corners[1] - corners[0];
            const QPoint d2 = corners[2] - corners[1];
            st.check(corners[0] == area.topLeft() && d1.x() > 0 && d1 == QPoint(d1.x(), d1.x()) &&
                         d2 == d1 && area.contains(corners[2]),
                     QStringLiteral("Cascade offsets each window from the previous one"),
                     QStringLiteral("%1,%2").arg(d1.x()).arg(d1.y()));
            win.hide();

            // Closing a window removes it from the list; it deletes itself.
            empty->close();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            st.check(!empty && WaveformWindow::windows().size() == 2,
                     QStringLiteral("Closing a window deletes it and drops it from the window list"));
            second->close();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }
    }

    // 9. Save All: every modified window's document is saved
    {
        const QString saveDir = QDir(tempDir.path()).filePath(QStringLiteral("saveall_work"));
        QDir().mkpath(saveDir);
        copyFileCaseInsensitive(examplesDir, QStringLiteral("COUNT10.SI"), saveDir);
        copyFileCaseInsensitive(examplesDir, QStringLiteral("GATES.SI"), saveDir);
        copyFileCaseInsensitive(examplesDir, QStringLiteral("ADDER.SI"), saveDir);
        const QString countPath = SimDocument::findCompanionFile(
            QDir(saveDir).filePath(QStringLiteral("COUNT10.SI")), QStringLiteral(".si"));
        const QString gatesPath = SimDocument::findCompanionFile(
            QDir(saveDir).filePath(QStringLiteral("GATES.SI")), QStringLiteral(".si"));
        const QString adderPath = SimDocument::findCompanionFile(
            QDir(saveDir).filePath(QStringLiteral("ADDER.SI")), QStringLiteral(".si"));

        st.check(win.openDocument(countPath, &err), QStringLiteral("Open COUNT10.SI for Save All"), err);
        QPointer<WaveformWindow> gatesWin = WaveformWindow::openInWindow(gatesPath, &win, &err);
        QPointer<WaveformWindow> adderWin = WaveformWindow::openInWindow(adderPath, &win, &err);
        st.check(gatesWin && adderWin && WaveformWindow::windows().size() == 3,
                 QStringLiteral("Open GATES.SI and ADDER.SI in two more windows"), err);

        QAction *saveAllAct = nullptr;
        for (QAction *a : win.findChildren<QAction *>()) {
            if (a->text().remove(QLatin1Char('&')) == QStringLiteral("Save All")) saveAllAct = a;
        }
        st.check(saveAllAct && saveAllAct->shortcut() == QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_S),
                 QStringLiteral("File menu has Save All on Ctrl+Alt+S"));

        if (gatesWin && adderWin) {
            const QString countPin = win.document().allOrderedPins().first();
            const QString gatesPin = gatesWin->document().allOrderedPins().first();
            const QChar countNew = win.document().pinState(0, countPin) == QLatin1Char('X') ? QLatin1Char('0') : QLatin1Char('X');
            const QChar gatesNew = gatesWin->document().pinState(0, gatesPin) == QLatin1Char('X') ? QLatin1Char('0') : QLatin1Char('X');
            win.document().setPinState(0, countPin, countNew);
            win.document().modified = true;
            gatesWin->document().setPinState(0, gatesPin, gatesNew);
            gatesWin->document().modified = true;
            const QDateTime adderTime = QFileInfo(adderPath).lastModified();

            st.check(WaveformWindow::saveAll(false, &err), QStringLiteral("Save All saves every modified window"), err);
            SimDocument countDisk, gatesDisk;
            st.check(!win.hasUnsavedChanges() && !gatesWin->hasUnsavedChanges() &&
                         countDisk.loadFile(countPath, &err) && countDisk.pinState(0, countPin) == countNew &&
                         gatesDisk.loadFile(gatesPath, &err) && gatesDisk.pinState(0, gatesPin) == gatesNew,
                     QStringLiteral("Save All wrote both changed documents to disk"), err);
            st.check(QFileInfo(adderPath).lastModified() == adderTime,
                     QStringLiteral("Save All leaves an unchanged document's file alone"));

            // An untitled document cannot be saved without asking for a name.
            QPointer<WaveformWindow> untitled = WaveformWindow::newWindow(&win);
            untitled->document().modified = true;
            st.check(!WaveformWindow::saveAll(false, &err) && !err.isEmpty(),
                     QStringLiteral("Save All without dialogs reports an untitled document"), err);
            untitled->document().modified = false;

            for (const QPointer<WaveformWindow> &w : {gatesWin, adderWin, untitled}) {
                if (w) w->close();
            }
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            st.check(WaveformWindow::windows().size() == 1,
                     QStringLiteral("Close the Save All windows"));
        }
    }

    // The timing action uses the current vector document and opens its VCD
    // without replacing editable stimulus after the asynchronous run.
    {
        TimingSimulationOptions tools;
        TimingSimulationRunner::discoverIcarus(&tools);
        if (!tools.iverilogProgram.isEmpty() && !tools.vvpProgram.isEmpty()) {
            const QString timingDir = QDir(tempDir.path()).filePath(QStringLiteral("timing_ui"));
            QDir().mkpath(timingDir);
            const QString sourcePath = QDir(timingDir).filePath(QStringLiteral("timingui.pld"));
            const QString vectorsPath = QDir(timingDir).filePath(QStringLiteral("timingui.si"));
            QFile source(sourcePath), vectors(vectorsPath);
            const bool written = source.open(QIODevice::WriteOnly) && source.write(
                "Name timingui; Device f1502plcc44;\npin 4 = a; pin 5 = b; pin 16 = y;\ny = a & b;\n") > 0 &&
                vectors.open(QIODevice::WriteOnly) && vectors.write(
                "Name timingui; Device f1502plcc44;\nORDER: a,b,y;\nVECTORS:\n0 1 X\n1 1 X\n0 1 X\n") > 0;
            source.close(); vectors.close();
            WaveformWindow timedWin;
            timedWin.setCustomLibraryPath(libs.first());
            st.check(written && timedWin.openDocument(vectorsPath, &err),
                     QStringLiteral("Open the timing-simulation UI fixture"), err);
            timedWin.document().setPinState(0, QStringLiteral("a"), QLatin1Char('1'));
            const QString savedVectors = timedWin.document().serializeSi();
            auto *runner = timedWin.findChild<TimingSimulationRunner *>();
            const auto runTiming = [&](quint64 periodPs) {
                if (!runner) return false;
                QEventLoop loop;
                QObject::connect(runner, &TimingSimulationRunner::finished, &loop,
                    [&](bool ok, const QString &, const QString &error) {
                        err = error;
                        loop.exit(ok ? 1 : 0);
                    });
                // Start inside the loop so even a synchronous finish can exit it.
                QTimer::singleShot(0, &loop, [&] {
                    if (!timedWin.runTimingSimulation(periodPs, false, &err)) loop.quit();
                });
                QTimer::singleShot(90000, &loop, [&] { runner->cancel(); loop.quit(); });
                return loop.exec() == 1;
            };
            const bool succeeded = runTiming(100000);
            st.check(succeeded && timedWin.timedWaveformsActive() &&
                         timedWin.timedWaveformView()->document() && timedWin.timedWaveformView()->document()->endTime > 0 &&
                         timedWin.document().serializeSi() == savedVectors && timedWin.hasUnsavedChanges(),
                     QStringLiteral("Run Timing Simulation opens VCD and preserves unsaved vectors"),
                     err + (runner ? runner->log() : QString()));
            const auto *runAction = timedWin.findChild<QAction *>(QStringLiteral("RunTimingSimulation"));
            const auto *cancelAction = timedWin.findChild<QAction *>(QStringLiteral("CancelTimingSimulation"));
            st.check(runAction && runAction->isEnabled() && cancelAction && !cancelAction->isEnabled(),
                     QStringLiteral("Timing simulation restores run and cancellation controls"));
            timedWin.document().modified = false;
            const bool xcWritten = source.open(QIODevice::WriteOnly | QIODevice::Truncate) && source.write(
                "Name timingui; Device xc9536xlpc44;\nPin 5=clk; Pin 1=a; Pin 2=q; q.d=a; q.ck=clk;\n") > 0 &&
                vectors.open(QIODevice::WriteOnly | QIODevice::Truncate) && vectors.write(
                "ORDER: clk,a,q; VECTORS:\n00X\nC1X\nC0X\n") > 0;
            source.close(); vectors.close();
            const bool violating = xcWritten && timedWin.openDocument(vectorsPath, &err) &&
                runTiming(8000);
            const auto *status = timedWin.findChild<QLabel *>(QStringLiteral("StatusBadge"));
            st.check(violating && !runner->violations().isEmpty() &&
                     timedWin.timedWaveformsActive() && status && status->text().contains(QStringLiteral("Timing violations")),
                     QStringLiteral("Timing violations retain the VCD and show an error status"),
                     err + (runner ? runner->log() : QString()));
        } else std::fprintf(stdout, "  [SKIP] Icarus Verilog is unavailable for the timing action test\n");
    }

    for (const QString &language : {QStringLiteral("Verilog"), QStringLiteral("VHDL")}) {
        if (qEnvironmentVariable(language == QStringLiteral("VHDL") ? "FUSECRAFT_SELFTEST_VHDL" :
                                                                      "FUSECRAFT_SELFTEST_VERILOG") != QStringLiteral("1")) continue;
        const bool vhdl = language == QStringLiteral("VHDL");
        const QString directory = QDir(tempDir.path()).filePath(language.toLower() + QStringLiteral("_ui"));
        QDir().mkpath(directory);
        const QString source = QDir(directory).filePath(vhdl ? QStringLiteral("rtlui.vhd") : QStringLiteral("rtlui.v"));
        const QString vectors = QDir(directory).filePath(QStringLiteral("rtlui.si"));
        VerilogProject project = VerilogProject::defaults(source);
        project.device = QStringLiteral("f1502plcc44");
        const QByteArray design = vhdl
            ? "library ieee; use ieee.std_logic_1164.all;\n"
              "entity rtlui is port(a,b: in std_logic; y: out std_logic); end;\n"
              "architecture rtl of rtlui is begin y <= a and b; end;\n"
            : "module rtlui(input a, input b, output y); assign y = a & b; endmodule\n";
        const bool written = project.save(source, &err) && ProjectAccess::writeFile(source, design, &err) &&
            ProjectAccess::writeFile(QDir(directory).filePath(QStringLiteral("rtlui.pins")),
                "a : 4\nb : 5\ny : 16\n", &err) &&
            ProjectAccess::writeFile(vectors,
                "Name rtlui; Device f1502plcc44; ORDER: P4,P5,P16; VECTORS:\n0 0 L\n0 1 L\n1 0 L\n1 1 H\n", &err);
        WaveformWindow rtlWindow;
        rtlWindow.setCustomLibraryPath(libs.first());
        QString log;
        const bool simulated = written && rtlWindow.openDocument(vectors, &err) &&
            rtlWindow.runSimulation(true, false, &log);
        st.check(simulated && rtlWindow.document().signalsList.size() == 3 &&
                 rtlWindow.document().signalsList[2].displayLabel() == QStringLiteral("y"),
                 QStringLiteral("The waveform editor compiles %1 and displays original port names").arg(language), err + log);
        if (simulated) {
            auto *runner = rtlWindow.findChild<TimingSimulationRunner *>();
            QEventLoop loop;
            QTimer deadline;
            deadline.setSingleShot(true);
            bool succeeded = false;
            QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
            QObject::connect(runner, &TimingSimulationRunner::finished, &loop,
                [&](bool ok, const QString &, const QString &message) { succeeded = ok; err = message; loop.quit(); });
            const bool started = rtlWindow.runTimingSimulation(100000, false, &err);
            if (started && runner->isRunning()) { deadline.start(90000); loop.exec(); }
            st.check(started && succeeded && rtlWindow.timedWaveformsActive(),
                QStringLiteral("Waveform editor timing simulation resolves %1 physical-pin vectors").arg(language), err + runner->log());
            if (runner->isRunning()) runner->cancel();
        }
    }

    std::fprintf(stdout, "=== Summary: %d passed, %d failed ===\n", st.passed, st.failed);
    return (st.failed == 0) ? 0 : 1;
}
