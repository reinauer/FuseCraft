#include "selftest.h"
#include "../common/project_access.h"
#include <QProcessEnvironment>

#include "../common/about_dialog.h"
#include "../common/cupl_highlighter.h"
#include "../common/help_window.h"
#include "../common/source_tree.h"
#include "../common/timing_runner.h"
#include "../common/user_name.h"
#include "../waveform/TimedWaveformView.h"
#include "../waveform/WaveformSelfTest.h"
#include "../waveform/WaveformWindow.h"
#include "code_editor.h"
#include "command_line_tools.h"
#include "compiler_options.h"
#include "device_library.h"
#include "dialogs.h"
#include "error_catalog.h"
#include "export_fuse_map.h"
#include "font_settings.h"
#include "mainwindow.h"
#include "pin_diagram.h"
#include "recover_project.h"
#include "tool_paths.h"
#include "user_tools.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QMessageBox>
#include <QPalette>
#include <QProcess>
#include <QPixmap>
#include <QRadioButton>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTableWidget>
#include <QMap>
#include <QMenu>
#include <QTextBlock>
#include <QTextBrowser>
#include <QThread>
#include <QTextDocument>
#include <QTextLayout>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <cstdio>
#include <utility>

namespace SelfTest {

namespace {

bool check(bool cond, const char *desc, const QString &detail = QString()) {
    if (cond) {
        std::fprintf(stdout, "[PASS] %s\n", desc);
        std::fflush(stdout);
        return true;
    }
    std::fprintf(stderr, "[FAIL] %s%s%s\n",
                 desc,
                 detail.isEmpty() ? "" : ": ",
                 detail.toUtf8().constData());
    std::fflush(stderr);
    return false;
}

// One token of a highlighting sample: the n-th occurrence of `token` on
// line `line` (0-based) is expected in highlight class `cls`; "plain" means
// no colour at all.
struct TokenClass {
    int line;
    const char *token;
    int occurrence;
    const char *cls;
};

// Highlight `text` as `language` and check that every token has one
// format throughout, that tokens of one class share a colour, that "plain"
// tokens have none and, if `distinct`, that different classes differ.
bool checkHighlighting(const char *desc, const QString &text, CuplHighlighter::Language language,
                       const QList<TokenClass> &expect, bool distinct) {
    QTextDocument doc;
    doc.setPlainText(text);
    CuplHighlighter highlighter(&doc, language, CuplHighlighter::Theme::Light);
    highlighter.rehighlight();

    auto colourAt = [](const QTextBlock &blk, int pos) -> QString {
        for (const QTextLayout::FormatRange &r : blk.layout()->formats()) {
            if (pos >= r.start && pos < r.start + r.length) {
                const QBrush b = r.format.foreground();
                return b.style() == Qt::NoBrush ? QString() : b.color().name();
            }
        }
        return QString();
    };

    QMap<QString, QString> colourOf;
    QStringList problems;
    for (const TokenClass &t : expect) {
        const QTextBlock blk = doc.findBlockByNumber(t.line);
        int pos = -1;
        for (int i = 0; i <= t.occurrence; ++i) {
            pos = blk.text().indexOf(QLatin1String(t.token), pos + 1);
        }
        const QString where = QStringLiteral("line %1 '%2'").arg(t.line).arg(QLatin1String(t.token));
        if (pos < 0) {
            problems << where + QStringLiteral(" not found");
            continue;
        }
        const QString colour = colourAt(blk, pos);
        for (int i = 1; i < int(qstrlen(t.token)); ++i) {
            if (colourAt(blk, pos + i) != colour) {
                problems << where + QStringLiteral(" is split");
                break;
            }
        }
        const QString cls = QLatin1String(t.cls);
        if (cls == QLatin1String("plain")) {
            if (!colour.isEmpty()) {
                problems << where + QStringLiteral(" should be plain, is ") + colour;
            }
        } else if (colour.isEmpty()) {
            problems << where + QStringLiteral(" should be ") + cls + QStringLiteral(", is plain");
        } else if (colourOf.contains(cls) && colourOf[cls] != colour) {
            problems << where + QStringLiteral(" differs from other ") + cls;
        } else {
            colourOf[cls] = colour;
        }
    }
    if (distinct) {
        for (auto a = colourOf.cbegin(); a != colourOf.cend(); ++a) {
            for (auto b = std::next(a); b != colourOf.cend(); ++b) {
                if (a.value() == b.value()) {
                    problems << a.key() + QStringLiteral(" and ") + b.key() + QStringLiteral(" look the same");
                }
            }
        }
    }
    return check(problems.isEmpty(), desc, problems.join(QStringLiteral("; ")));
}

// The help window: pages found, contents and index filled, every contents
// entry opens a page, keywords lead to their topics (also with F1 in the
// editor) and, with Qt Help, the full-text search finds something.  With
// FUSECRAFT_SELFTEST_HELP_PNG=<dir> a few pages are also saved as pictures in
// a light and a dark palette.
bool checkHelp() {
    bool ok = true;
    QTemporaryDir cacheDir;
    Help::setCacheDirectory(cacheDir.path());
    HelpWindow *help = HelpWindow::instance();
    ok &= check(help->isAvailable(), "Open the help pages", help->problem());
    if (!help->isAvailable()) {
        return false;
    }
    std::fprintf(stdout, "[INFO] help shown with %s\n", help->usesQtHelp() ? "Qt Help" : "the plain page viewer");

    const QList<QUrl> pages = help->contentsUrls();
    ok &= check(pages.size() >= 20, "Help contents tree is filled",
                QString::number(pages.size()));
    ok &= check(help->indexEntryCount() >= 100, "Help index is filled",
                QString::number(help->indexEntryCount()));
    QStringList empty;
    for (const QUrl &url : pages) {
        help->openUrl(url);
        if (help->browser()->toPlainText().trimmed().size() < 40 || help->browser()->documentTitle().isEmpty()) {
            empty << url.toString();
        }
    }
    ok &= check(empty.isEmpty(), "Every contents entry opens a page with a title", empty.join(QStringLiteral(", ")));

    struct WordAt { const char *line; int column; const char *keyword; };
    const WordAt words[] = {
        {"field addr = [a7..0];", 2, "FIELD"},
        {"$define WIDTH 8", 3, "$DEFINE"},
        {"q0.oe = en;", 4, ".oe"},
        {"[q3..0].d = [d3..0];", 9, ".d"},
        {"y = addr:&;", 9, ":&"},
        {"y = addr:&;", 10, ":&"},
        {"y = addr:&;", 6, "ADDR"},
        {"SEQUENCED count {", 17, ""},
        {"present 'b'01 next 'b'10;", 3, "PRESENT"},
    };
    QStringList wrong;
    for (const WordAt &w : words) {
        const QString got = Help::keywordAt(QString::fromLatin1(w.line), w.column);
        if (got != QLatin1String(w.keyword)) {
            wrong << QStringLiteral("'%1'@%2 -> '%3'").arg(QLatin1String(w.line)).arg(w.column).arg(got);
        }
    }
    ok &= check(wrong.isEmpty(), "Help keyword under the cursor", wrong.join(QStringLiteral("; ")));

    QStringList missing;
    for (const char *kw : {"PIN", "PINNODE", "NODE", "FIELD", "TABLE", "SEQUENCE", "SEQUENCED", "SEQUENCEJK",
                           "SEQUENCERS", "SEQUENCET", "PRESENT", "NEXT", "OUT", "DEFAULT", "CONDITION", "FUNCTION",
                           "APPEND", "MIN", "PROPERTY", "$DEFINE", "$UNDEF", "$INCLUDE", "$IFDEF", "$IFNDEF",
                           "$ELSE", "$ENDIF", "$MACRO", "$MEND", "$REPEAT", "$REPEND", ".d", ".oe", ".ar", ".sp",
                           ".t", ".ck", ".io", ":&", ":#", ":$", "ORDER", "VECTORS", "BASE", "$MSG", "$TRACE"}) {
        if (help->topicsForKeyword(QLatin1String(kw)).isEmpty()) {
            missing << QLatin1String(kw);
        }
    }
    ok &= check(missing.isEmpty(), "Index keywords lead to topics", missing.join(QStringLiteral(" ")));
    const QUrl fieldDesign = help->topicFor(QStringLiteral("FIELD"), Help::Context::Design);
    const QUrl fieldSim = help->topicFor(QStringLiteral("FIELD"), Help::Context::Simulator);
    ok &= check(fieldDesign.isValid() && fieldSim.isValid() && fieldDesign != fieldSim
                    && fieldSim.path().contains(QStringLiteral("sim")),
                "FIELD has a design and a simulator topic",
                fieldDesign.toString() + QStringLiteral(" / ") + fieldSim.toString());

    // F1 on a keyword in the editor opens its topic
    {
        CodeEditor editor;
        editor.setFilePath(QStringLiteral("example.pld"));
        editor.setPlainText(QStringLiteral("field addr = [a7..0];\n"));
        QTextCursor c = editor.textCursor();
        c.setPosition(2);
        editor.setTextCursor(c);
        help->openUrl(help->homeUrl());
        QKeyEvent override(QEvent::ShortcutOverride, Qt::Key_F1, Qt::NoModifier);
        QApplication::sendEvent(&editor, &override);
        QKeyEvent press(QEvent::KeyPress, Qt::Key_F1, Qt::NoModifier);
        QApplication::sendEvent(&editor, &press);
        ok &= check(override.isAccepted() && help->currentUrl().path() == fieldDesign.path(),
                    "F1 in the editor opens the topic of the keyword", help->currentUrl().toString());
    }

    if (help->usesQtHelp()) {
        const int hits = help->searchBlocking(QStringLiteral("minimization"));
        ok &= check(hits > 0, "Full-text search of the help finds pages", QString::number(hits));
    } else {
        std::fprintf(stdout, "[INFO] full-text search needs Qt Help; skipped\n");
    }

    help->resize(1000, 720);
    help->openUrl(help->homeUrl());
    ok &= check(!help->grab().isNull(), "Offscreen render of the help window");

    const QString pngDir = qEnvironmentVariable("FUSECRAFT_SELFTEST_HELP_PNG");
    if (!pngDir.isEmpty()) {
        QDir().mkpath(pngDir);
        const QPalette light = QApplication::palette();
        QPalette dark = light;
        dark.setColor(QPalette::Window, QColor(0x2b, 0x2b, 0x2b));
        dark.setColor(QPalette::WindowText, QColor(0xe6, 0xe6, 0xe6));
        dark.setColor(QPalette::Base, QColor(0x1e, 0x1e, 0x1e));
        dark.setColor(QPalette::Text, QColor(0xe6, 0xe6, 0xe6));
        dark.setColor(QPalette::Button, QColor(0x3a, 0x3a, 0x3a));
        dark.setColor(QPalette::ButtonText, QColor(0xe6, 0xe6, 0xe6));
        const QStringList shots = qEnvironmentVariable("FUSECRAFT_SELFTEST_HELP_PAGES",
            QStringLiteral("index.html lang-expressions.html sim-language.html")).split(QLatin1Char(' '), Qt::SkipEmptyParts);
        for (const QString &page : shots) {
            for (int mode = 0; mode < 2; ++mode) {
                help->setPalette(mode == 0 ? light : dark);
                help->openUrl(help->pageUrl(page));
                const QString file = QDir(pngDir).filePath(
                    QFileInfo(page).completeBaseName() + (mode == 0 ? QStringLiteral("-light.png") : QStringLiteral("-dark.png")));
                help->grab().save(file);
            }
        }
        help->setPalette(light);
    }
    help->close();
    return ok;
}

// The About dialog's "Third-party software" list names every component that
// ships with this layout of the program, and its License links lead to the
// notices staged or installed with it (share/fusecraft/licenses, the HDL tool
// trees, Contents/Resources of the Mac app).
bool checkAboutThirdParty() {
    const QDir app(QCoreApplication::applicationDirPath());
    const QString data = AboutDialog::dataDirectory();
    const auto bundled = [&](const QString &relative) {
        return QFileInfo::exists(app.filePath(QStringLiteral("../Resources/") + relative)) ||
               (!data.isEmpty() && QFileInfo::exists(QDir(data).filePath(relative)));
    };
    QStringList expected{QStringLiteral("Qt"), QStringLiteral("Berkeley Espresso"),
                         QStringLiteral("Project Combine"), QStringLiteral("RE4k")};
#ifdef Q_OS_WIN
    if (QFileInfo::exists(app.filePath(QStringLiteral("machfitr.exe"))))
#else
    if (QFileInfo::exists(app.filePath(QStringLiteral("machfitr"))))
#endif
        expected << QStringLiteral("OpenMACHXL");
    if (bundled(QStringLiteral("yosys"))) expected << QStringLiteral("Yosys") << QStringLiteral("ABC");
    if (bundled(QStringLiteral("iverilog"))) expected << QStringLiteral("Icarus Verilog");
    if (bundled(QStringLiteral("ghdl"))) expected << QStringLiteral("GHDL") << QStringLiteral("GNAT runtime");
    if (QFileInfo::exists(app.filePath(QStringLiteral("../Frameworks/Sparkle.framework"))))
        expected << QStringLiteral("Sparkle");

    // The dialog of Help > About FuseCraft, checked while it runs.
    MainWindow window;
    QAction *about = nullptr;
    for (QAction *action : window.findChildren<QAction *>())
        if (action->text().startsWith(QStringLiteral("&About FuseCraft"))) about = action;
    if (!check(about != nullptr, "Help menu has About FuseCraft")) return false;
    bool ok = true;
    bool seen = false;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, [&] {
        auto *dialog = dynamic_cast<AboutDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        poll.stop();
        seen = true;
        auto *list = dialog->findChild<QLabel *>(QStringLiteral("thirdParty"));
        auto *toggle = dialog->findChild<QToolButton *>(QStringLiteral("thirdPartyDisclosure"));
        auto *details = dialog->findChild<QToolButton *>(QStringLiteral("detailsDisclosure"));
        if (!check(list && toggle && details, "About dialog has Library details and Third-party software")) {
            ok = false;
            dialog->reject();
            return;
        }
        QStringList missing;
        for (const QString &name : expected)
            if (!list->text().contains(name.toHtmlEscaped())) missing << name;
        ok &= check(missing.isEmpty(), "About dialog lists every bundled third-party component",
                    missing.join(QStringLiteral(", ")));
        // Qt is listed with the others, not again under FuseCraft's license.
        auto *license = dialog->findChild<QLabel *>(QStringLiteral("license"));
        ok &= check(license && !license->text().contains(QStringLiteral("Qt")),
                    "About dialog names Qt only in the third-party list",
                    license ? license->text() : QStringLiteral("no license line"));

        // Qt's notices ship with the Mac app and the Windows package; a
        // system Qt (Linux, Homebrew) has the web page instead.
        const bool qtNotices = QFileInfo::exists(app.filePath(QStringLiteral("../Resources/licenses/Qt"))) ||
                               QFileInfo::exists(app.filePath(QStringLiteral("../licenses/Qt")));
        QStringList unresolved;
        for (const auto &component : AboutDialog::thirdPartyComponents()) {
            const bool required = component.name != QStringLiteral("Qt") || qtNotices;
            const QString href = QUrl::fromLocalFile(component.licenseFile).toString().toHtmlEscaped();
            if (component.licenseFile.isEmpty() ? required && !data.isEmpty()
                                                : !QFileInfo::exists(component.licenseFile) ||
                                                  !list->text().contains(href))
                unresolved << component.name;
        }
        ok &= check(unresolved.isEmpty(), "About dialog's License links open the bundled notices",
                    unresolved.join(QStringLiteral(", ")));

        const int collapsed = dialog->height();
        ok &= check(list->isHidden(), "Third-party software starts collapsed");
        details->click();
        toggle->click();
        QApplication::processEvents();
        ok &= check(!list->isHidden() && toggle->arrowType() == Qt::DownArrow &&
                        dialog->height() > collapsed,
                    "Third-party software opens beside Library details and grows the dialog",
                    QStringLiteral("%1 -> %2").arg(collapsed).arg(dialog->height()));
        const QString png = qEnvironmentVariable("FUSECRAFT_SELFTEST_ABOUT_PNG");
        if (!png.isEmpty()) dialog->grab().save(png);
        dialog->reject();
    });
    poll.start(20);
    QTimer::singleShot(10000, &poll, [&] {
        poll.stop();
        if (auto *modal = QApplication::activeModalWidget()) modal->close();
    });
    about->trigger();
    ok &= check(seen, "Help > About FuseCraft opens the About dialog");
    return ok;
}

// Flags added and removed between two flag lists
QStringList flagChange(const QStringList &before, const QStringList &after) {
    QStringList change;
    for (const QString &f : after) {
        if (!before.contains(f)) change << QStringLiteral("+") + f;
    }
    for (const QString &f : before) {
        if (!after.contains(f)) change << QStringLiteral("-") + f;
    }
    return change;
}

// Portable Verilog settings, editing and signal labels shared by the views.
bool checkVerilogProject() {
    QTemporaryDir directory;
    if (!check(directory.isValid(), "Create Verilog project workspace")) return false;
    const QString source = directory.filePath(QStringLiteral("main.sv"));
    VerilogProject project = VerilogProject::defaults(source);
    project.device = QStringLiteral("g22v10");
    project.top = QStringLiteral("counter_top");
    project.sources << QStringLiteral("logic/counter.v");
    project.includeDirectories << QStringLiteral(".") << QStringLiteral("shared headers");
    project.defines.insert(QStringLiteral("WIDTH"), QStringLiteral("4"));
    project.defines.insert(QStringLiteral("EMPTY"), QString());
    project.defines.insert(QStringLiteral("LABEL"), QStringLiteral("a value with spaces"));
    QString error;
    bool ok = check(project.save(source, &error), "Save portable Verilog synthesis settings", error);
    VerilogProject loaded;
    ok &= check(VerilogProject::load(source, &loaded, &error) && loaded.top == project.top &&
                    loaded.device == project.device && loaded.sources == project.sources &&
                    loaded.pinFile == project.pinFile && loaded.includeDirectories == project.includeDirectories &&
                    loaded.defines == project.defines,
                "Read complete Verilog project settings", error);
    ok &= check(loaded.arguments(source).contains(QStringLiteral("LABEL=a value with spaces")) &&
                    loaded.arguments(source).contains(QStringLiteral("EMPTY=")) &&
                    loaded.arguments(source).contains(QStringLiteral("logic/counter.v")) &&
                    !loaded.arguments(source).contains(QStringLiteral("main.sv")),
                "Pass additional sources and definitions as separate compiler arguments");
    loaded.sources.removeAll(QStringLiteral("main.sv"));
    ok &= check(!loaded.validate(source, &error), "Reject a project without its primary source");
    loaded = project;
    loaded.pinFile = QStringLiteral("../outside.pins");
    ok &= check(!loaded.validate(source, &error), "Keep portable pin constraints inside the project");
    loaded = project;
    loaded.defines.insert(QStringLiteral("INVALID$MACRO"), QStringLiteral("1"));
    ok &= check(!loaded.validate(source, &error), "Macro names use preprocessor identifier rules");
    loaded = std::move(project);
    loaded.top = QStringLiteral("counter; exit");
    ok &= check(!loaded.validate(source, &error), "Reject invalid Verilog top module names");
    ErrorCatalog catalog;
    const auto diagnostics = catalog.parseToolOutput(QStringLiteral(
        "logic/my%20module.v:7.4-7.8: ERROR: syntax error\n"
        "defs.vh:3: warning: macro warning\n"), source);
    ok &= check(diagnostics.size() == 2 && diagnostics[0].line == 7 &&
                    diagnostics[0].column == 4 &&
                    diagnostics[0].filePath == directory.filePath(QStringLiteral("logic/my module.v")) &&
                    diagnostics[1].severity == QStringLiteral("Warning"),
                "Shared diagnostics resolve Verilog locations and encoded filenames");
    ok &= check(CuplHighlighter::languageForFile(source) == CuplHighlighter::Language::Verilog &&
                    CuplHighlighter::languageForFile(QStringLiteral("header.vh")) == CuplHighlighter::Language::Verilog &&
                    CuplHighlighter::languageForFile(QStringLiteral("main.synth")) == CuplHighlighter::Language::Pld,
                "Select Verilog and synthesized CUPL editor languages");
    ok &= checkHighlighting("Verilog highlighting respects comments, strings and case", QStringLiteral(
        "module Module(input wire clk); // always\n"
        "`include \"defs.vh\"\n"
        "/* assign\n"
        "endmodule */ always @(posedge clk) count <= 4'b1010;\n"
        "endmodule\n"), CuplHighlighter::Language::Verilog,
        {{0, "module", 0, "keyword"}, {0, "Module", 0, "plain"}, {0, "input", 0, "keyword"},
         {0, "always", 0, "comment"}, {1, "`include", 0, "directive"}, {1, "\"defs.vh\"", 0, "string"},
         {2, "assign", 0, "comment"}, {3, "endmodule", 0, "comment"}, {3, "always", 0, "keyword"},
         {3, "4'b1010", 0, "number"}, {4, "endmodule", 0, "keyword"}}, true);
    const QString synthesized = directory.filePath(QStringLiteral("main.synth"));
    const QString mapped = directory.filePath(QStringLiteral("main.rtlmap"));
    ok &= check(ProjectAccess::writeFile(synthesized,
        "Name main; Device g22v10; PIN 1 = n0; PIN 23 = n1; n1 = n0;\n", &error) &&
        ProjectAccess::writeFile(mapped,
            R"({"device":"g22v10","signals":[{"name":"clk","symbol":"n0","pin":1,"direction":"input","internal":false},{"name":"count[0]","symbol":"n1","pin":23,"direction":"output","internal":false}]})", &error),
        "Write synthesized metadata for waveform labels", error);
    SimDocument simulation;
    ok &= check(simulation.loadSiText(QStringLiteral(
        "Name main; Device g22v10; ORDER: n0, n1; VECTORS: 0 L 1 H\n"),
        directory.filePath(QStringLiteral("main.si")), &error) &&
        simulation.signalsList.size() == 2 &&
        simulation.signalsList[1].displayLabel() == QStringLiteral("count[0]") &&
        simulation.signalsList[1].orderToken() == QStringLiteral("n1") &&
        simulation.isPinOutput(QStringLiteral("n1")) &&
        simulation.displayPinName(QStringLiteral("P23")) == QStringLiteral("count[0]"),
        "Verilog waveform labels retain simulation symbols and pin directions", error);
    ok &= check(!simulation.serializeSi().contains(QStringLiteral("count[0]")) &&
                    simulation.serializeSi().contains(QStringLiteral("n1")),
                "Display aliases never alter saved simulation identifiers");
    NewSimDialog wizard(QStringLiteral("Name main; Device g22v10; PIN 1 = n0; PIN 23 = n1; n1 = n0;\n"),
                        directory.filePath(QStringLiteral("main.si")), nullptr, simulation.signalLabels);
    auto *signalTable = wizard.findChild<QTableWidget *>();
    const auto *clockRole = signalTable ? qobject_cast<QComboBox *>(signalTable->cellWidget(0, 4)) : nullptr;
    ok &= check(signalTable && signalTable->rowCount() == 2 &&
                    signalTable->item(0, 1)->text() == QStringLiteral("clk") &&
                    signalTable->item(1, 1)->text() == QStringLiteral("count[0]") &&
                    clockRole && clockRole->currentIndex() == 1,
                "Simulation wizard displays original Verilog names and recognizes clocks");
    SimDocument wizardVectors;
    ok &= check(wizardVectors.loadSiText(wizard.generatedSiText(), wizard.siFilePath(), &error) &&
                    wizardVectors.allOrderedPins() == QStringList{QStringLiteral("n0"), QStringLiteral("n1")} &&
                    wizardVectors.pinState(0, QStringLiteral("n0")) == QLatin1Char('C'),
                "Verilog wizard labels serialize valid simulation identifiers and clock pulses", error);
    if (signalTable && signalTable->rowCount() == 2) {
        signalTable->item(1, 1)->setText(QStringLiteral("manual_signal"));
        ok &= check(wizard.generatedSiText().contains(QStringLiteral("manual_signal")),
                    "Simulation wizard retains explicit signal-name edits");
    }
    SimDocument physical;
    ok &= check(physical.loadSiText(QStringLiteral(
        "Name main; Device g22v10; ORDER: P1, P23; VECTORS: 0 L 1 H\n"),
        directory.filePath(QStringLiteral("main.si")), &error) &&
        physical.resolvePhysicalPinNames(&error) && physical.allOrderedPins() == QStringList{QStringLiteral("n0"), QStringLiteral("n1")} &&
        physical.pinState(1, QStringLiteral("n1")) == QLatin1Char('H'),
        "Timing simulation resolves physical pins to synthesized port names", error);
    return ok;
}

bool checkVhdlProject() {
    QTemporaryDir directory;
    if (!check(directory.isValid(), "Create VHDL project workspace")) return false;
    const QString source = directory.filePath(QStringLiteral("counter.vhdl"));
    VerilogProject project = VerilogProject::defaults(source);
    project.top = QStringLiteral("counter_top");
    project.device = QStringLiteral("g22v10");
    project.sources << QStringLiteral("logic/helper.vhd");
    project.architecture = QStringLiteral("rtl");
    project.vhdlStandard = QStringLiteral("93");
    project.workLibrary = QStringLiteral("design_work");
    project.generics.insert(QStringLiteral("WIDTH"), QStringLiteral("4"));
    project.generics.insert(QStringLiteral("LABEL"), QStringLiteral("\"four bits\""));
    project.librarySources = {{QStringLiteral("common"), QStringLiteral("packages/types.vhd")},
                              {QStringLiteral("logic_lib"), QStringLiteral("logic/leaf.vhdl")}};
    QString error;
    bool ok = check(project.save(source, &error), "Save portable VHDL synthesis settings", error);
    VerilogProject loaded;
    ok &= check(VerilogProject::load(source, &loaded, &error) && loaded.top == project.top &&
        loaded.sources == project.sources && loaded.architecture == project.architecture &&
        loaded.vhdlStandard == project.vhdlStandard && loaded.workLibrary == project.workLibrary &&
        loaded.generics == project.generics && loaded.librarySources == project.librarySources,
        "Read VHDL standard, architecture, generics and ordered libraries", error);
    QFile settings(VerilogProject::companion(source, QStringLiteral("rtl.json")));
    const bool readable = settings.open(QIODevice::ReadOnly);
    const auto json = QJsonDocument::fromJson(settings.readAll()).object();
    settings.close();
    ok &= check(readable && !json.contains(QStringLiteral("defines")) && !json.contains(QStringLiteral("includeDirectories")),
                "VHDL settings omit Verilog-only options");
    const QStringList expected{QStringLiteral("--top"), QStringLiteral("counter_top"),
        QStringLiteral("--pins"), QStringLiteral("counter.pins"),
        QStringLiteral("--source"), QStringLiteral("logic/helper.vhd"),
        QStringLiteral("--vhdl-standard"), QStringLiteral("93"),
        QStringLiteral("--work-library"), QStringLiteral("design_work"),
        QStringLiteral("--architecture"), QStringLiteral("rtl"),
        QStringLiteral("--generic"), QStringLiteral("LABEL=\"four bits\""),
        QStringLiteral("--generic"), QStringLiteral("WIDTH=4"),
        QStringLiteral("--library-source"), QStringLiteral("common=packages/types.vhd"),
        QStringLiteral("--library-source"), QStringLiteral("logic_lib=logic/leaf.vhdl")};
    ok &= check(loaded.arguments(source) == expected &&
        loaded.inputFiles(source).contains(directory.filePath(QStringLiteral("logic/leaf.vhdl"))),
        "VHDL compiler arguments preserve ordered dependencies and literal generic values");
    loaded.includeDirectories << QStringLiteral("headers");
    ok &= check(!loaded.validate(source, &error), "Reject Verilog include options in VHDL projects");
    loaded = project;
    loaded.sources << QStringLiteral("mixed.v");
    ok &= check(!loaded.validate(source, &error), "Reject mixed-language source lists");
    loaded = project;
    loaded.generics.insert(QStringLiteral("width"), QStringLiteral("8"));
    ok &= check(!loaded.validate(source, &error), "VHDL generic names are case insensitive");
    loaded = project;
    loaded.librarySources[0].path = QStringLiteral("../outside.vhd");
    ok &= check(!loaded.validate(source, &error), "Keep VHDL library sources inside the project");
    loaded = project;
    loaded.vhdlStandard = QStringLiteral("19");
    ok &= check(!loaded.validate(source, &error), "Reject unsupported VHDL standards");
    loaded = project;
    loaded.architecture = QStringLiteral("invalid__name");
    ok &= check(!loaded.validate(source, &error), "Validate VHDL architecture identifiers");
    loaded = std::move(project);
    loaded.generics[QStringLiteral("WIDTH")] = QStringLiteral("4\n8");
    ok &= check(!loaded.validate(source, &error), "Reject multiline VHDL generic values");
    const auto defaults = VerilogProject::defaults(source);
    ok &= check(defaults.vhdlStandard == QStringLiteral("08") && defaults.workLibrary == QStringLiteral("work") &&
        VerilogProject::isDesign(QStringLiteral("main.VHDL")) && VerilogProject::isVhdl(QStringLiteral("main.vhd")),
        "VHDL projects default to 2008 and the work library");
    ErrorCatalog catalog;
    const auto diagnostics = catalog.parseToolOutput(QStringLiteral(
        "logic/my entity.vhd:7:4: missing entity declaration\n"
        "packages/types.vhdl:3:8:warning: declaration hides an earlier declaration\n"
        "literal%20name.vhd:9:2:note: previous declaration\n"), source, QString());
    ok &= check(diagnostics.size() == 3 && diagnostics[0].line == 7 && diagnostics[0].column == 4 &&
        diagnostics[0].filePath == directory.filePath(QStringLiteral("logic/my entity.vhd")) &&
        diagnostics[1].severity == QStringLiteral("Warning") && diagnostics[2].severity == QStringLiteral("Note") &&
        diagnostics[2].filePath == directory.filePath(QStringLiteral("literal%20name.vhd")),
        "GHDL diagnostics retain source paths, columns and severities");
    ok &= check(CuplHighlighter::languageForFile(source) == CuplHighlighter::Language::Vhdl &&
        CuplHighlighter::languageForFile(QStringLiteral("main.VHD")) == CuplHighlighter::Language::Vhdl,
        "Select VHDL highlighting for both source extensions");
    ok &= checkHighlighting("VHDL highlighting respects case, attributes, literals and comments", QStringLiteral(
        "ENTITY counter IS -- process\n"
        "if clk'event and clk = '1' then\n"
        "report \"END \"\"if\"\"\"; value <= X\"FF\" + 16#F_F#;\n"
        "/* process\n"
        "entity */ END; \\entity\\ <= '0';\n"), CuplHighlighter::Language::Vhdl,
        {{0, "ENTITY", 0, "keyword"}, {0, "counter", 0, "plain"}, {0, "process", 0, "comment"},
         {1, "'event", 0, "extension"}, {1, "'1'", 0, "number"},
         {2, "\"END \"\"if\"\"\"", 0, "string"}, {2, "X\"FF\"", 0, "number"}, {2, "16#F_F#", 0, "number"},
         {3, "process", 0, "comment"}, {4, "entity", 0, "comment"}, {4, "END", 0, "keyword"},
         {4, "\\entity\\", 0, "plain"}, {4, "'0'", 0, "number"}}, true);
    const auto palasm = catalog.parseToolOutput(QStringLiteral(
        "decoder.pds:12:5: error: 'C' is not declared\n"
        "decoder.pds:20: warning: the SIMULATION section is not translated\n"), source, QString());
    ok &= check(VerilogProject::isDesign(QStringLiteral("decoder.PDS")) &&
        VerilogProject::isPalasm(QStringLiteral("decoder.pds")) &&
        palasm.size() == 2 && palasm[0].line == 12 && palasm[0].column == 5 &&
        palasm[0].severity == QStringLiteral("Error") && palasm[1].line == 20 &&
        palasm[1].severity == QStringLiteral("Warning") &&
        palasm[0].filePath == directory.filePath(QStringLiteral("decoder.pds")),
        "PALASM sources are designs and their diagnostics name lines and columns");
    QTemporaryDir palasmDir;
    for (const char *name : {"alone.pds", "made.pds", "made.pld"}) {
        QFile file(palasmDir.filePath(QString::fromLatin1(name)));
        ok &= check(file.open(QIODevice::WriteOnly), "Create a PALASM test file");
    }
    ok &= check(!MainWindow::isCompanionOutputExtension(palasmDir.filePath(QStringLiteral("alone.pds"))) &&
        MainWindow::isCompanionOutputExtension(palasmDir.filePath(QStringLiteral("made.pds"))),
        "A .pds is read-only only as the PALASM output of a .pld beside it");
    const auto abel = catalog.parseToolOutput(QStringLiteral(
        "counter.abl:12: error: cnt2 is not declared\n"
        "counter.abl:3: warning: the library statement is ignored\n"), source, QString());
    ok &= check(VerilogProject::isDesign(QStringLiteral("counter.ABL")) &&
        VerilogProject::isAbel(QStringLiteral("counter.abl")) && VerilogProject::isTranslated(QStringLiteral("x.abl")) &&
        VerilogProject::isTranslated(QStringLiteral("x.pds")) && !VerilogProject::isTranslated(QStringLiteral("x.pld")) &&
        !VerilogProject::isSource(QStringLiteral("counter.abl")) &&
        abel.size() == 2 && abel[0].line == 12 && abel[0].severity == QStringLiteral("Error") &&
        abel[1].line == 3 && abel[1].severity == QStringLiteral("Warning") &&
        abel[0].filePath == directory.filePath(QStringLiteral("counter.abl")),
        "ABEL-HDL sources are designs and their diagnostics name lines");
    ok &= check(VerilogProject::cuplText(QStringLiteral("/d/counter.abl")) == QStringLiteral("/d/counter.synth") &&
        VerilogProject::cuplText(QStringLiteral("/d/decoder.pds")) == QStringLiteral("/d/decoder.cupl") &&
        VerilogProject::cuplText(QStringLiteral("/d/top.v")) == QStringLiteral("/d/top.synth") &&
        VerilogProject::cuplText(QStringLiteral("/d/gates.pld")) == QStringLiteral("/d/gates.pld"),
        "The CUPL text of each design kind");
    ok &= check(!MainWindow::isCompanionOutputExtension(palasmDir.filePath(QStringLiteral("alone.abl"))) &&
        MainWindow::isCompanionOutputExtension(palasmDir.filePath(QStringLiteral("alone.synth"))),
        "An .abl source is editable and its .synth translation read-only");
    ok &= check(CuplHighlighter::languageForFile(QStringLiteral("counter.abl")) == CuplHighlighter::Language::Abel &&
        CuplHighlighter::languageForFile(QStringLiteral("COUNTER.ABL")) == CuplHighlighter::Language::Abel &&
        CuplHighlighter::languageForFile(QStringLiteral("decoder.PDS")) == CuplHighlighter::Language::Palasm,
        "Select ABEL-HDL and PALASM highlighting by extension");
    ok &= checkHighlighting("ABEL-HDL highlighting of comments, strings, directives and dot extensions",
        QStringLiteral(
            "MODULE counter \"a comment with module inside\" x\n"     // 0
            "title 'Counter with istype';\n"                          // 1
            "@radix 16; @alternate\n"                                 // 2
            "Declarations\n"                                          // 3
            "clk, q1, q0 pin 1, 14, 15 istype 'reg';\n"               // 4
            "cnt = [q1, q0]; // node in a comment\n"                  // 5
            "equations\n"                                             // 6
            "cnt.clk = clk; q0 := !q0 $ q1 & ^b1 # .X.;\n"            // 7
            "q1.OE = ?en; cnt.fb == 3 -> [.C., 1];\n"                 // 8
            "END counter\n"),                                         // 9
        CuplHighlighter::Language::Abel,
        {
            {0, "MODULE", 0, "header"}, {0, "counter", 0, "plain"},
            {0, "\"a comment with module inside\"", 0, "comment"}, {0, "x", 0, "plain"},
            {1, "title", 0, "header"}, {1, "'Counter with istype'", 0, "string"},
            {2, "@radix", 0, "directive"}, {2, "16", 0, "number"}, {2, "@alternate", 0, "directive"},
            {3, "Declarations", 0, "header"},
            {4, "clk", 0, "plain"}, {4, "pin", 0, "keyword"}, {4, "istype", 0, "keyword"},
            {4, "'reg'", 0, "string"},
            {5, "// node in a comment", 0, "comment"},
            {7, ".clk", 0, "extension"}, {7, ":=", 0, "assign"}, {7, "!", 0, "logic"},
            {7, "$", 0, "logic"}, {7, "&", 0, "logic"}, {7, "^b1", 0, "number"}, {7, "#", 0, "logic"},
            {7, ".X.", 0, "number"},
            {8, ".OE", 0, "extension"}, {8, "?en", 0, "directive"}, {8, ".fb", 0, "extension"},
            {8, "==", 0, "assign"}, {8, "->", 0, "assign"}, {8, ".C.", 0, "number"},
            {9, "END", 0, "header"},
        },
        true);
    ok &= checkHighlighting("PALASM highlighting of the title block, sections and comments",
        QStringLiteral(
            "TITLE    decoder with EQUATIONS in its title\n"         // 0
            "Pattern: p1 ; first\n"                                   // 1
            "CHIP decoder PAL16R4\n"                                  // 2
            "CLK A B /C NC GND /OE Q0 Q1 VCC ; pin list\n"            // 3
            "STRING ab 'A * B'\n"                                     // 4
            "EQUATIONS\n"                                             // 5
            "Q0 := A * /B + C :+: ab ; a comment with IF\n"           // 6
            "DATE.TRST = #b1\n"                                       // 7
            "IF (A) THEN BEGIN Q1 = B END\n"                          // 8
            "SIMULATION\n"                                            // 9
            "SETF A /B TRACE_ON Q0\n"                                 // 10
            "DESCRIPTION\n"                                           // 11
            "Free text with EQUATIONS and PIN\n"),                    // 12
        CuplHighlighter::Language::Palasm,
        {
            {0, "TITLE", 0, "header"}, {0, "EQUATIONS", 0, "plain"},
            {1, "Pattern:", 0, "header"}, {1, "p1", 0, "plain"}, {1, "; first", 0, "comment"},
            {2, "CHIP", 0, "keyword"}, {2, "PAL16R4", 0, "plain"},
            {3, "CLK", 0, "plain"}, {3, "/", 0, "logic"}, {3, "NC", 0, "keyword"},
            {3, "GND", 0, "number"}, {3, "; pin list", 0, "comment"},
            {4, "STRING", 0, "keyword"}, {4, "'A * B'", 0, "string"},
            {5, "EQUATIONS", 0, "keyword"},
            {6, ":=", 0, "assign"}, {6, "*", 0, "logic"}, {6, "+", 0, "logic"}, {6, ":+:", 0, "logic"},
            {6, "; a comment with IF", 0, "comment"},
            {7, "DATE", 0, "plain"}, {7, ".TRST", 0, "extension"}, {7, "#b1", 0, "number"},
            {8, "IF", 0, "keyword"}, {8, "THEN", 0, "keyword"}, {8, "BEGIN", 0, "keyword"},
            {8, "END", 0, "keyword"},
            {9, "SIMULATION", 0, "keyword"},
            {10, "SETF", 0, "keyword"}, {10, "TRACE_ON", 0, "keyword"}, {10, "Q0", 0, "plain"},
            {11, "DESCRIPTION", 0, "keyword"},
            {12, "Free text with EQUATIONS and PIN", 0, "comment"},
        },
        true);
    // GALasm sources share .pld with CUPL; their first line names the GAL.
    QTemporaryDir galasmDir;
    const QString galasmPath = galasmDir.filePath(QStringLiteral("chip.pld"));
    const QString cuplPath = galasmDir.filePath(QStringLiteral("gates.PLD"));
    const auto writeGalasmTest = [](const QString &path, const QByteArray &text) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(text) == text.size();
    };
    ok &= check(writeGalasmTest(galasmPath, "; leading comment\r\nGAL16V8 ; the GAL\r\nSIG\r\n") &&
        writeGalasmTest(cuplPath, "/* GAL16V8 */\nName gates; Device g16v8;\n"), "Create the GALasm test files");
    const auto galasm = catalog.parseToolOutput(QStringLiteral(
        "chip.pld:7:6: error: 'X' is not the name of a pin\n"
        "chip.pld:3: warning: the signature has characters that a CUPL header cannot hold\n"),
        galasmPath, QString());
    ok &= check(VerilogProject::isGalasm(galasmPath) && VerilogProject::isTranslated(galasmPath) &&
        VerilogProject::isDesign(galasmPath) && !VerilogProject::isGalasm(cuplPath) &&
        !VerilogProject::isTranslated(cuplPath) &&
        VerilogProject::translatedLanguage(galasmPath) == QStringLiteral("GALasm") &&
        VerilogProject::cuplText(galasmPath) == galasmDir.filePath(QStringLiteral("chip.cupl")) &&
        VerilogProject::cuplText(cuplPath) == cuplPath &&
        !VerilogProject::isGalasmText("GAL16V8A\n") && !VerilogProject::isGalasmText("GAL16V8 Name x;\n") &&
        VerilogProject::isGalasmText("\xEF\xBB\xBFgal22v10\nX\n") &&
        galasm.size() == 2 && galasm[0].line == 7 && galasm[0].column == 6 &&
        galasm[0].severity == QStringLiteral("Error") && galasm[1].line == 3 &&
        galasm[1].severity == QStringLiteral("Warning") && galasm[0].filePath == galasmPath,
        "GALasm .pld sources are told from CUPL by their first line and their diagnostics name lines");
    ok &= check(CuplHighlighter::languageForFile(galasmPath) == CuplHighlighter::Language::Galasm &&
        CuplHighlighter::languageForFile(cuplPath) == CuplHighlighter::Language::Pld,
        "Select GALasm highlighting for a .pld file that starts with the GAL");
    ok &= checkHighlighting("GALasm highlighting of the GAL, signature, suffixes and DESCRIPTION",
        QStringLiteral(
            "; a comment\n"                                           // 0
            "GAL22V10\n"                                              // 1
            "Sig; not\n"                                              // 2
            "Clock A /B NC GND ; pins\n"                              // 3
            "Q.R = A * /B + Q\n"                                      // 4
            "Q.E = A & !B # A\n"                                      // 5
            "AR = VCC\n"                                              // 6
            "DESCRIPTION\n"                                           // 7
            "Free text with Q.R = A\n"),                              // 8
        CuplHighlighter::Language::Galasm,
        {
            {0, "; a comment", 0, "comment"}, {1, "GAL22V10", 0, "header"},
            {2, "Sig; not", 0, "string"},
            {3, "Clock", 0, "plain"}, {3, "/", 0, "logic"}, {3, "NC", 0, "keyword"},
            {3, "GND", 0, "number"}, {3, "; pins", 0, "comment"},
            {4, ".R", 0, "extension"}, {4, "=", 0, "assign"}, {4, "*", 0, "logic"},
            {4, "+", 0, "logic"}, {5, ".E", 0, "extension"}, {5, "&", 0, "logic"},
            {5, "!", 0, "logic"}, {5, "#", 0, "logic"},
            {6, "AR", 0, "keyword"}, {6, "VCC", 0, "number"},
            {7, "DESCRIPTION", 0, "keyword"},
            {8, "Free text with Q.R = A", 0, "comment"},
        },
        true);
    return ok;
}

// Options > Compiler Options and Simulator Options: every box gives the
// flag that does what its label says, the defaults never program the
// security fuse, and the options of LinCUPL are not read.
bool checkCompilerOptions() {
    bool ok = true;

    // what each box must do, written down independently of the dialog's table
    struct Expect {
        const char *key;
        const char *flag;
        const char *labelWord;
    };
    const QList<Expect> expect = {
        {"secureDevice", "-g", "Secure device"},
        {"deactivateUnusedOr", "-d", "Deactivate unused OR"},
        {"simulate", "-s", "Simulate"},
        {"oneHot", "-o", "One-hot"},
        {"jedecNameIsPldName", "-n", "named after the design file"},
        {"bestPolarity", "-kb", "polarity"},
        {"demorgan", "-kd", "DeMorgan"},
        {"keepXor", "-kx", "XOR"},
        {"shareTerms", "-ks", "sharing"},
        {"noSharing", "-r", "Never share"},
        {"jedec", "-j", "JEDEC"},
        {"hlFile", "-i", "HL"},
        {"asciiHex", "-h", "ASCII-hex"},
        {"edif", "-t", "EDIF"},
        {"palasm", "-c", "PALASM"},
        {"abel", "-za", "ABEL-HDL"},
        {"pla", "-b", "PLA"},
        {"pdif", "-p", "PDIF"},
        {"expandedMacro", "-e", "macros"},
        {"list", "-l", "Listing"},
        {"absolute", "-a", "Absolute"},
        {"equations", "-x", "Equations"},
        {"fusePlot", "-f", "Fuse plot"},
    };

    const QStringList defaultFlags = CompilerOptions{}.buildFlagArgs(false);
    ok &= check(defaultFlags == QStringList({QStringLiteral("-m1"), QStringLiteral("-j"), QStringLiteral("-l"),
                                             QStringLiteral("-a"), QStringLiteral("-x")}) &&
                    !defaultFlags.contains(QStringLiteral("-g")),
                "Default compiler flags are -m1 -j -l -a -x, without -g",
                defaultFlags.join(QLatin1Char(' ')));

    {
        CompilerOptionsDialog dlg(CompilerOptions{}, nullptr);
        QStringList names;
        for (QCheckBox *cb : dlg.findChildren<QCheckBox *>()) names << cb->objectName();
        QStringList expectedNames;
        for (const Expect &e : expect) expectedNames << QLatin1String(e.key);
        names.sort();
        expectedNames.sort();
        ok &= check(names == expectedNames, "Every compiler option box is one of the checked ones",
                    names.join(QLatin1Char(' ')));

        QCheckBox *secure = dlg.findChild<QCheckBox *>(QStringLiteral("secureDevice"));
        ok &= check(secure && !secure->isChecked() && secure->text().contains(QStringLiteral("security fuse")),
                    "Secure Device is off by default and names the security fuse",
                    secure ? secure->text() : QString());
    }

    QStringList wrong;
    for (const Expect &e : expect) {
        CompilerOptionsDialog dlg(CompilerOptions{}, nullptr);
        QCheckBox *cb = dlg.findChild<QCheckBox *>(QLatin1String(e.key));
        if (!cb) {
            wrong << QLatin1String(e.key) + QStringLiteral(" missing");
            continue;
        }
        const QStringList before = dlg.options().buildFlagArgs(false);
        const bool wasOn = cb->isChecked();
        cb->setChecked(!wasOn);
        const QStringList change = flagChange(before, dlg.options().buildFlagArgs(false));
        const QString want = (wasOn ? QStringLiteral("-") : QStringLiteral("+")) + QLatin1String(e.flag);
        if (change != QStringList{want} || !cb->text().contains(QLatin1String(e.labelWord)) ||
            !cb->toolTip().contains(QStringLiteral("cupl ") + QLatin1String(e.flag) + QStringLiteral("<"))) {
            wrong << QStringLiteral("%1 \"%2\": %3").arg(QLatin1String(e.key), cb->text(),
                                                         change.join(QLatin1Char(' ')));
        }
    }
    ok &= check(wrong.isEmpty(), "Each compiler option box adds exactly its own flag",
                wrong.join(QStringLiteral("; ")));

    {
        CompilerOptionsDialog dlg(CompilerOptions{}, nullptr);
        QStringList levels;
        for (int level = 0; level <= 4; ++level) {
            if (auto *r = dlg.findChild<QRadioButton *>(QStringLiteral("minimization%1").arg(level))) {
                r->setChecked(true);
                levels << dlg.options().buildFlagArgs(false).first();
            }
        }
        ok &= check(levels == QStringList({QStringLiteral("-m0"), QStringLiteral("-m1"), QStringLiteral("-m2"),
                                           QStringLiteral("-m3"), QStringLiteral("-m4")}),
                    "Minimization buttons give -m0 .. -m4", levels.join(QLatin1Char(' ')));

        auto *kb = dlg.findChild<QCheckBox *>(QStringLiteral("bestPolarity"));
        auto *kd = dlg.findChild<QCheckBox *>(QStringLiteral("demorgan"));
        kb->setChecked(true);
        kd->setChecked(true);
        const QStringList flags = dlg.options().buildFlagArgs(false);
        ok &= check(!kb->isChecked() && flags.contains(QStringLiteral("-kd")) && !flags.contains(QStringLiteral("-kb")),
                    "Best polarity and DeMorgan exclude each other", flags.join(QLatin1Char(' ')));
    }

    {
        CompilerOptions o;
        o.secureDevice = true;
        o.fusePlot = true;
        o.list = false;
        o.pla = true;
        const QStringList flags = o.buildFlagArgs(true);
        ok &= check(!flags.contains(QStringLiteral("-g")) && !flags.contains(QStringLiteral("-j")) &&
                        !flags.contains(QStringLiteral("-f")) && flags.contains(QStringLiteral("-b")) &&
                        flags.contains(QStringLiteral("-a")) && flags.contains(QStringLiteral("-l")) &&
                        flags.contains(QStringLiteral("-x")),
                    "Virtual device: no download flags, always -a -l -x", flags.join(QLatin1Char(' ')));
    }

    // the groups "compiler" and "simulator" of LinCUPL are not read: the
    // options start at their defaults
    {
        QSettings s;
        s.remove(QStringLiteral("compilerFlags"));
        s.setValue(QStringLiteral("compiler/gatesFile"), true);
        s.setValue(QStringLiteral("compiler/minimizationLevel"), 3);
        s.setValue(QStringLiteral("compiler/plaFile"), true);
        s.sync();
        CompilerOptions o;
        o.loadFromSettings();
        ok &= check(!o.secureDevice && o.buildFlagArgs(false) == defaultFlags,
                    "Settings of LinCUPL's compiler options are not read", o.buildFlagArgs(false).join(QLatin1Char(' ')));
        s.remove(QStringLiteral("compiler"));

        CompilerOptions secure;
        secure.secureDevice = true;
        secure.saveToSettings();
        CompilerOptions reloaded;
        reloaded.loadFromSettings();
        ok &= check(reloaded.secureDevice && reloaded.buildFlagArgs(false).contains(QStringLiteral("-g")),
                    "Secure Device is saved and read back");
        s.remove(QStringLiteral("compilerFlags"));
    }

    // simulator
    {
        ok &= check(SimulatorOptions{}.buildFlagArgs(false) == QStringList{QStringLiteral("-l")},
                    "Default simulator flags are -l",
                    SimulatorOptions{}.buildFlagArgs(false).join(QLatin1Char(' ')));
        SimulatorOptionsDialog dlg(SimulatorOptions{}, nullptr);
        QStringList wrongSim;
        const QList<QPair<QString, QString>> simExpect = {
            {QStringLiteral("writeListing"), QStringLiteral("-l")},
            {QStringLiteral("appendVectorsToJedec"), QStringLiteral("-j")},
            {QStringLiteral("usePldFilename"), QStringLiteral("-n")},
            {QStringLiteral("autoOpenLinSim"), QString()},
        };
        for (const auto &e : simExpect) {
            auto *cb = dlg.findChild<QCheckBox *>(e.first);
            if (!cb) {
                wrongSim << e.first + QStringLiteral(" missing");
                continue;
            }
            const QStringList before = dlg.options().buildFlagArgs(false);
            const bool wasOn = cb->isChecked();
            cb->setChecked(!wasOn);
            const QStringList change = flagChange(before, dlg.options().buildFlagArgs(false));
            const QStringList want = e.second.isEmpty()
                ? QStringList{}
                : QStringList{(wasOn ? QStringLiteral("-") : QStringLiteral("+")) + e.second};
            if (change != want) wrongSim << e.first + QStringLiteral(": ") + change.join(QLatin1Char(' '));
            cb->setChecked(wasOn);
        }
        ok &= check(wrongSim.isEmpty() && dlg.findChildren<QCheckBox *>().size() == simExpect.size(),
                    "Each simulator option box adds exactly its own flag", wrongSim.join(QStringLiteral("; ")));

        QSettings s;
        s.remove(QStringLiteral("simulatorFlags"));
        s.setValue(QStringLiteral("simulator/listingFile"), false);
        s.setValue(QStringLiteral("simulator/usePldFilename"), true);
        SimulatorOptions o;
        o.loadFromSettings();
        ok &= check(o.buildFlagArgs(false) == QStringList{QStringLiteral("-l")},
                    "Settings of LinCUPL's simulator options are not read",
                    o.buildFlagArgs(false).join(QLatin1Char(' ')));
        s.remove(QStringLiteral("simulator"));
        s.remove(QStringLiteral("simulatorFlags"));
    }

    const QString pngDir = qEnvironmentVariable("FUSECRAFT_SELFTEST_OPTIONS_PNG");
    if (!pngDir.isEmpty()) {
        QDir().mkpath(pngDir);
        CompilerOptionsDialog dlg(CompilerOptions{}, nullptr);
        dlg.grab().save(QDir(pngDir).filePath(QStringLiteral("compiler-options.png")));
        SimulatorOptionsDialog sim(SimulatorOptions{}, nullptr);
        sim.grab().save(QDir(pngDir).filePath(QStringLiteral("simulator-options.png")));
    }
    return ok;
}

// The startup offer of the Terminal commands: the shell's PATH is read
// after a marker line, and the commands count as available only when an
// executable cupl is in one of its directories.
bool checkCommandLineTools() {
    using CommandLineTools::State;
    bool ok = true;
    ok &= check(CommandLineTools::parseShellPath(QStringLiteral(
                    "Last login: today\n__FUSECRAFT_PATH__\n/usr/bin:/bin::/Users/x/.local/bin\n"))
                    == QStringList({QStringLiteral("/usr/bin"), QStringLiteral("/bin"),
                                    QStringLiteral("/Users/x/.local/bin")}),
                "Read the shell's PATH after the marker line");
    ok &= check(CommandLineTools::parseShellPath(QStringLiteral("/usr/bin:/bin\n")).isEmpty(),
                "Without the marker line the shell's PATH is unknown");

#ifdef Q_OS_UNIX
    QTemporaryDir root;
    const QString home = root.filePath(QStringLiteral("home"));
    const QString app = root.filePath(QStringLiteral("FuseCraft.app/Contents/MacOS"));
    const QString other = root.filePath(QStringLiteral("other"));
    QDir().mkpath(app);
    QDir().mkpath(other);
    QFile program(QDir(app).filePath(QStringLiteral("cupl")));
    ok &= check(program.open(QIODevice::WriteOnly) && program.write("#!/bin/sh\n") > 0,
                "Write a stand-in for the app's cupl");
    program.close();
    program.setPermissions(program.permissions() | QFileDevice::ExeOwner);
    const QStringList path{QStringLiteral("/nonexistent"), other, QStringLiteral("relative")};
    ok &= check(CommandLineTools::stateFor(path, home) == State::NotInstalled,
                "No cupl anywhere: offer the installer");
    const QString folder = CommandLineTools::defaultFolder(home);
    QDir().mkpath(folder);
    QFile::link(program.fileName(), QDir(folder).filePath(QStringLiteral("cupl")));
    ok &= check(CommandLineTools::stateFor(path, home) == State::NotOnPath,
                "Linked in ~/.local/bin, which is not on PATH");
    ok &= check(CommandLineTools::stateFor(QStringList(path) << folder, home) == State::Available,
                "Linked in a folder on PATH");
    QFile::remove(QDir(folder).filePath(QStringLiteral("cupl")));
    QFile::link(QDir(other).filePath(QStringLiteral("moved")), QDir(folder).filePath(QStringLiteral("cupl")));
    ok &= check(CommandLineTools::stateFor(QStringList(path) << folder, home) == State::NotInstalled,
                "A link to a moved app does not count");
    QFile::copy(program.fileName(), QDir(other).filePath(QStringLiteral("cupl")));
    ok &= check(CommandLineTools::stateFor(path, home) == State::Available,
                "Any executable cupl on PATH counts");

    using CommandLineTools::PackageState;
    const QString package = root.filePath(QStringLiteral("usr/local/fusecraft"));
    const QString legacy = root.filePath(QStringLiteral("usr/local/lincupl"));
    ok &= check(CommandLineTools::packageRoot() == QStringLiteral("/usr/local/fusecraft") &&
                    CommandLineTools::legacyPackageRoot() == QStringLiteral("/usr/local/lincupl"),
                "The package installs under /usr/local/fusecraft, before 3.0 /usr/local/lincupl");
    ok &= check(CommandLineTools::packageState(package, QStringLiteral("2.1.0")) == PackageState::NotInstalled,
                "No package installed");
    ok &= check(CommandLineTools::packageState(package, legacy, QStringLiteral("3.0.0")) == PackageState::NotInstalled,
                "No package installed, also not before 3.0");
    // A package from before 3.0 under /usr/local/lincupl, even one with the
    // marker of this version, is outdated: the update is offered.
    QDir().mkpath(QDir(legacy).filePath(QStringLiteral("bin")));
    QDir().mkpath(QDir(legacy).filePath(QStringLiteral("version")));
    QFile::copy(program.fileName(), QDir(legacy).filePath(QStringLiteral("bin/cupl")));
    QFile legacyMarker(QDir(legacy).filePath(QStringLiteral("version/3.0.0")));
    ok &= check(legacyMarker.open(QIODevice::WriteOnly), "Write a version marker under /usr/local/lincupl");
    legacyMarker.close();
    ok &= check(CommandLineTools::packageState(package, legacy, QStringLiteral("3.0.0")) == PackageState::OtherVersion,
                "A package under /usr/local/lincupl is of another version");
    QDir().mkpath(QDir(package).filePath(QStringLiteral("bin")));
    QFile::copy(program.fileName(), QDir(package).filePath(QStringLiteral("bin/cupl")));
    ok &= check(CommandLineTools::packageState(package, QStringLiteral("2.1.0")) == PackageState::OtherVersion,
                "A package without a version marker is not this version");
    QDir().mkpath(QDir(package).filePath(QStringLiteral("version")));
    QFile marker(QDir(package).filePath(QStringLiteral("version/2.0.0")));
    ok &= check(marker.open(QIODevice::WriteOnly), "Write a version marker");
    marker.close();
    ok &= check(CommandLineTools::packageState(package, QStringLiteral("2.1.0")) == PackageState::OtherVersion,
                "The package of another version");
    ok &= check(CommandLineTools::packageState(package, QStringLiteral("2.0.0")) == PackageState::Current,
                "The package of this version");
    ok &= check(CommandLineTools::packageState(package, legacy, QStringLiteral("2.0.0")) == PackageState::Current,
                "The package of this version, with an old one left under /usr/local/lincupl");
    ok &= check(CommandLineTools::packageState(package, legacy, QStringLiteral("3.0.0")) == PackageState::OtherVersion,
                "The package of another version, whatever /usr/local/lincupl holds");
    ok &= check(CommandLineTools::packageDownloadUrl(QStringLiteral("2.0.0"))
                    == QStringLiteral("https://github.com/reinauer/FuseCraft/releases/tag/v2.0.0"),
                "Download page of the matching release");
#endif
    return ok;
}

} // namespace

// Writes a File > New Project design with the IDE, compiles it as the
// project and expects its JEDEC file.
bool checkNewProjectCompiles(MainWindow &win, const QString &folder, const NewDesignSpec &spec) {
    const QString name = QStringLiteral("%1_%2").arg(NewDesignDialog::sourceSuffix(spec.language), spec.device);
    const QString path = QDir(folder).filePath(name + QLatin1Char('.') + NewDesignDialog::sourceSuffix(spec.language));
    NewDesignSpec named = spec;
    named.name = name;
    const QString desc = QStringLiteral("New Project %1 template compiles for %2")
                             .arg(NewDesignDialog::languageName(spec.language), spec.device);
    QString error;
    if (!win.createNewProject(named, path, &error)) {
        return check(false, desc.toUtf8().constData(), error);
    }
    win.startCompile();
    const bool done = win.waitForActiveProcess(120000);
    const bool ok = done && win.lastRunSucceeded() &&
                    QFileInfo::exists(QDir(folder).filePath(name + QStringLiteral(".jed")));
    const QByteArray text = desc.toUtf8();
    const bool result = check(ok, text.constData(),
                              win.buildLogText().right(1200) + QStringLiteral("\n--- source ---\n") +
                                  NewDesignDialog::generateTemplate(named));
    win.closeProject();
    return result;
}

// Compiles `text` (a CUPL design named by its Name field) with cupl -jxm1
// in folder; returns the fuse map it wrote, or an empty path. extra runs
// one more program on it (machfitr with another part).
QString compileFuseMap(const QString &folder, const QString &file, const QString &text,
                       const QString &library, const QStringList &extra = QStringList()) {
    QDir().mkpath(folder);
    QFile source(QDir(folder).filePath(file));
    if (!source.open(QIODevice::WriteOnly) || source.write(text.toUtf8()) < 0) return QString();
    source.close();
    auto runTool = [&](const QString &tool, const QStringList &args) {
        QProcess p;
        p.setWorkingDirectory(folder);
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("LIBCUPL"), library);
        p.setProcessEnvironment(env);
        p.setProcessChannelMode(QProcess::MergedChannels);
        p.start(ToolPaths::findExecutable(tool), args);
        return p.waitForFinished(120000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
    };
    if (!runTool(QStringLiteral("cupl"), {QStringLiteral("-jxm1"), QStringLiteral("-u"), library, file})) return QString();
    if (!extra.isEmpty() && !runTool(extra.first(), extra.mid(1))) return QString();
    static const QRegularExpression nameField(QStringLiteral("(?im)^\\s*Name\\s+(\\w+)"));
    const QString name = nameField.match(text).captured(1);
    for (const QString &entry : QDir(folder).entryList(QDir::Files)) {
        const QFileInfo info(entry);
        const QString suffix = info.suffix().toLower();
        if (info.completeBaseName().compare(name, Qt::CaseInsensitive) == 0 &&
            (suffix == QStringLiteral("jed") || suffix == QStringLiteral("pof")))
            return QDir(folder).filePath(entry);
    }
    return QString();
}

// Waits for the job of a File > New Project from JED/POF report window.
bool waitForRecovery(RecoverReportDialog *dialog, int timeoutMs = 300000) {
    if (!dialog || !dialog->job()) return false;
    RecoverJob *job = dialog->job();
    if (job->isRunning()) {
        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(job, &RecoverJob::finished, &loop, &QEventLoop::quit);
        timer.start(timeoutMs);
        loop.exec();
    }
    QApplication::processEvents();
    return !job->isRunning();
}

// File > New Project from JED/POF on a fuse map compiled from `text`: the
// project files exist, its source opens as the project and the validation
// passes.
bool checkRecoveredProject(MainWindow &win, const QString &folder, const QString &label,
                           const QString &file, const QString &text, const QString &library,
                           const QStringList &projectFiles, const QString &device = QString()) {
    const QString work = QDir(folder).filePath(label + QStringLiteral(" src"));
    const QString map = compileFuseMap(work, file, text, library);
    const QByteArray desc = QStringLiteral("New Project from JED/POF: %1 project validates").arg(label).toUtf8();
    if (map.isEmpty()) return check(false, desc.constData(), QStringLiteral("cupl wrote no fuse map"));
    RecoverRequest request;
    request.fuseMap = map;
    request.folder = RecoverJob::defaultFolder(map);
    request.device = device;
    RecoverReportDialog *dialog = win.startRecoverProject(request);
    const bool done = waitForRecovery(dialog);
    const RecoverResult result = dialog->job()->result();
    QStringList missing;
    for (const QString &name : projectFiles)
        if (!QFileInfo::exists(QDir(request.folder).filePath(name))) missing << name;
    QFile manifest(QDir(request.folder).filePath(QStringLiteral("project.json")));
    const QJsonObject recorded = manifest.open(QIODevice::ReadOnly)
        ? QJsonDocument::fromJson(manifest.readAll()).object() : QJsonObject();
    CodeEditor *editor = win.currentEditor();
    const bool ok = done && result.outcome == RecoverResult::Outcome::Project && missing.isEmpty() &&
                    result.validation.startsWith(QStringLiteral("PASS:")) &&
                    recorded.value(QStringLiteral("validation")).toString() == result.validation &&
                    QFileInfo::exists(QDir(request.folder).filePath(QStringLiteral("validate.log"))) &&
                    editor && QFileInfo(editor->filePath()) == QFileInfo(result.source) &&
                    QFileInfo(win.projectPath()) == QFileInfo(result.source) &&
                    dialog->reportText().contains(QStringLiteral("PASS")) &&
                    (device.isEmpty() || recorded.value(QStringLiteral("decoder")).toString() == device);
    const bool passed = check(ok, desc.constData(),
                              QStringLiteral("outcome %1, missing [%2], validation '%3', error '%4', editor '%5'\n%6")
                                  .arg(int(result.outcome)).arg(missing.join(QLatin1Char(' ')), result.validation,
                                       result.error, editor ? editor->filePath() : QString(), dialog->reportText()));
    dialog->close();
    win.closeProject();
    return passed;
}

bool checkRecoverProjects(MainWindow &win, const QString &examplesDir, const QString &library) {
    bool ok = true;
    QTemporaryDir temp;
    // A folder with a space, as in "My Designs".
    const QString folder = QDir(temp.path()).filePath(QStringLiteral("fuse maps"));
    QDir().mkpath(folder);

    // The default folder is <name>-recovered beside the map, then
    // <name>-recovered-2 when that has files; a file or a folder with files
    // is refused.
    const QString map = QDir(folder).filePath(QStringLiteral("board.jed"));
    const QString first = QDir(folder).filePath(QStringLiteral("board-recovered"));
    QDir().mkpath(first);
    const bool emptyOk = RecoverJob::defaultFolder(map) == first && RecoverJob::folderProblem(first).isEmpty();
    QFile marker(QDir(first).filePath(QStringLiteral("keep.txt")));
    if (marker.open(QIODevice::WriteOnly)) marker.close();
    ok &= check(emptyOk && !RecoverJob::folderProblem(first).isEmpty() &&
                    !RecoverJob::folderProblem(marker.fileName()).isEmpty() &&
                    RecoverJob::defaultFolder(map) == QDir(folder).filePath(QStringLiteral("board-recovered-2")),
                "New Project from JED/POF picks a new or empty folder beside the map");
    {
        RecoverRequest initial;
        initial.fuseMap = QDir(folder).filePath(QStringLiteral("other.pof"));
        RecoverProjectDialog dialog(&win.deviceLibrary(), initial, &win);
        const RecoverRequest r = dialog.request();
        ok &= check(r.folder == QDir(folder).filePath(QStringLiteral("other-recovered")) && r.validate &&
                        r.device.isEmpty() && dialog.findChild<QLineEdit *>(QStringLiteral("RecoverDevice")),
                    "New Project from JED/POF dialog proposes the folder and validates by default", r.folder);
    }

    // A GAL: a CUPL project with test vectors.
    QFile barrel(QDir(examplesDir).filePath(QStringLiteral("BARREL22.PLD")));
    if (barrel.open(QIODevice::ReadOnly)) {
        ok &= checkRecoveredProject(win, folder, QStringLiteral("g22v10"), QStringLiteral("BARREL22.PLD"),
                                    QString::fromUtf8(barrel.readAll()), library,
                                    {QStringLiteral("recovered.pld"), QStringLiteral("recovered.si"),
                                     QStringLiteral("original.jed"), QStringLiteral("project.json"),
                                     QStringLiteral("validate.py"), QStringLiteral("recovered.jed")});
    } else {
        ok &= check(false, "BARREL22.PLD for New Project from JED/POF");
    }

    static const char header[] = "Name %1; Partno 00; Date 01/01/26; Revision 01; Designer test; "
                                 "Company FuseCraft; Assembly none; Location none;\nDevice %2;\n";
    // A PAL map without a header needs its device: jedsim's message, then
    // the project with -d.
    if (!ToolPaths::findExecutable(QStringLiteral("csim")).isEmpty()) {
        const QString work = QDir(folder).filePath(QStringLiteral("pal src"));
        const QString pal = compileFuseMap(work, QStringLiteral("pal.pld"),
            QString::fromLatin1(header).arg(QStringLiteral("pal"), QStringLiteral("p16l8")) +
                QStringLiteral("pin 2 = a; pin 3 = b; pin 4 = c; pin 17 = y; pin 18 = z;\n"
                               "y = a & b # !c;\nz = a $ c;\n"), library);
        QFile in(pal);
        QByteArray stripped;
        if (in.open(QIODevice::ReadOnly)) {
            for (const QByteArray &line : in.readAll().split('\n'))
                if (!line.startsWith("Device") && !line.startsWith("N DEVICE")) stripped += line + '\n';
        }
        const QString headerless = QDir(work).filePath(QStringLiteral("headerless.jed"));
        QFile out(headerless);
        if (out.open(QIODevice::WriteOnly)) out.write(stripped);
        out.close();
        RecoverRequest request;
        request.fuseMap = headerless;
        request.folder = RecoverJob::defaultFolder(headerless);
        RecoverReportDialog *dialog = win.startRecoverProject(request);
        const bool done = waitForRecovery(dialog);
        auto *retry = dialog->findChild<QPushButton *>(QStringLiteral("RecoverRetry"));
        const RecoverResult result = dialog->job()->result();
        ok &= check(!pal.isEmpty() && done && result.outcome == RecoverResult::Outcome::Failed &&
                        result.error.contains(QStringLiteral("jedsim")) && retry && retry->isVisible() &&
                        dialog->reportText().contains(QStringLiteral("choose the device")) &&
                        !QFileInfo::exists(request.folder),
                    "New Project from JED/POF shows jedsim's error for a PAL map without a device",
                    result.error + QLatin1Char('\n') + dialog->reportText());
        dialog->close();
        // The same map read as a p16l8.
        RecoverRequest named = request;
        named.fuseMap = headerless;
        named.device = QStringLiteral("p16l8");
        named.folder = RecoverJob::defaultFolder(named.fuseMap);
        RecoverReportDialog *again = win.startRecoverProject(named);
        const bool againDone = waitForRecovery(again);
        const RecoverResult second = again->job()->result();
        ok &= check(againDone && second.outcome == RecoverResult::Outcome::Project &&
                        second.validation.startsWith(QStringLiteral("PASS:")) &&
                        second.manifest.value(QStringLiteral("decoder")).toString() == QStringLiteral("p16l8"),
                    "New Project from JED/POF reads a PAL map as the chosen device",
                    second.validation + second.error);
        again->close();
        win.closeProject();
        // Cancel stops the job at once.
        named.folder = RecoverJob::defaultFolder(named.fuseMap);
        RecoverReportDialog *stopped = win.startRecoverProject(named);
        auto *cancel = stopped->findChild<QPushButton *>(QStringLiteral("RecoverCancel"));
        if (cancel && cancel->isVisible()) cancel->click();
        QApplication::processEvents();
        ok &= check(cancel && !stopped->job()->isRunning() &&
                        stopped->job()->result().outcome == RecoverResult::Outcome::Cancelled &&
                        stopped->reportText().contains(QStringLiteral("Cancelled")),
                    "Cancel stops New Project from JED/POF", stopped->reportText());
        stopped->close();
    }

    // An ATF1502 (fit1502) and, if max7fit is there, a MAX 7000 design.
    static const char logic[] = "pin = a; pin = b; pin = c; pin = clk;\npin = y; pin = z; pin = q;\n"
                                "y = a $ b $ c;\nz = (a # b) & (b # c);\nq.d = a & !q; q.ck = clk;\n";
    const QStringList cuplFiles = {QStringLiteral("recovered.pld"), QStringLiteral("original.jed"),
                                   QStringLiteral("project.json"), QStringLiteral("recovered.jed")};
    if (!ToolPaths::findExecutable(QStringLiteral("fit1502")).isEmpty()) {
        ok &= checkRecoveredProject(win, folder, QStringLiteral("f1502"), QStringLiteral("cpld.pld"),
                                    QString::fromLatin1(header).arg(QStringLiteral("cpld"), QStringLiteral("f1502plcc44")) +
                                        QString::fromLatin1(logic), library, cuplFiles);
    }
    if (!ToolPaths::findExecutable(QStringLiteral("max7fit")).isEmpty()) {
        ok &= checkRecoveredProject(win, folder, QStringLiteral("epm7032s"), QStringLiteral("max.pld"),
                                    QString::fromLatin1(header).arg(QStringLiteral("max"), QStringLiteral("epm7032splcc44")) +
                                        QString::fromLatin1(logic), library,
                                    {QStringLiteral("recovered.pld"), QStringLiteral("original.pof"),
                                     QStringLiteral("project.json"), QStringLiteral("recovered.pof")});
    }

    // A MAX 7000 part without a CUPL entry (max7fit -p fits the EPM7512AE):
    // a Quartus II project. Without Quartus its validation is INCONCLUSIVE.
    if (!ToolPaths::findExecutable(QStringLiteral("max7fit")).isEmpty()) {
        const QString work = QDir(folder).filePath(QStringLiteral("quartus src"));
        const QString pof = compileFuseMap(work, QStringLiteral("big.pld"),
            QString::fromLatin1(header).arg(QStringLiteral("big"), QStringLiteral("epm7128aetqfp144")) +
                QString::fromLatin1(logic), library,
            {QStringLiteral("max7fit"), QStringLiteral("big.pla"), QStringLiteral("-p"), QStringLiteral("EPM7512AETC144"),
             QStringLiteral("-o"), QStringLiteral("big.pof")});
        const QByteArray saved = qgetenv("FUSECRAFT_QUARTUS");
        const bool hadSetting = qEnvironmentVariableIsSet("FUSECRAFT_QUARTUS");
        qputenv("FUSECRAFT_QUARTUS", QDir(work).filePath(QStringLiteral("no-quartus")).toLocal8Bit());
        RecoverRequest request;
        request.fuseMap = pof;
        request.folder = RecoverJob::defaultFolder(pof);
        RecoverReportDialog *dialog = win.startRecoverProject(request);
        const bool done = waitForRecovery(dialog);
        if (hadSetting) qputenv("FUSECRAFT_QUARTUS", saved);
        else qunsetenv("FUSECRAFT_QUARTUS");
        const RecoverResult result = dialog->job()->result();
        bool files = true;
        for (const char *name : {"recovered.vhd", "recovered.qsf", "recovered.qpf", "project.json", "validate.log"})
            files = files && QFileInfo::exists(QDir(request.folder).filePath(QString::fromLatin1(name)));
        ok &= check(!pof.isEmpty() && done && result.outcome == RecoverResult::Outcome::Project && files &&
                        result.manifest.value(QStringLiteral("toolchain")).toString() == QStringLiteral("quartus") &&
                        result.validationStatus == RecoverJob::Inconclusive &&
                        result.validation.startsWith(QStringLiteral("INCONCLUSIVE: Quartus not available: quartus_sh")),
                    "New Project from JED/POF writes a Quartus II project for an EPM7512AE",
                    result.validation + result.error + QLatin1Char('\n') + dialog->reportText());
        dialog->close();
        win.closeProject();
    }

    // A part without a project target: the LC4032ZC in the 56-ball BGA,
    // which has no CUPL entry. The report offers HDL; Export Verilog writes
    // it into the folder and opens it.
    if (!ToolPaths::findExecutable(QStringLiteral("machfitr")).isEmpty()) {
        const QString work = QDir(folder).filePath(QStringLiteral("bga src"));
        const QString bga = compileFuseMap(work, QStringLiteral("small.pld"),
            QString::fromLatin1(header).arg(QStringLiteral("small"), QStringLiteral("lc4032zc-tq48")) +
                QString::fromLatin1(logic), library,
            {QStringLiteral("machfitr"), QStringLiteral("small.pla"), QStringLiteral("-dev"), QStringLiteral("LC4032ZC-M56")});
        RecoverRequest request;
        request.fuseMap = bga;
        request.folder = QDir(folder).filePath(QStringLiteral("bga recovered"));
        RecoverReportDialog *dialog = win.startRecoverProject(request);
        bool done = waitForRecovery(dialog);
        auto *verilog = dialog->findChild<QPushButton *>(QStringLiteral("RecoverExportVerilog"));
        const RecoverResult refused = dialog->job()->result();
        const bool offered = !bga.isEmpty() && done && refused.outcome == RecoverResult::Outcome::Refused &&
                             verilog && verilog->isVisible() && refused.error.contains(QStringLiteral("no CUPL device entry")) &&
                             dialog->reportText().contains(QStringLiteral("no CUPL device entry"));
        ok &= check(offered, "New Project from JED/POF offers HDL for a map without a project target",
                    refused.error + QLatin1Char('\n') + dialog->reportText());
        if (offered) {
            verilog->click();
            done = waitForRecovery(dialog);
            const RecoverResult hdl = dialog->job()->result();
            QFile written(hdl.source);
            const bool read = written.open(QIODevice::ReadOnly);
            CodeEditor *editor = win.currentEditor();
            ok &= check(done && hdl.outcome == RecoverResult::Outcome::Hdl && read &&
                            written.readAll().contains("module") &&
                            QFileInfo(hdl.source).absolutePath() == QFileInfo(request.folder).absoluteFilePath() &&
                            editor && QFileInfo(editor->filePath()) == QFileInfo(hdl.source),
                        "Export Verilog writes the HDL into the folder and opens it",
                        hdl.source + hdl.error);
        }
        dialog->close();
    }
    return ok;
}

// Waits until an Export Fuse Map As dialog has listed the formats or
// written the file.
bool waitForExport(ExportFuseMapDialog *dialog, int timeoutMs = 120000) {
    QElapsedTimer clock;
    clock.start();
    while (dialog && dialog->isBusy() && clock.elapsed() < timeoutMs) {
        QEventLoop loop;
        QTimer::singleShot(50, &loop, &QEventLoop::quit);
        QObject::connect(dialog, &ExportFuseMapDialog::formatsListed, &loop, &QEventLoop::quit);
        QObject::connect(dialog, &ExportFuseMapDialog::exportFinished, &loop, &QEventLoop::quit);
        loop.exec();
    }
    QApplication::processEvents();
    return dialog && !dialog->isBusy();
}

QString readText(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

// File > Export Fuse Map As on maps compiled here from hand-written
// designs: only the formats jedsim --formats accepts are offered; CUPL and
// Verilog are written and open in the editor; a refused format writes
// nothing and shows jedsim's reason; a PAL map without a header exports
// once its device is chosen.
bool checkExportFuseMap(MainWindow &win, const QString &library) {
    bool ok = true;
    const QList<FuseMapFormat> parsed = FuseMapFormat::parse(QStringLiteral(
        "text\tyes\r\npalasm\tno\tno PALASM for this device\nabel --profile=portable\tyes\nfuture\tyes\n"));
    // In the order of the list: same-device and HDL formats first.
    ok &= check(parsed.size() == 4 && parsed[1].label == QStringLiteral("palasm") && !parsed[1].supported &&
                    parsed[1].reason == QStringLiteral("no PALASM for this device") &&
                    parsed[0].arguments() == QStringList{QStringLiteral("--format=abel"), QStringLiteral("--profile=portable")} &&
                    parsed[0].extension() == QStringLiteral("abl") && parsed[2].label == QStringLiteral("text") &&
                    parsed[3].title() == QStringLiteral("future") && parsed[3].fileName(QStringLiteral("x")) == QStringLiteral("x.txt"),
                "Export Fuse Map As reads the list of jedsim --formats");

    QTemporaryDir temp;
    const QString folder = QDir(temp.path()).filePath(QStringLiteral("export maps"));
    static const char header[] = "Name %1; Partno 00; Date 01/01/26; Revision 01; Designer test; "
                                 "Company FuseCraft; Assembly none; Location none;\nDevice %2;\n";
    const QString map = compileFuseMap(folder, QStringLiteral("gal.pld"),
        QString::fromLatin1(header).arg(QStringLiteral("gal"), QStringLiteral("g22v10")) +
            QStringLiteral("pin 1 = clk; pin 2 = a; pin 3 = b; pin 4 = c;\npin 14 = y; pin 15 = q; pin 16 = t;\n"
                           "y = a & b # !c;\nq.d = a $ q;\nt.d = !t & b;\n"), library);
    if (map.isEmpty()) return check(false, "Export Fuse Map As: cupl compiles the GAL22V10 design");

    ExportFuseMapDialog *dialog = win.startExportFuseMap(map);
    bool done = waitForExport(dialog);
    const QStringList offered = dialog->offeredFormats();
    auto *open = dialog->findChild<QCheckBox *>(QStringLiteral("ExportOpen"));
    auto *run = dialog->findChild<QPushButton *>(QStringLiteral("ExportRun"));
    auto *format = dialog->findChild<QComboBox *>(QStringLiteral("ExportFormat"));
    ok &= check(done && open && run && format && offered.contains(QStringLiteral("cupl")) &&
                    offered.contains(QStringLiteral("verilog")) && offered.contains(QStringLiteral("palasm")) &&
                    !offered.contains(QStringLiteral("vhdl --profile=native")) &&
                    dialog->reportText().contains(QStringLiteral("no native HDL profile for g22v10")),
                "Export Fuse Map As offers only the formats jedsim can write for the map",
                offered.join(QLatin1Char(',')) + QLatin1Char('\n') + dialog->reportText());
    if (!done || !open || !run || !format) {
        dialog->close();
        return false;
    }
    open->setChecked(true);

    // CUPL: the proposed file keeps gal.pld, the design the map came from.
    dialog->selectFormat(QStringLiteral("cupl"));
    const QString cuplPath = QDir(folder).filePath(QStringLiteral("gal-recovered.pld"));
    const bool proposed = QFileInfo(dialog->outputPath()) == QFileInfo(cuplPath);
    run->click();
    done = waitForExport(dialog);
    const QString cupl = readText(cuplPath);
    CodeEditor *editor = win.currentEditor();
    const QString rebuilt = compileFuseMap(QDir(folder).filePath(QStringLiteral("cupl back")), QStringLiteral("back.pld"),
                                           cupl, library);
    ok &= check(proposed && done && QFileInfo(dialog->writtenFile()) == QFileInfo(cuplPath) &&
                    cupl.contains(QStringLiteral("g22v10"), Qt::CaseInsensitive) && cupl.contains(QStringLiteral("q.d")) &&
                    !rebuilt.isEmpty() && editor && QFileInfo(editor->filePath()) == QFileInfo(cuplPath) &&
                    readText(QDir(folder).filePath(QStringLiteral("gal.pld"))).contains(QStringLiteral("t.d = !t & b")),
                "Export Fuse Map As writes CUPL that compiles and opens it in the editor",
                dialog->outputPath() + QLatin1Char('\n') + dialog->statusText() + QLatin1Char('\n') +
                    dialog->reportText() + QLatin1Char('\n') + cupl);

    // Verilog: the proposed name follows the format.
    dialog->selectFormat(QStringLiteral("verilog"));
    const QString verilogPath = QDir(folder).filePath(QStringLiteral("gal.v"));
    const bool followed = QFileInfo(dialog->outputPath()) == QFileInfo(verilogPath);
    run->click();
    done = waitForExport(dialog);
    const QString verilog = readText(verilogPath);
    editor = win.currentEditor();
    ok &= check(followed && done && QFileInfo(dialog->writtenFile()) == QFileInfo(verilogPath) && verilog.contains(QStringLiteral("module recovered")) &&
                    editor && QFileInfo(editor->filePath()) == QFileInfo(verilogPath) &&
                    dialog->statusText().contains(QStringLiteral("Exported")),
                "Export Fuse Map As writes Verilog and opens it in the editor",
                dialog->outputPath() + QLatin1Char('\n') + dialog->statusText() + QLatin1Char('\n') + verilog.left(400));

    // An editor with unsaved changes to the file keeps them.
    if (editor) {
        editor->insertPlainText(QStringLiteral("// edited\n"));
        dialog->exportAs(QStringLiteral("verilog"), verilogPath);
        done = waitForExport(dialog);
        ok &= check(done && dialog->writtenFile().isEmpty() && dialog->reportText().contains(QStringLiteral("unsaved changes")) &&
                        !readText(verilogPath).contains(QStringLiteral("// edited")) &&
                        editor->toPlainText().contains(QStringLiteral("// edited")),
                    "Export Fuse Map As leaves a file with unsaved changes in the editor alone", dialog->reportText());
        editor->document()->undo();
        editor->document()->setModified(false);
    }

    // A format jedsim refuses for the map: its reason, and no file.
    const QString refusedPath = QDir(folder).filePath(QStringLiteral("gal-ise.vhd"));
    dialog->exportAs(QStringLiteral("vhdl --profile=native"), refusedPath);
    done = waitForExport(dialog);
    ok &= check(done && dialog->writtenFile().isEmpty() && !QFileInfo::exists(refusedPath) &&
                    dialog->statusText().contains(QStringLiteral("refused")) &&
                    dialog->reportText().contains(QStringLiteral("no native HDL profile for g22v10")),
                "Export Fuse Map As shows jedsim's refusal of a format and writes nothing",
                dialog->statusText() + QLatin1Char('\n') + dialog->reportText());
    dialog->close();

    // A PAL map without a header: no format until the device is chosen;
    // jedsim's warnings are shown.
    const QString pal = compileFuseMap(QDir(folder).filePath(QStringLiteral("pal src")), QStringLiteral("pal.pld"),
        QString::fromLatin1(header).arg(QStringLiteral("pal"), QStringLiteral("p16l8")) +
            QStringLiteral("pin 2 = a; pin 3 = b; pin 4 = c; pin 17 = y; pin 18 = z;\ny = a & b # !c;\nz = a $ c;\n"),
        library);
    QByteArray stripped;
    for (const QByteArray &line : readText(pal).toUtf8().split('\n'))
        if (!line.startsWith("Device") && !line.startsWith("N DEVICE")) stripped += line + '\n';
    const QString headerless = QDir(folder).filePath(QStringLiteral("headerless.jed"));
    QFile out(headerless);
    if (out.open(QIODevice::WriteOnly)) out.write(stripped);
    out.close();
    ExportFuseMapDialog *palDialog = win.startExportFuseMap(headerless);
    done = waitForExport(palDialog);
    ok &= check(!pal.isEmpty() && done && palDialog->offeredFormats().isEmpty() &&
                    palDialog->reportText().contains(QStringLiteral("PAL maps require a device name")) &&
                    palDialog->reportText().contains(QStringLiteral("choose the device")),
                "Export Fuse Map As shows why a PAL map without a device has no format", palDialog->reportText());
    auto *device = palDialog->findChild<QLineEdit *>(QStringLiteral("ExportDevice"));
    if (device) device->setText(QStringLiteral("p16l8"));
    done = waitForExport(palDialog);
    const bool listed = done && palDialog->offeredFormats().contains(QStringLiteral("palasm")) &&
                        palDialog->selectFormat(QStringLiteral("opal"));
    const QString opalPath = QDir(folder).filePath(QStringLiteral("headerless.eqn"));
    if (listed) {
        palDialog->setOutputPath(opalPath);
        palDialog->exportAs(QStringLiteral("opal"), opalPath);
        done = waitForExport(palDialog);
    }
    ok &= check(device && listed && done && QFileInfo(palDialog->writtenFile()) == QFileInfo(opalPath) && !readText(opalPath).isEmpty() &&
                    palDialog->reportText().contains(QStringLiteral("checksum")),
                "Export Fuse Map As reads a PAL map as the chosen device and shows jedsim's warnings",
                palDialog->offeredFormats().join(QLatin1Char(',')) + QLatin1Char('\n') + palDialog->statusText() +
                    QLatin1Char('\n') + palDialog->reportText());
    palDialog->close();
    return ok;
}

// The pins of a File > New Project dialog for `device` with `outputs`
// outputs, numbered by the dialog.
NewDesignSpec newProjectDefaults(DeviceLibrary &library, const QString &device, int outputs) {
    NewDesignDialog dialog(&library, QDir::tempPath());
    auto *deviceEdit = dialog.findChild<QLineEdit *>(QStringLiteral("NewProjectDevice"));
    auto *outputCount = dialog.findChild<QSpinBox *>(QStringLiteral("NewProjectOutputs"));
    if (!deviceEdit || !outputCount) return NewDesignSpec();
    outputCount->setValue(outputs);
    deviceEdit->setText(device);
    return dialog.spec();
}

// The default numbers are distinct package pins of the device that can be
// inputs and outputs, never power, ground or reserved pins.
bool checkDefaultPins(DeviceLibrary &library, const NewDesignSpec &spec, const QList<int> &power) {
    const DeviceInfo device = library.findDevice(spec.device);
    QHash<int, unsigned> roles;
    for (const DevicePin &p : device.pinRoles) roles.insert(p.pin, p.roles);
    QSet<int> seen;
    QStringList numbers[2];
    bool ok = device.isValid() && !spec.inputs.isEmpty() && !spec.outputs.isEmpty();
    auto take = [&](const NewPinEntry &e, unsigned role) {
        numbers[role == DevicePinOutput] << e.pinNumber;
        bool numeric = false;
        const int pin = e.pinNumber.toInt(&numeric);
        ok &= numeric && !seen.contains(pin) && !power.contains(pin) &&
              (roles.value(pin) & role) && !(roles.value(pin) & DevicePinReserved);
        seen.insert(pin);
    };
    for (const NewPinEntry &e : spec.inputs) take(e, DevicePinInput);
    for (const NewPinEntry &e : spec.outputs) take(e, DevicePinOutput);
    const QByteArray desc = QStringLiteral("New Project numbers the pins of %1 from its pin roles (in %2, out %3)")
                                .arg(spec.device, numbers[0].join(QLatin1Char(',')),
                                     numbers[1].join(QLatin1Char(',')))
                                .toUtf8();
    return check(ok, desc.constData());
}

// A number the user typed stays when the device or the counts change; the
// others are numbered anew. Pins the device lacks are left without number.
bool checkNewProjectPinEdits(DeviceLibrary &library) {
    NewDesignDialog dialog(&library, QDir::tempPath());
    auto *deviceEdit = dialog.findChild<QLineEdit *>(QStringLiteral("NewProjectDevice"));
    auto *inputCount = dialog.findChild<QSpinBox *>(QStringLiteral("NewProjectInputs"));
    auto *table = dialog.findChild<QTableWidget *>(QStringLiteral("NewProjectPinTable"));
    if (!check(deviceEdit && inputCount && table, "New Project dialog has its device and pin table")) {
        return false;
    }
    deviceEdit->setText(QStringLiteral("g22v10"));
    const QString g22v10Input = dialog.spec().inputs.value(1).pinNumber;
    table->item(0, 1)->setText(QStringLiteral("5"));
    deviceEdit->setText(QStringLiteral("g16v8a"));
    NewDesignSpec s = dialog.spec();
    const NewDesignSpec fresh = newProjectDefaults(library, QStringLiteral("g16v8a"), 1);
    bool ok = check(s.inputs.size() == 2 && s.inputs[0].pinNumber == QStringLiteral("5") &&
                        !s.inputs[1].pinNumber.isEmpty() && s.inputs[1].pinNumber != QStringLiteral("5") &&
                        s.outputs.size() == 1 && s.outputs[0].pinNumber == fresh.outputs.value(0).pinNumber &&
                        !s.outputs[0].pinNumber.isEmpty(),
                    "A pin number typed in New Project survives a change of device",
                    QStringLiteral("g22v10 in1 %1; g16v8a %2, %3 -> %4")
                        .arg(g22v10Input, s.inputs.value(0).pinNumber, s.inputs.value(1).pinNumber,
                             s.outputs.value(0).pinNumber));
    inputCount->setValue(3);
    s = dialog.spec();
    ok &= check(s.inputs.size() == 3 && s.inputs[0].pinNumber == QStringLiteral("5") &&
                    !s.inputs[2].pinNumber.isEmpty() && s.inputs[2].pinNumber != QStringLiteral("5"),
                "A pin number typed in New Project survives a change of the pin count");
    inputCount->setValue(30);
    s = dialog.spec();
    s.language = NewDesignLanguage::Palasm;
    const QStringList missing = NewDesignDialog::unnumberedPins(s);
    ok &= check(s.inputs.size() == 30 && s.inputs[29].pinNumber.isEmpty() && !missing.isEmpty() &&
                    !missing.contains(QStringLiteral("in0")),
                "New Project leaves pins the device lacks without a number", missing.join(QStringLiteral(", ")));
    return ok;
}

// The design of each language declares the pins of the dialog: the CUPL
// text is that of the PLD wizard, byte for byte.
bool checkNewProjectTemplates() {
    NewDesignSpec spec;
    spec.name = QStringLiteral("Wiz Gates");
    spec.date = QStringLiteral("12/16/2026");
    spec.device = QStringLiteral("g22v10");
    spec.inputs = {{QStringLiteral("2"), QStringLiteral("a"), false, QStringLiteral("Input A")},
                   {QStringLiteral("3"), QStringLiteral("b"), true, QString()}};
    spec.outputs = {{QStringLiteral("23"), QStringLiteral("y"), false, QStringLiteral("AND Output")},
                    {QStringLiteral("22"), QStringLiteral("z"), true, QString()}};
    spec.pinnodes = {{QString(), QStringLiteral("t"), false, QString()}};
    const QString golden = QStringLiteral(
        "Name     Wiz Gates ;\n"
        "PartNo   00 ;\n"
        "Date     12/16/2026 ;\n"
        "Revision 01 ;\n"
        "Designer Engineer ;\n"
        "Company  FuseCraft ;\n"
        "Assembly None ;\n"
        "Location None ;\n"
        "Device   g22v10 ;\n"
        "\n"
        "/* *************** INPUT PINS *********************/\n"
        "PIN 2        = a ; /* Input A */\n"
        "PIN 3        = !b ;\n"
        "\n"
        "/* *************** OUTPUT PINS ********************/\n"
        "PIN 23       = y ; /* AND Output */\n"
        "PIN 22       = !z ;\n"
        "\n"
        "/* *************** PINNODES ***********************/\n"
        "PINNODE      = t ;\n"
        "\n"
        "/* *************** LOGIC EQUATIONS ****************/\n"
        "y = a & b ;\n"
        "z = 'b'0 ;\n");
    bool ok = check(NewDesignDialog::generatePldTemplate(spec) == golden &&
                        NewDesignDialog::generateTemplate(spec) == golden,
                    "New Project CUPL template is the PLD wizard's text", NewDesignDialog::generateTemplate(spec));

    spec.language = NewDesignLanguage::Verilog;
    const QString verilog = NewDesignDialog::generateTemplate(spec);
    const QString pins = NewDesignDialog::generatePinConstraints(spec);
    ok &= check(verilog.contains(QStringLiteral("module Wiz_Gates (")) &&
                    verilog.contains(QStringLiteral("input  wire b,")) &&
                    verilog.contains(QStringLiteral("assign y = a & ~b;")) &&
                    verilog.contains(QStringLiteral("assign z = 1'b1;")) &&
                    verilog.contains(QStringLiteral("// Designer Engineer")) &&
                    pins.contains(QStringLiteral("\na : 2\nb : 3\ny : 23\nz : 22\n")),
                "New Project Verilog module and pin constraints", verilog + pins);
    spec.language = NewDesignLanguage::Vhdl;
    const QString vhdl = NewDesignDialog::generateTemplate(spec);
    ok &= check(vhdl.contains(QStringLiteral("entity Wiz_Gates is")) &&
                    vhdl.contains(QStringLiteral("y : out std_logic;")) &&
                    vhdl.contains(QStringLiteral("y <= a and not b;")) &&
                    vhdl.contains(QStringLiteral("z <= '1';")) &&
                    vhdl.contains(QStringLiteral("-- Company  FuseCraft")),
                "New Project VHDL entity", vhdl);
    spec.language = NewDesignLanguage::Abel;
    const QString abel = NewDesignDialog::generateTemplate(spec);
    ok &= check(abel.startsWith(QStringLiteral("module Wiz_Gates\ntitle 'Wiz Gates'\n")) &&
                    abel.contains(QStringLiteral("device 'g22v10';")) &&
                    abel.contains(QStringLiteral("!b pin 3;")) &&
                    abel.contains(QStringLiteral("t node istype 'com';")) &&
                    abel.contains(QStringLiteral("y = a & b;")) && abel.contains(QStringLiteral("z = 0;")),
                "New Project ABEL-HDL module", abel);
    spec.language = NewDesignLanguage::Palasm;
    const QString palasm = NewDesignDialog::generateTemplate(spec);
    ok &= check(palasm.contains(QStringLiteral("CHIP Wiz_Gates g22v10")) &&
                    palasm.contains(QStringLiteral("AUTHOR   Engineer")) &&
                    palasm.contains(QStringLiteral("; Assembly None")) &&
                    palasm.contains(QStringLiteral("PIN 3 /b")) &&
                    palasm.contains(QStringLiteral("y = a * b")) && palasm.contains(QStringLiteral("z = GND")),
                "New Project PALASM design", palasm);

    // Every language but CUPL and ABEL-HDL needs a number on each pin.
    NewDesignSpec unnumbered = spec;
    unnumbered.inputs[0].pinNumber.clear();
    unnumbered.pinnodes[0].pinNumber.clear();
    QStringList missing[5];
    const NewDesignLanguage languages[5] = {NewDesignLanguage::Cupl, NewDesignLanguage::Verilog,
                                            NewDesignLanguage::Vhdl, NewDesignLanguage::Abel,
                                            NewDesignLanguage::Palasm};
    for (int i = 0; i < 5; ++i) {
        unnumbered.language = languages[i];
        missing[i] = NewDesignDialog::unnumberedPins(unnumbered);
    }
    const QStringList a{QStringLiteral("a")};
    ok &= check(missing[0].isEmpty() && missing[1] == a && missing[2] == a && missing[3].isEmpty() &&
                    missing[4] == (QStringList{QStringLiteral("a"), QStringLiteral("t")}),
                "New Project asks for pin numbers only where the language needs them");
    NewDesignSpec odd;
    odd.name = QStringLiteral("4bit__count-");
    odd.language = NewDesignLanguage::Vhdl;
    const QString vhdlName = NewDesignDialog::moduleName(odd);
    odd.language = NewDesignLanguage::Verilog;
    ok &= check(vhdlName == QStringLiteral("d4bit_count") &&
                    NewDesignDialog::moduleName(odd) == QStringLiteral("d_4bit__count_"),
                "New Project makes the design name a module or entity name", vhdlName);

    // The dialog: the language is chosen on the page of the device and pins.
    // Without a device library it cannot know the pins and numbers none.
    NewDesignDialog dialog(nullptr, QDir::tempPath());
    auto *language = dialog.findChild<QComboBox *>(QStringLiteral("NewProjectLanguage"));
    auto *preview = dialog.findChild<QPlainTextEdit *>(QStringLiteral("NewProjectPreview"));
    auto *pinText = dialog.findChild<QPlainTextEdit *>(QStringLiteral("NewProjectPins"));
    auto *file = dialog.findChild<QLineEdit *>(QStringLiteral("NewProjectFile"));
    ok &= check(language && preview && pinText && file && language->count() == 5 &&
                    !pinText->isVisibleTo(&dialog) &&
                    preview->toPlainText() == NewDesignDialog::generatePldTemplate(dialog.spec()),
                "New Project dialog starts with a CUPL design");
    if (language && preview && pinText && file) {
        file->setText(QDir(QDir::tempPath()).filePath(QStringLiteral("gates.pld")));
        language->setCurrentIndex(language->findText(QStringLiteral("VHDL")));
        ok &= check(dialog.spec().language == NewDesignLanguage::Vhdl &&
                        preview->toPlainText().contains(QStringLiteral("entity NewDesign is")) &&
                        pinText->isVisibleTo(&dialog) && pinText->toPlainText().contains(QStringLiteral("# in0 : (choose a package pin)")) &&
                        file->text().endsWith(QStringLiteral("/gates.vhd")),
                    "Choosing VHDL previews an entity and its pin constraints", file->text());
        language->setCurrentIndex(language->findText(QStringLiteral("ABEL-HDL")));
        ok &= check(preview->toPlainText().startsWith(QStringLiteral("module NewDesign")) &&
                        !pinText->isVisibleTo(&dialog) && file->text().endsWith(QStringLiteral("/gates.abl")),
                    "Choosing ABEL-HDL previews a module", file->text());
    }
    return ok;
}

// App Review guideline 2.4.5: in the App Sandbox the current directory is
// the app's private container.  File dialogs start in the folder last
// chosen or the home folder, never there, and a file named in a dialog
// field without the Save panel is confirmed in the Save panel instead of
// being written relative to the current directory.
bool checkSaveLocations(const QString &workspace) {
    bool ok = true;
    const QDir work(workspace);
    work.mkpath(QStringLiteral("cwd"));
    work.mkpath(QStringLiteral("chosen"));
    const QString cwd = work.filePath(QStringLiteral("cwd"));
    const QString chosen = work.filePath(QStringLiteral("chosen"));
    const QString previous = QDir::currentPath();
    QDir::setCurrent(cwd);
    const auto canonical = [](const QString &path) { return QFileInfo(path).canonicalFilePath(); };
    QSettings().remove(QStringLiteral("dialogs/lastFolder"));
    const QString home = ProjectAccess::homeFolder();
    ok &= check(!ProjectAccess::enabled() && home == QDir::cleanPath(QDir::homePath()) &&
                    ProjectAccess::startFolder() == home &&
                    ProjectAccess::startFolder(QStringLiteral("cwd")) == home &&
                    ProjectAccess::startPath(QStringLiteral("counter.pld")) ==
                        QDir(home).filePath(QStringLiteral("counter.pld")) &&
                    ProjectAccess::startPath(QDir(chosen).filePath(QStringLiteral("x.pld"))) ==
                        QDir::cleanPath(QDir(chosen).filePath(QStringLiteral("x.pld"))),
                "File dialogs start in the home folder, not in the current directory",
                ProjectAccess::startPath(QStringLiteral("counter.pld")));
    ProjectAccess::rememberFolder(QDir(chosen).filePath(QStringLiteral("new.pld")));
    ok &= check(ProjectAccess::startFolder() == QDir::cleanPath(chosen) &&
                    ProjectAccess::saveLocation(nullptr, QStringLiteral("Save"), QDir(chosen).filePath(QStringLiteral("typed.pld")),
                                                QString(), QString(), QString()) ==
                        QDir::cleanPath(QDir(chosen).filePath(QStringLiteral("typed.pld"))),
                "File dialogs start in the folder last chosen; a full path typed outside the sandbox is used as is");
    ok &= check(!RecoverJob::folderProblem(QStringLiteral("recovered")).isEmpty(),
                "New Project from JED/POF refuses a folder relative to the current directory");

    // The next file dialog: the folder and file it suggests, then answered
    // with `answer` (cancelled when empty).
    struct Panel {
        bool seen = false;
        QString folder;
        QString file;
    };
    const auto answerPanel = [](QFileDialog *dialog, Panel &panel, const QString &answer) {
        panel.seen = true;
        panel.folder = dialog->directory().absolutePath();
        panel.file = dialog->selectedFiles().value(0);
        if (answer.isEmpty()) {
            dialog->reject();
            return;
        }
        dialog->selectFile(answer);
        static_cast<QDialog *>(dialog)->accept(); // QFileDialog::accept() is protected
    };

    {
        // New Project with a bare name typed in its File field.
        MainWindow window;
        QAction *newProject = nullptr;
        for (QAction *action : window.findChildren<QAction *>())
            if (action->text() == QStringLiteral("&New Project...")) newProject = action;
        Panel panel;
        QString unexpected;
        bool filled = false;
        const QString target = QDir(chosen).filePath(QStringLiteral("counter.pld"));
        QTimer poll;
        poll.setInterval(20);
        QObject::connect(&poll, &QTimer::timeout, [&] {
            QWidget *modal = QApplication::activeModalWidget();
            if (auto *design = qobject_cast<NewDesignDialog *>(modal); design && !filled) {
                filled = true;
                if (auto *file = design->findChild<QLineEdit *>(QStringLiteral("NewProjectFile")))
                    file->setText(QStringLiteral("counter.pld"));
                design->accept();
            } else if (auto *files = qobject_cast<QFileDialog *>(modal); files && !panel.seen) {
                answerPanel(files, panel, target);
            } else if (modal && modal != design && !qobject_cast<QFileDialog *>(modal)) {
                unexpected += modal->windowTitle() + QLatin1Char(' ');
                modal->close();
            }
        });
        poll.start();
        if (newProject) newProject->trigger();
        poll.stop();
        ok &= check(newProject && filled && panel.seen && canonical(panel.folder) == canonical(chosen) &&
                        QFileInfo(panel.file).fileName() == QStringLiteral("counter.pld") &&
                        QFileInfo(target).isFile() &&
                        !QFileInfo::exists(QDir(cwd).filePath(QStringLiteral("counter.pld"))),
                    "New Project confirms a typed file name in the Save panel, not the current directory",
                    panel.folder + QLatin1Char('\n') + panel.file + QLatin1Char('\n') + unexpected);
    }

    {
        // Create Macro in Library for an unsaved design: its library file
        // is placed with the Save panel.
        MainWindow window;
        QAction *emptyPld = nullptr;
        QAction *createMacro = nullptr;
        for (QAction *action : window.findChildren<QAction *>()) {
            if (action->text() == QStringLiteral("New &Empty PLD")) emptyPld = action;
            if (action->text() == QStringLiteral("&Create Macro in Library...")) createMacro = action;
        }
        if (emptyPld) emptyPld->trigger();
        Panel panel;
        QString unexpected;
        QString suggestedLibrary;
        bool clicked = false;
        const QString library = QDir(chosen).filePath(QStringLiteral("macros.m"));
        QTimer poll;
        poll.setInterval(20);
        QObject::connect(&poll, &QTimer::timeout, [&] {
            QWidget *modal = QApplication::activeModalWidget();
            if (auto *macro = qobject_cast<MacroDialog *>(modal); macro && !clicked) {
                clicked = true;
                for (auto *edit : macro->findChildren<QLineEdit *>())
                    if (edit->text().endsWith(QStringLiteral("macros.m"))) suggestedLibrary = edit->text();
                // Queued: a timer does not fire again inside its own slot,
                // and OK opens the Save panel's event loop.
                if (auto *buttons = macro->findChild<QDialogButtonBox *>())
                    QMetaObject::invokeMethod(buttons->button(QDialogButtonBox::Ok), "click", Qt::QueuedConnection);
                else
                    macro->reject();
            } else if (macro && panel.seen) {
                macro->reject(); // still open after the Save panel: the library was not written
            } else if (auto *files = qobject_cast<QFileDialog *>(modal); files && !panel.seen) {
                answerPanel(files, panel, library);
            } else if (modal && !qobject_cast<MacroDialog *>(modal) && !qobject_cast<QFileDialog *>(modal)) {
                unexpected += modal->windowTitle() + QLatin1Char(':') +
                              (qobject_cast<QMessageBox *>(modal) ? qobject_cast<QMessageBox *>(modal)->text() : QString()) +
                              QLatin1Char(' ');
                modal->close();
            }
        });
        poll.start();
        if (createMacro && window.currentEditor()) createMacro->trigger();
        poll.stop();
        QFile written(library);
        ok &= check(emptyPld && createMacro && suggestedLibrary == QStringLiteral("macros.m") && panel.seen &&
                        canonical(panel.folder) == canonical(chosen) && written.open(QIODevice::ReadOnly) &&
                        written.readAll().contains("$MACRO MyMacro") &&
                        !QFileInfo::exists(QDir(cwd).filePath(QStringLiteral("macros.m"))),
                    "Create Macro in Library places an unsaved design's library with the Save panel",
                    suggestedLibrary + QLatin1Char('\n') + panel.folder + QLatin1Char('\n') + unexpected);
    }

    QDir::setCurrent(previous);
    return ok;
}

// Run > Waveform Editor, File > Open of a .wo and "Show the waveforms after
// simulating" open the design's waveforms in a window of the application;
// the window's Open Design in Editor comes back to the main window.  The
// design (sim, its .pld) has just been simulated.
bool checkWaveformEditor(MainWindow &win, const QString &sim, const QString &pld) {
    bool ok = true;
    const auto flushDeletes = [] {
        QApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    };
    const QList<WaveformWindow *> before = WaveformWindow::windows();
    auto *show = win.findChild<QAction *>(QStringLiteral("ShowWaveforms"));
    const QString wo = win.designWaveformFile();
    ok &= check(show && show->shortcut() == QKeySequence(Qt::Key_F12) &&
                    wo.endsWith(QStringLiteral(".wo"), Qt::CaseInsensitive),
                "Run > Waveform Editor (F12) takes the design's .wo file", wo);
    if (!show || wo.isEmpty()) return false;
    show->trigger();
    QPointer<WaveformWindow> w = WaveformWindow::windowFor(wo);
    ok &= check(w && w->isVisible() && WaveformWindow::windows().size() == before.size() + 1 &&
                    w->document().loadedFromWo && !w->document().vectors.isEmpty(),
                "Run > Waveform Editor shows the simulated waveforms in a window of the application");
    if (!w) return false;

    // The open window is reused and takes up the new simulation.
    w->document().header.name = QStringLiteral("stale");
    win.simulatorOptions().showWaveformsAfterSimulating = true;
    win.openFile(sim, true);
    win.startSimulate(false);
    const bool simulated = win.waitForActiveProcess(15000) && win.lastRunSucceeded();
    QApplication::processEvents();
    win.simulatorOptions().showWaveformsAfterSimulating = false;
    ok &= check(simulated && WaveformWindow::windowFor(wo) == w &&
                    WaveformWindow::windows().size() == before.size() + 1 &&
                    w->document().header.name != QStringLiteral("stale"),
                "Show the waveforms after simulating reloads the open waveform window",
                win.buildLogText().right(200));

    // Open Design in Editor shows the design in the main window.
    win.openFile(sim, true);
    auto *toEditor = w->findChild<QAction *>(QStringLiteral("OpenDesignInEditor"));
    if (toEditor) toEditor->trigger();
    QApplication::processEvents();
    const CodeEditor *current = win.currentEditor();
    ok &= check(toEditor && current &&
                    QFileInfo(current->filePath()).canonicalFilePath() == QFileInfo(pld).canonicalFilePath(),
                "Open Design in Editor shows the design in the main window",
                current ? current->filePath() : QString());

    // File > Open of a .wo shows it in the waveform editor, not in a tab.
    w->close();
    flushDeletes();
    ok &= check(!w && win.openFile(wo, true) && WaveformWindow::windowFor(wo) && !win.editorForPath(wo),
                "Opening a .wo file shows it in the waveform editor");
    QString error;
    ok &= check(win.openWaveforms(sim, &error) && WaveformWindow::windowFor(sim) &&
                    WaveformWindow::windowFor(sim)->document().filePath ==
                        QFileInfo(sim).absoluteFilePath(),
                "File > Open Waveforms opens a .si file in the waveform editor", error);
    for (WaveformWindow *open : WaveformWindow::windows()) {
        if (!before.contains(open)) open->close();
    }
    flushDeletes();
    ok &= check(WaveformWindow::windows() == before, "Closed waveform windows leave the application");
    return ok;
}

int run() {
    bool allOk = true;

    {
        const auto pins = PinDiagram::sourcePins(QStringLiteral(
            "/* PIN 2 = commented; */\nName \"PIN 3 = quoted;\";\n"
            "PIN 1 = !clk;\nPIN [14..17] = [q0..3];\n"
            "PIN [9..7] = [d3..1];\nq0.d = clk;\n"
            "$IFDEF OPTION\nPIN 4 = conditional;\n$ENDIF\n"
            "$MACRO sample\nPIN 5 = macro;\n$MEND\n"
            "$REPEAT i=[0..1]\nPIN 6 = repeated;\n$REPEND\n"
            "PIN 18 = one; PIN 18 = two; PIN 99 = outside;"), 24);
        allOk &= check(pins.value(1).name == QStringLiteral("!clk") && pins.value(1).line == 3 &&
                           pins.value(14).name == QStringLiteral("q0") && pins.value(14).output &&
                           pins.value(17).name == QStringLiteral("q3") &&
                           pins.value(9).name == QStringLiteral("d3") && pins.value(7).name == QStringLiteral("d1"),
                       "Pin diagram expands literal ranges and preserves polarity and source lines");
        allOk &= check(!pins.contains(2) && !pins.contains(3) && !pins.contains(4) &&
                           !pins.contains(5) && !pins.contains(6) && !pins.contains(99) && pins.value(18).ambiguous,
                       "Pin diagram excludes unresolved source and marks conflicting assignments");
        allOk &= check(PinDiagram::hasTwoBanks(QStringLiteral("g22v10"), 24, QStringLiteral("DIP / Standard")) &&
                           !PinDiagram::hasTwoBanks(QStringLiteral("v750clcc"), 28, QStringLiteral("DIP / Standard")) &&
                           !PinDiagram::hasTwoBanks(QStringLiteral("f1508becbga132"), 132, QStringLiteral("DIP / Standard")),
                       "Pin diagram does not give LCC and BGA packages a two-bank outline");
        PinDiagram diagram;
        diagram.setDesign(QStringLiteral("g22v10"), 24, QStringLiteral("DIP / Standard"),
                          QStringLiteral("\nPIN 1=clk;\nPIN [14..17]=[q0..3];"));
        diagram.resize(300, diagram.sizeHint().height());
        diagram.show();
        QApplication::processEvents();
        auto *first = diagram.findChild<QAbstractButton *>(QStringLiteral("SourcePin1"));
        auto *last = diagram.findChild<QAbstractButton *>(QStringLiteral("SourcePin24"));
        auto *bottomRight = diagram.findChild<QAbstractButton *>(QStringLiteral("SourcePin13"));
        int selectedLine = 0;
        QObject::connect(&diagram, &PinDiagram::sourceLineActivated,
                         &diagram, [&selectedLine](int line) { selectedLine = line; });
        if (first) first->click();
        allOk &= check(first && last && bottomRight && first->y() == last->y() &&
                           first->x() < last->x() && bottomRight->y() > last->y() &&
                           first->accessibleName().contains(QStringLiteral("clk")) && selectedLine == 2,
                       "Pin diagram renders both numbered banks with accessible source navigation");
    }

    // Isolate QSettings from the user's real configuration: a saved custom
    // library / bin dir must not influence the test, and the test must not
    // pollute the user's recent-files list with deleted temp paths.
    QTemporaryDir settingsDir;
    if (!settingsDir.isValid()) {
        std::fprintf(stderr, "[FAIL] Create isolated QSettings directory\n");
        return 1;
    }
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
    {
        QSettings probe;
        allOk &= check(probe.fileName().startsWith(settingsDir.path()),
                       "QSettings isolated to temporary directory", probe.fileName());
    }

    // Live tool runs catch broken sibling-binary discovery.
    // Set FUSECRAFT_SELFTEST_ALLOW_MISSING_TOOLS=1 to permit a GUI-only standalone build.
    const bool allowMissingTools =
        qEnvironmentVariable("FUSECRAFT_SELFTEST_ALLOW_MISSING_TOOLS") == QStringLiteral("1");
    for (const QString &tool : {QStringLiteral("cupl"), QStringLiteral("csim"), QStringLiteral("backpin")}) {
        const QString found = ToolPaths::findExecutable(tool);
        if (found.isEmpty() && allowMissingTools) {
            std::fprintf(stdout, "[INFO] '%s' not found; allowed by FUSECRAFT_SELFTEST_ALLOW_MISSING_TOOLS=1\n",
                         tool.toUtf8().constData());
            continue;
        }
        allOk &= check(!found.isEmpty(),
                       QStringLiteral("Discover sibling '%1' executable").arg(tool).toUtf8().constData(),
                       found);
    }

    // 1. Verify .dl binary parsing on fusecraft.dl + fusecraft.cat grouping.
    // Only fusecraft.dl, compiled from devices/, is discovered; WinCUPL's
    // Atmel.dl and cupl.dl are used only when chosen or named by LIBCUPL.
    const QStringList dlFiles = ToolPaths::findDeviceLibraries();
    allOk &= check(!dlFiles.isEmpty(), "Discover .dl device libraries",
                   dlFiles.join(QStringLiteral(", ")));

    QString mergedDl;
    bool vendorListed = false;
    for (const QString &p : dlFiles) {
        const QString fn = QFileInfo(p).fileName();
        if (fn.compare(QStringLiteral("fusecraft.dl"), Qt::CaseInsensitive) == 0 && mergedDl.isEmpty()) {
            mergedDl = p;
        } else if (fn.compare(QStringLiteral("Atmel.dl"), Qt::CaseInsensitive) == 0 ||
                   fn.compare(QStringLiteral("cupl.dl"), Qt::CaseInsensitive) == 0) {
            vendorListed = true;
        }
    }
    allOk &= check(!mergedDl.isEmpty(), "Discover fusecraft.dl", dlFiles.join(QStringLiteral(", ")));
    if (qEnvironmentVariable("LIBCUPL").isEmpty() && ToolPaths::storedDeviceLibrary().isEmpty()) {
        allOk &= check(!vendorListed, "WinCUPL's Atmel.dl and cupl.dl are not discovered",
                       dlFiles.join(QStringLiteral(", ")));
    }

    // fusecraft.cat, generated from fusecraft.dl, comes before WinCUPL's Atmel.cat
    const QString catPath = ToolPaths::findDeviceCategories();
    allOk &= check(QFileInfo(catPath).fileName() == QStringLiteral("fusecraft.cat"),
                   "Locate the fusecraft.cat category file", catPath);

    if (!mergedDl.isEmpty()) {
        DeviceLibrary mergedLib;
        QString err;
        const bool loaded = mergedLib.loadLibrary(mergedDl, &err);
        allOk &= check(loaded && mergedLib.devices().size() >= 650,
                       "Parse fusecraft.dl binary library (>= 650 devices)",
                       err.isEmpty() ? QString::number(mergedLib.devices().size()) : err);
        if (!catPath.isEmpty()) {
            allOk &= check(mergedLib.loadCategories(catPath, &err), "Parse the device categories", err);
        }

        const DeviceInfo g16 = mergedLib.findDevice(QStringLiteral("g16v8a"));
        allOk &= check(g16.isValid() && g16.pins == 20 && g16.fuses == 2194 && g16.productTerms == 64,
                       "fusecraft.dl g16v8a metadata (20 pins, 2194 fuses, 64 pterms)",
                       QStringLiteral("pins=%1 fuses=%2 pterms=%3 cat=%4 pkg=%5")
                           .arg(g16.pins).arg(g16.fuses).arg(g16.productTerms)
                           .arg(g16.category, g16.packageGroup));
        allOk &= check(g16.category == QStringLiteral("GAL") &&
                           g16.packageGroup == QStringLiteral("DIP / Standard"),
                       "Categories map g16v8a to GAL / DIP");
        const DeviceInfo g22lcc = mergedLib.findDevice(QStringLiteral("g22v10lcc"));
        allOk &= check(g22lcc.isValid() && g22lcc.packageGroup == QStringLiteral("LCC / PLCC"),
                       "Categories map g22v10lcc to LCC / PLCC");
        const DeviceInfo p16 = mergedLib.findDevice(QStringLiteral("p16l8"));
        allOk &= check(p16.isValid() && p16.pins == 20, "fusecraft.dl has p16l8 (20 pins)");
        if (qEnvironmentVariable("LIBCUPL").isEmpty()) {
            allOk &= check(QFileInfo(ToolPaths::activeDeviceLibrary()).fileName() == QStringLiteral("fusecraft.dl"),
                           "fusecraft.dl is the default library", ToolPaths::activeDeviceLibrary());
        }
    }

    // 2. Verify the built-in error catalog (FuseCraft's own, error_catalog.txt)
    ErrorCatalog errCat;
    {
        QString err;
        allOk &= check(errCat.loadBuiltinCatalog(&err) && errCat.entries().size() >= 150,
                       "Load the built-in error catalog (>= 150 entries)",
                       err.isEmpty() ? QString::number(errCat.entries().size()) : err);
        const CuplErrorEntry e07 = errCat.lookup(QStringLiteral("0007ca"));
        const CuplErrorEntry e19 = errCat.lookup(QStringLiteral("0019sa"));
        const CuplErrorEntry ek5 = errCat.lookup(QStringLiteral("[0005f]"));
        const CuplErrorEntry eInt = errCat.lookup(QStringLiteral("1034ca"));
        allOk &= check(e07.isValid() && e19.isValid() && ek5.isValid() && ek5.code == QStringLiteral("0005ck") &&
                           eInt.isValid() && eInt.severity == QStringLiteral("Fatal"),
                       "Lookup compiler, simulator, kernel shorthand and internal error codes");
    }

    // 3. Verify Compiler & Simulator option flag generation
    allOk &= checkCompilerOptions();
    allOk &= checkVerilogProject();
    allOk &= checkVhdlProject();
    allOk &= checkCommandLineTools();

    // 4. Verify New Design & New .SI Wizards
    QTemporaryDir tempDir;
    allOk &= check(tempDir.isValid(), "Create temporary workspace directory");
    if (!tempDir.isValid()) {
        return 1;
    }

    NewDesignSpec wizSpec;
    wizSpec.name = QStringLiteral("WizGates");
    wizSpec.device = QStringLiteral("g16v8a");
    wizSpec.inputs = {{QStringLiteral("1"), QStringLiteral("a"), false, QStringLiteral("Input A")},
                      {QStringLiteral("2"), QStringLiteral("b"), false, QStringLiteral("Input B")}};
    wizSpec.outputs = {{QStringLiteral("12"), QStringLiteral("y"), false, QStringLiteral("AND Output")}};
    const QString generatedPld = NewDesignDialog::generatePldTemplate(wizSpec);
    allOk &= check(generatedPld.contains(QStringLiteral("Device   g16v8a")) &&
                       generatedPld.contains(QStringLiteral("y = a & b")),
                   "NewDesignDialog generates valid CUPL .PLD template");
    allOk &= checkNewProjectTemplates();
    allOk &= checkSaveLocations(tempDir.path());
    allOk &= check(designerNameFrom(QStringLiteral("Stefan Reinauer"), QStringLiteral("stepan"), true) ==
                           QStringLiteral("Stefan Reinauer") &&
                       designerNameFrom(QStringLiteral("J\u00fcrgen M\u00fcller,Room 2,555-1234,"),
                                        QStringLiteral("jm"), true) == QStringLiteral("J\u00fcrgen M\u00fcller") &&
                       designerNameFrom(QStringLiteral("& Smith"), QStringLiteral("john"), true) ==
                           QStringLiteral("John Smith") &&
                       designerNameFrom(QStringLiteral("A; B\tC"), QStringLiteral("x"), false) ==
                           QStringLiteral("A B C") &&
                       designerNameFrom(QString(), QStringLiteral("stepan"), true) == QStringLiteral("stepan") &&
                       designerNameFrom(QStringLiteral(",,,"), QString(), true) == QStringLiteral("Engineer") &&
                       !defaultDesignerName().isEmpty() &&
                       !defaultDesignerName().contains(QLatin1Char(';')),
                   "New designs name the account's full name as designer",
                   defaultDesignerName());

    const PldDesignSummary parsedSummary = NewSimDialog::parsePldForSimulation(generatedPld);
    const QString generatedSi = NewSimDialog::generateSiTemplate(parsedSummary, 4);
    allOk &= check(parsedSummary.signalsList.size() == 3 &&
                       generatedSi.contains(QStringLiteral("ORDER:")) &&
                       generatedSi.contains(QStringLiteral("VECTORS:")),
                   "NewSimDialog parses PINs/equations and scaffolds .SI vectors");


    // Syntax highlighting, token by token
    allOk &= checkHighlighting("CUPL highlighting of a design file",
        QStringLiteral(
            "Name     Test; /* PIN in a comment */\n"                  // 0
            "PIN 2 = clk;\n"                                           // 1
            "Y.d = !A & B # C $ D;\n"                                  // 2
            "FIELD f = [Q3..0];\n"                                     // 3
            "$DEFINE ON 'b'1\n"                                        // 4
            "x = f:'h'F0 & name.oe;\n"                                 // 5
            "Device g22v10; /* starts\n"                               // 6
            "   PIN still comment */ Z = q.ar & r.foo;\n"              // 7
            "$REPEAT i = [0..3]\n"                                     // 8
            "Q{i}.d = Q{i}.oe;\n"),                                    // 9
        CuplHighlighter::Language::Pld,
        {
            {0, "Name", 0, "header"}, {0, "Test", 0, "plain"}, {0, "PIN", 0, "comment"},
            {1, "PIN", 0, "keyword"}, {1, "2", 0, "number"}, {1, "=", 0, "assign"},
            {1, "clk", 0, "plain"},
            {2, "Y", 0, "plain"}, {2, ".d", 0, "extension"}, {2, "!", 0, "logic"},
            {2, "&", 0, "logic"}, {2, "#", 0, "logic"}, {2, "$", 0, "logic"},
            {3, "FIELD", 0, "keyword"}, {3, "..", 0, "assign"}, {3, "Q3", 0, "plain"},
            {4, "$DEFINE", 0, "directive"}, {4, "'b'1", 0, "number"},
            {5, ":", 0, "assign"}, {5, "'h'F0", 0, "number"}, {5, ".oe", 0, "extension"},
            {6, "Device", 0, "header"}, {6, "/* starts", 0, "comment"},
            {7, "PIN still comment */", 0, "comment"}, {7, "Z", 0, "plain"},
            {7, ".ar", 0, "extension"}, {7, ".foo", 0, "plain"},
            {8, "$REPEAT", 0, "directive"},
            {9, "{i}", 0, "directive"}, {9, ".oe", 0, "extension"},
        },
        true);
    allOk &= checkHighlighting("CUPL highlighting of a simulator input file",
        QStringLiteral(
            "Device g16v8;\n"                                          // 0
            "ORDER: a, %2, b, c, y;\n"                                 // 1
            "VECTORS:\n"                                               // 2
            "0 C 'F' H \"3\" X /* comment */\n"                        // 3
            "$MSG \"note\";\n"                                         // 4
            "1 K '0' L \"0\" Z\n"),                                    // 5
        CuplHighlighter::Language::Si,
        {
            {0, "Device", 0, "header"}, {1, "ORDER", 0, "keyword"}, {1, "%2", 0, "number"},
            {1, "a", 0, "plain"}, {2, "VECTORS", 0, "keyword"},
            {3, "0", 0, "input"}, {3, "C", 0, "clock"}, {3, "'F'", 0, "input"},
            {3, "H", 0, "output"}, {3, "\"3\"", 0, "output"}, {3, "X", 0, "other"},
            {3, "comment", 0, "comment"},
            {4, "$MSG", 0, "directive"}, {4, "\"note\"", 0, "string"},
            {5, "1", 0, "input"}, {5, "K", 0, "clock"}, {5, "L", 0, "output"},
            {5, "Z", 0, "other"},
        },
        false);
    allOk &= checkHighlighting("CUPL highlighting of a simulator listing",
        QStringLiteral(
            "FuseCraft " FUSECRAFT_VERSION " csim: CUPL Simulation Program\n" // 0
            "   1: Device g16v8; /* x */\n"                            // 1
            "===================\n"                                    // 2
            "0001: 0000  LLHH\n"                                       // 3
            "            ^^ ^\n"                                       // 4
            "[0019sa] user expected (H) for x\n"),                     // 5
        CuplHighlighter::Language::SiListing,
        {
            {0, "FuseCraft", 0, "banner"}, {1, "1:", 0, "banner"}, {1, "Device", 0, "header"},
            {1, "/* x */", 0, "comment"}, {2, "===", 0, "banner"}, {3, "0001:", 0, "banner"},
            {3, "0000", 0, "input"}, {3, "LLHH", 0, "output"}, {4, "^^", 0, "error"},
            {5, "[0019sa] user", 0, "error"},
        },
        true);

    // 5. Instantiate MainWindow, dialogs, syntax highlighter, and offscreen rendering
    MainWindow win;
    win.compilerOptions() = CompilerOptions{};
    win.compilerOptions().pla = true; // Exercise .pla output tab too
    win.simulatorOptions() = SimulatorOptions{};
    win.simulatorOptions().showWaveformsAfterSimulating = false;
    win.show();
    QApplication::processEvents();

    const QString captureDir = qEnvironmentVariable("FUSECRAFT_WORKSPACE_CAPTURE_DIR");
    const auto captureWorkspace = [&](const QString &name) {
        if (captureDir.isEmpty()) return;
        QApplication::processEvents();
        const bool saved = QDir().mkpath(captureDir) && win.grab().save(QDir(captureDir).filePath(name));
        allOk &= check(saved, "Save workspace render", name);
    };
    captureWorkspace(QStringLiteral("fusecraft-welcome.png"));

    // Copy FuseCraft's COUNT10 self-test design (or fallback to wizard design) into tempDir.
    // The designs are in $FUSECRAFT_SELFTEST_DESIGNS, else in tests/gui_designs of the source tree.
    const QString examplesDir = [] {
        QStringList dirs;
        const QString env = qEnvironmentVariable("FUSECRAFT_SELFTEST_DESIGNS");
        if (!env.isEmpty()) dirs << env;
        if (!SourceTree::root().isEmpty())
            dirs << QDir(SourceTree::root()).filePath(QStringLiteral("tests/gui_designs"));
        for (const QString &dir : dirs) {
            if (QFileInfo::exists(QDir(dir).filePath(QStringLiteral("COUNT10.PLD"))))
                return QFileInfo(dir).canonicalFilePath();
        }
        return QString();
    }();
    const QString tempPldPath = QDir(tempDir.path()).filePath(QStringLiteral("COUNT10.PLD"));
    const QString tempSiPath = QDir(tempDir.path()).filePath(QStringLiteral("COUNT10.SI"));

    if (!examplesDir.isEmpty() &&
        QFileInfo::exists(QDir(examplesDir).filePath(QStringLiteral("COUNT10.PLD")))) {
        QFile::copy(QDir(examplesDir).filePath(QStringLiteral("COUNT10.PLD")), tempPldPath);
        QFile::copy(QDir(examplesDir).filePath(QStringLiteral("COUNT10.SI")), tempSiPath);
    } else {
        QFile fp(tempPldPath);
        if (fp.open(QIODevice::WriteOnly)) fp.write(generatedPld.toLatin1());
        QFile fs(tempSiPath);
        if (fs.open(QIODevice::WriteOnly)) fs.write(generatedSi.toLatin1());
    }

    allOk &= check(win.openFile(tempPldPath, true), "Open .PLD in MainWindow editor", tempPldPath);
    QApplication::processEvents();

    // Saving keeps the line ends a file had when it was opened
    {
        const struct { const char *name; QByteArray bytes; QByteArray ending; } files[] = {
            { "crlf.pld", QByteArray("Name crlf;\r\nDevice g16v8;\r\n"), QByteArray("\r\n") },
            { "lf.pld", QByteArray("Name lf;\nDevice g16v8;\n"), QByteArray("\n") },
        };
        for (const auto &file : files) {
            const QString path = tempDir.filePath(QString::fromLatin1(file.name));
            QFile out(path);
            if (out.open(QIODevice::WriteOnly)) out.write(file.bytes);
            out.close();
            bool saved = win.openFile(path, true);
            CodeEditor *ed = win.editorForPath(path);
            if (ed) {
                ed->appendPlainText(QStringLiteral("Pin 2 = a;"));
                saved = saved && win.saveCurrentTab();
            }
            QFile in(path);
            const QByteArray back = in.open(QIODevice::ReadOnly) ? in.readAll() : QByteArray();
            // every line end is the file's own: CR LF stays CR LF, LF gets no CR
            const bool crlf = file.ending == "\r\n";
            const bool kept = back.startsWith(file.bytes) && back.contains("Pin 2 = a;") &&
                              (crlf ? back.count("\r\n") == back.count('\n') &&
                                          back.count("\r\n") == back.count('\r')
                                    : !back.contains('\r'));
            allOk &= check(ed && saved && kept,
                           "Saving keeps the file's line ends",
                           QString::fromLatin1(file.name) + QStringLiteral(": ") +
                               QString::fromLatin1(back.toPercentEncoding()));
        }
        // the steps below work on the design's tab
        win.openFile(tempPldPath, true);
        QApplication::processEvents();
    }

    // Verify CuplHighlighter produced syntax format ranges on non-empty blocks
    {
        CodeEditor *pldEd = win.editorForPath(tempPldPath);
        int highlightedBlocks = 0;
        if (pldEd) {
            for (QTextBlock blk = pldEd->document()->begin(); blk.isValid(); blk = blk.next()) {
                if (blk.layout() && !blk.layout()->formats().isEmpty()) {
                    ++highlightedBlocks;
                }
            }
        }
        allOk &= check(highlightedBlocks >= 5, "CuplHighlighter applies syntax format spans",
                       QStringLiteral("highlightedBlocks=%1").arg(highlightedBlocks));
    }

    {
        const QPixmap shot = win.grab();
        allOk &= check(!shot.isNull() && shot.width() > 200, "Offscreen render of MainWindow & CodeEditor");
        captureWorkspace(QStringLiteral("fusecraft-editor.png"));
        const int sourceTabs = win.tabCount();
        const auto *activeSource = win.currentEditor();
        const QString vcdPath = QDir(tempDir.path()).filePath(QStringLiteral("recording.vcd"));
        QFile recording(vcdPath);
        const bool written = recording.open(QIODevice::WriteOnly) && recording.write(
            "$timescale 1 ns $end\n$scope module dut $end\n$var wire 1 ! q $end\n"
            "$upscope $end\n$enddefinitions $end\n#0 0!\n#5 1!\n") > 0;
        recording.close();
        QString error;
        allOk &= check(written && win.openRecording(vcdPath, &error),
                       "Open VCD in the editor workbench", error);
        auto *timed = win.findChild<TimedWaveformView *>();
        allOk &= check(timed && timed->document()->endTime == 5 &&
                           win.tabCount() == sourceTabs && win.currentEditor() == activeSource,
                       "VCD recording preserves source tabs and exact timestamps");
        allOk &= check(!win.openRecording(tempPldPath, &error) && timed->document()->endTime == 5,
                       "Invalid VCD preserves the previous recording");
        captureWorkspace(QStringLiteral("fusecraft-timed-waveforms.png"));
        if (auto *mode = win.findChild<QComboBox *>(QStringLiteral("WorkbenchWaveformMode")))
            mode->setCurrentIndex(0);
        if (!captureDir.isEmpty()) {
            auto *appearance = win.findChild<QMenu *>(QStringLiteral("AppearanceMenu"));
            QAction *restore = nullptr;
            if (appearance) {
                for (auto *action : appearance->actions()) if (action->isChecked()) restore = action;
                for (const QString &mode : {QStringLiteral("light"), QStringLiteral("dark")}) {
                    for (auto *action : appearance->actions()) {
                        if (action->data().toString() != mode) continue;
                        action->trigger();
                        captureWorkspace(QStringLiteral("fusecraft-editor-%1.png").arg(mode));
                    }
                }
                if (restore) restore->trigger();
            }
            auto *inspector = win.findChild<QDockWidget *>(QStringLiteral("DeviceInspectorDock"));
            if (inspector) inspector->show();
            captureWorkspace(QStringLiteral("fusecraft-inspector.png"));
            if (inspector) inspector->hide();
        }

        DeviceBrowserDialog devDlg(&win.deviceLibrary(), QStringLiteral("g16v8a"), true, &win);
        devDlg.show();
        QApplication::processEvents();
        allOk &= check(!devDlg.grab().isNull() && devDlg.selectedMnemonic() == QStringLiteral("g16v8a"),
                       "Offscreen render & selection in DeviceBrowserDialog");

        ErrorViewerDialog errDlg(&win.errorCatalog(), QStringLiteral("0009ca"), &win);
        errDlg.show();
        QApplication::processEvents();
        allOk &= check(!errDlg.grab().isNull(), "Offscreen render of ErrorViewerDialog");
    }

    {
        TimingSimulationOptions tools;
        TimingSimulationRunner::discoverIcarus(&tools);
        if (!tools.iverilogProgram.isEmpty() && !tools.vvpProgram.isEmpty()) {
            QTemporaryDir timingDirectory;
            const QDir directory(timingDirectory.path());
            const QString source = directory.filePath(QStringLiteral("timing_test.pld"));
            const QString vectors = directory.filePath(QStringLiteral("timing_test.si"));
            const QString recording = directory.filePath(QStringLiteral("timing-result.vcd"));
            const QByteArray design = "Name timing_test;\nDevice f1502plcc44;\nPin 2 = a;\nPin 4 = y;\ny = !a;\n";
            const QByteArray stimulus = "Name timing_test;\nDevice f1502plcc44;\nORDER: a, y;\nVECTORS:\n0 H\n1 L\n";
            QFile pld(source), si(vectors);
            const bool prepared = pld.open(QIODevice::WriteOnly) && pld.write(design) == design.size() &&
                si.open(QIODevice::WriteOnly) && si.write(stimulus) == stimulus.size();
            pld.close(); si.close();
            MainWindow timingWindow;
            timingWindow.deviceLibrary().loadLibrary(win.deviceLibrary().libraryPath());
            timingWindow.compilerOptions().jedec = false;
            timingWindow.compilerOptions().simulate = false;
            QString error;
            allOk &= check(prepared && timingWindow.openFile(source), "Open isolated timing simulation design");
            allOk &= check(!timingWindow.startTimingSimulation(5, &error, recording) && !error.isEmpty(),
                           "Timing simulation rejects a fractional quarter-vector interval");
            const bool started = timingWindow.startTimingSimulation(100000, &error, recording);
            allOk &= check(started, "Start timing simulation from editor compiler options", error);
            if (started) {
                allOk &= check(!timingWindow.startTimingSimulation(100000, &error, recording),
                               "Timing simulation rejects concurrent runs");
                const bool finished = timingWindow.waitForActiveProcess(60000);
                allOk &= check(finished && timingWindow.lastRunSucceeded(),
                               "Editor fits and simulates a timing netlist", timingWindow.buildLogText());
                auto *view = timingWindow.findChild<TimedWaveformView *>();
                allOk &= check(view && view->document()->filePath == recording &&
                                   view->document()->endTime > 0 && timingWindow.tabCount() == 1,
                               "Timing simulation automatically opens its VCD without replacing the source");
                allOk &= check(!timingWindow.compilerOptions().jedec,
                               "Timing fitting leaves the saved compiler options unchanged");
                allOk &= check(pld.open(QIODevice::ReadOnly) && pld.readAll() == design &&
                                   si.open(QIODevice::ReadOnly) && si.readAll() == stimulus,
                               "Timing simulation preserves design and vector files");
                const QString cancelled = directory.filePath(QStringLiteral("cancelled.vcd"));
                const bool cancelling = timingWindow.startTimingSimulation(100000, &error, cancelled);
                timingWindow.stopTimingSimulation();
                allOk &= check(cancelling && timingWindow.waitForActiveProcess(5000) &&
                                   !timingWindow.lastRunSucceeded() && !QFileInfo::exists(cancelled),
                               "Cancelling timing simulation leaves no partial recording");
                pld.close(); si.close();
                const bool xcPrepared = pld.open(QIODevice::WriteOnly | QIODevice::Truncate) && pld.write(
                    "Name timing_test; Device xc9536xlpc44;\nPin 5=clk; Pin 1=a; Pin 2=q; q.d=a; q.ck=clk;\n") > 0 &&
                    si.open(QIODevice::WriteOnly | QIODevice::Truncate) && si.write(
                    "ORDER: clk,a,q; VECTORS:\n00X\nC1X\nC0X\n") > 0;
                pld.close(); si.close();
                MainWindow violating;
                violating.deviceLibrary().loadLibrary(win.deviceLibrary().libraryPath());
                const QString violationPath = directory.filePath(QStringLiteral("violations.vcd"));
                const bool violationStarted = xcPrepared && violating.openFile(source) &&
                    violating.startTimingSimulation(8000, &error, violationPath);
                allOk &= check(violationStarted && violating.waitForActiveProcess(60000) &&
                    !violating.lastRunSucceeded() && violating.lastProcessExitCode() == 1 &&
                    !violating.currentDiagnostics().isEmpty() &&
                    violating.findChild<TimedWaveformView *>()->document()->filePath == violationPath,
                    "Timing violations populate Diagnostics and still open the recording", violating.buildLogText());
            }
        }
    }

    // Options > Font...: editor, message and sidebar fonts, kept in QSettings;
    // zooming stays relative to the chosen editor font.
    {
        FontSettings fonts;
        fonts.editor = QFont(QStringLiteral("Courier New"), 17);
        fonts.editor.setBold(true);
        fonts.messages = QFont(QStringLiteral("Courier New"), 9);
        fonts.messages.setItalic(true);
        fonts.sidebar = QFont(QStringLiteral("Helvetica"), 15);
        fonts.saveToSettings();
        FontSettings reloaded;
        reloaded.loadFromSettings();
        allOk &= check(reloaded == fonts, "Font settings are saved to and read from QSettings",
                       reloaded.editor.toString());
        win.applyFontSettings(reloaded);

        CodeEditor *pldEd = win.editorForPath(tempPldPath);
        bool editorsOk = win.tabCount() > 0;
        for (int i = 0; i < win.tabCount(); ++i) {
            const QFont f = win.editorAt(i)->font();
            editorsOk &= f.pointSize() == 17 && f.bold() && f.family() == QStringLiteral("Courier New");
        }
        auto *buildLog = win.findChild<QPlainTextEdit *>(QStringLiteral("BuildLog"));
        auto *diagTree = win.findChild<QTreeWidget *>(QStringLiteral("BuildDiagnostics"));
        auto *sidebar = win.findChild<QTreeWidget *>(QStringLiteral("ProjectFiles"));
        allOk &= check(editorsOk && buildLog && buildLog->font().italic() && buildLog->font().pointSize() == 9 &&
                           diagTree && diagTree->font().italic() &&
                           sidebar && sidebar->font().pointSize() == 15,
                       "Font settings reach editors, build log, diagnostics and sidebar");

        pldEd->zoomBy(2);
        const int zoomed = pldEd->font().pointSize();
        fonts.editor.setPointSize(12);
        win.applyFontSettings(fonts);
        win.openFile(tempSiPath, false);
        CodeEditor *siEd = win.editorForPath(tempSiPath);
        allOk &= check(zoomed == 19 && pldEd->font().pointSize() == 14 &&
                           siEd && siEd->font().pointSize() == 12 && siEd->font().bold(),
                       "Editor zoom stays relative to a newly chosen font; new tabs use it",
                       QStringLiteral("zoomed=%1 after=%2 new=%3").arg(zoomed).arg(pldEd->font().pointSize())
                           .arg(siEd ? siEd->font().pointSize() : -1));

        const FontSettings defaults;
        defaults.saveToSettings();
        QSettings s;
        allOk &= check(!s.contains(QStringLiteral("fonts/editor")) && !s.contains(QStringLiteral("fonts/sidebar")),
                       "Reset to defaults removes the saved fonts");
        win.applyFontSettings(defaults);
        pldEd->zoomBy(-2);
        allOk &= check(pldEd->font() == FontSettings::defaultEditorFont(),
                       "Default editor font restored", pldEd->font().toString());
    }

    // 6. Run cupl & csim via MainWindow QProcess and verify output tabs (.doc, .jed, .lst, .abs, .pla, .so)
    const QString cuplExe = ToolPaths::findExecutable(QStringLiteral("cupl"));
    if (!cuplExe.isEmpty()) {
        win.startCompile(false);
        const bool finished = win.waitForActiveProcess(15000);
        allOk &= check(finished && win.lastRunSucceeded() && win.lastProcessExitCode() == 0,
                       "Run cupl compile via QProcess",
                       win.buildLogText().right(300));
        {
            auto *badge = win.findChild<QLabel *>(QStringLiteral("StatusBadge"));
            CodeEditor *source = win.editorForPath(tempPldPath);
            const bool hadResult = badge && badge->text() == QStringLiteral("Build complete");
            allOk &= check(win.openFile(tempPldPath, true) && hadResult &&
                               badge->text() == QStringLiteral("Build complete"),
                           "Reopening unchanged source preserves the build result");
            auto *appearance = win.findChild<QMenu *>(QStringLiteral("AppearanceMenu"));
            QAction *restoreAppearance = nullptr;
            if (appearance) {
                for (auto *action : appearance->actions())
                    if (action->isChecked()) restoreAppearance = action;
                for (auto *action : appearance->actions()) {
                    if (action->data() == QStringLiteral("system")) continue;
                    action->trigger();
                    QApplication::processEvents();
                    allOk &= check(source && !source->document()->isModified() && badge &&
                                       badge->text() == QStringLiteral("Build complete"),
                                   "Appearance changes preserve source and its build result");
                }
                if (restoreAppearance) restoreAppearance->trigger();
            }
            if (source) source->appendPlainText(QStringLiteral("/* unsaved change */"));
            allOk &= check(hadResult && badge->text() == QStringLiteral("Edited"),
                           "Editing a compiled source invalidates the success badge");
            if (source) source->undo();
            win.startCompile(false);
            if (source) source->appendPlainText(QStringLiteral("/* edited while compiling */"));
            const bool keptRunning = badge && badge->text() == QStringLiteral("Building…");
            win.waitForActiveProcess(15000);
            allOk &= check(keptRunning && win.lastRunSucceeded() && badge &&
                               badge->text() == QStringLiteral("Edited"),
                           "A completed build does not claim unsaved edits made during it passed");
            if (source) source->undo();
        }


        // Check that companion tabs loaded (.doc, .jed, .lst, .abs, .pla)
        bool hasDoc = false, hasJed = false, hasLst = false, hasAbs = false, hasPla = false;
        for (int i = 0; i < win.tabCount(); ++i) {
            CodeEditor *ed = win.editorAt(i);
            if (!ed || ed->toPlainText().isEmpty()) continue;
            const QString ext = QFileInfo(ed->filePath()).suffix().toLower();
            if (ext == QStringLiteral("doc")) hasDoc = true;
            if (ext == QStringLiteral("jed")) hasJed = ed->toPlainText().contains(QStringLiteral("*QF"));
            if (ext == QStringLiteral("lst")) hasLst = true;
            if (ext == QStringLiteral("abs")) hasAbs = true;
            if (ext == QStringLiteral("pla")) hasPla = true;
        }
        allOk &= check(hasDoc && hasJed && hasLst && hasAbs && hasPla,
                       "Auto-load generated .doc, .jed, .lst, .abs, and .pla output tabs",
                       QStringLiteral("doc=%1 jed=%2 lst=%3 abs=%4 pla=%5")
                           .arg(hasDoc).arg(hasJed).arg(hasLst).arg(hasAbs).arg(hasPla));

        // The .abs tab shows the decoded design; Raw switches to the hex dump and back
        {
            CodeEditor *absEd = nullptr;
            for (int i = 0; i < win.tabCount(); ++i) {
                CodeEditor *ed = win.editorAt(i);
                if (ed && QFileInfo(ed->filePath()).suffix().compare(QStringLiteral("abs"), Qt::CaseInsensitive) == 0) {
                    absEd = ed;
                }
            }
            const QString decoded = absEd ? absEd->toPlainText() : QString();
            const bool decodedOk = absEd && absEd->hasAlternateViews() && !absEd->showsRaw() &&
                                   decoded.startsWith(QStringLiteral("Absolute file COUNT10.abs")) &&
                                   decoded.contains(QStringLiteral("  design         Count10")) &&
                                   decoded.contains(QStringLiteral("Symbols (")) &&
                                   decoded.contains(QStringLiteral("drives carry (pin 18): csim takes the OR array")) &&
                                   decoded.contains(QStringLiteral("    term  Q0 Q1 Q2 Q3 clr dir")) &&
                                   decoded.contains(QStringLiteral("  FIELD count = ")) &&
                                   !decoded.contains(QStringLiteral("*** error"));
            allOk &= check(decodedOk, "The .abs tab shows the decoded design", decoded.left(300));
            bool rawOk = false;
            bool backOk = false;
            if (absEd && absEd->rawButton()) {
                absEd->rawButton()->click();
                const QString raw = absEd->toPlainText();
                rawOk = absEd->showsRaw() && raw.contains(QStringLiteral("shown as hex")) &&
                        raw.contains(QStringLiteral("00000000  25 5b 05 00")) && !absEd->document()->isModified();
                absEd->rawButton()->click();
                backOk = !absEd->showsRaw() && absEd->toPlainText() == decoded;
            }
            allOk &= check(rawOk && backOk, "Raw toggles the .abs tab between the hex dump and the decoded view",
                           QStringLiteral("raw=%1 back=%2").arg(rawOk).arg(backOk));
        }

        const QString csimExe = ToolPaths::findExecutable(QStringLiteral("csim"));
        if (!csimExe.isEmpty() && QFileInfo::exists(tempSiPath)) {
            win.openFile(tempSiPath, true);
            win.startSimulate(false);
            const bool simDone = win.waitForActiveProcess(15000);
            allOk &= check(simDone && win.lastRunSucceeded() && win.lastProcessExitCode() == 0,
                           "Run csim simulation via QProcess",
                           win.buildLogText().right(300));

            bool hasSo = false;
            for (int i = 0; i < win.tabCount(); ++i) {
                CodeEditor *ed = win.editorAt(i);
                if (ed && QFileInfo(ed->filePath()).suffix().compare(QStringLiteral("so"), Qt::CaseInsensitive) == 0 &&
                    !ed->toPlainText().isEmpty()) {
                    hasSo = true;
                }
            }
            allOk &= check(hasSo, "Auto-load generated .so simulation listing tab");
            allOk &= checkWaveformEditor(win, tempSiPath, tempPldPath);
        }

        // 7. Test diagnostic parsing + click-to-line navigation on intentional syntax error
        const QString badPldPath = QDir(tempDir.path()).filePath(QStringLiteral("BROKEN.PLD"));
        {
            QFile bf(badPldPath);
            if (bf.open(QIODevice::WriteOnly | QIODevice::Text)) {
                bf.write("Name Broken;\n"
                         "Partno 01;\n"
                         "Date 01/01/26;\n"
                         "Revision 01;\n"
                         "Designer Test;\n"
                         "Company Test;\n"
                         "Assembly None;\n"
                         "Location None;\n"
                         "Device g16v8a;\n"
                         "Pin 1 = a\n"
                         "Pin 12 = y;\n"
                         "y = a;\n");
                bf.close();
            }
        }
        win.openFile(badPldPath, true);
        win.startCompile(false);
        win.waitForActiveProcess(15000);
        allOk &= check(!win.currentDiagnostics().isEmpty(),
                       "Diagnostics captured on broken .PLD compile",
                       QStringLiteral("count=%1").arg(win.currentDiagnostics().size()));
        {
            // cupl closes a failed compile with "Fatal CUPL errors encountered ...";
            // the compile counts as failed and the line is not a diagnostic of its own
            bool closingLineAsDiag = false;
            for (const DiagnosticItem &d : win.currentDiagnostics()) {
                closingLineAsDiag |= d.message.contains(QStringLiteral("errors encountered"));
            }
            allOk &= check(!win.lastRunSucceeded() && win.lastProcessExitCode() == 1 && !closingLineAsDiag &&
                               win.buildLogText().contains(QStringLiteral("Fatal CUPL errors encountered ... program aborted!")),
                           "A failed compile ends with cupl's closing message and is reported as failed",
                           win.buildLogText().right(300));
        }
        if (!win.currentDiagnostics().isEmpty()) {
            win.activateDiagnostic(0);
            CodeEditor *ed = win.currentEditor();
            const int jumpedLine = ed ? (ed->textCursor().blockNumber() + 1) : 0;
            allOk &= check(jumpedLine >= 10 && jumpedLine <= 11,
                           "Diagnostic activation jumps editor cursor to error line",
                           QStringLiteral("line=%1").arg(jumpedLine));
        }

        captureWorkspace(QStringLiteral("fusecraft-diagnostics.png"));

        // 7b. A design the ATF1502 fitter cannot fit: the compile counts as failed
        if (!ToolPaths::findExecutable(QStringLiteral("fit1502")).isEmpty()) {
            const QString noFitPath = QDir(tempDir.path()).filePath(QStringLiteral("NOFIT.PLD"));
            {
                QFile nf(noFitPath);
                if (nf.open(QIODevice::WriteOnly | QIODevice::Text)) {
                    nf.write("Name NoFit; Partno x; Date x; Revision 01; Designer x; Company x; Assembly x; "
                             "Location x;\nDevice f1502ispplcc44;\n");
                    for (int i = 0; i < 21; ++i) {
                        nf.write(QStringLiteral("Pin = a%1;\nPin = y%1;\n").arg(i).toLatin1());
                    }
                    for (int i = 0; i < 21; ++i) {
                        nf.write(QStringLiteral("y%1 = a%1 & a%2;\n").arg(i).arg((i + 1) % 21).toLatin1());
                    }
                    nf.close();
                }
            }
            win.openFile(noFitPath, true);
            win.startCompile(false);
            const bool noFitDone = win.waitForActiveProcess(30000);
            bool fitterDiag = false;
            for (const DiagnosticItem &d : win.currentDiagnostics()) {
                fitterDiag |= d.code == QStringLiteral("0010ck") && d.severity == QStringLiteral("Fatal");
            }
            allOk &= check(noFitDone && !win.lastRunSucceeded() && win.lastProcessExitCode() == 1 && fitterDiag,
                           "A compile whose fitter cannot fit the design is reported as failed",
                           win.buildLogText().right(400));
        }

        // 7c. An ABEL-HDL module compiles like a .pld: its CUPL translation is a
        // generated companion, and front-end errors point into the .abl source.
        {
            const QString ablPath = QDir(tempDir.path()).filePath(QStringLiteral("AblGates.abl"));
            const QByteArray module = "module AblGates\ntitle 'two gates'\nAblGates device 'P16V8';\n"
                                      "a, b pin 2, 3;\ny, z pin 19, 18 istype 'com';\nequations\n"
                                      "y = a & b;\nz = a # b;\n"
                                      "test_vectors ([a, b] -> [y, z])\n[0, 0] -> [0, 0];\n[1, 1] -> [1, 1];\nend\n";
            QFile af(ablPath);
            const bool written = af.open(QIODevice::WriteOnly | QIODevice::Text) && af.write(module) == module.size();
            af.close();
            win.openFile(ablPath, true);
            win.startCompile(false);
            const bool ablDone = win.waitForActiveProcess(15000);
            const QString synthPath = QDir(tempDir.path()).filePath(QStringLiteral("AblGates.synth"));
            QFile jed(QDir(tempDir.path()).filePath(QStringLiteral("AblGates.jed")));
            const bool jedOk = jed.open(QIODevice::ReadOnly) && jed.readAll().contains("*QF2194");
            allOk &= check(written && ablDone && win.lastRunSucceeded() && jedOk && QFileInfo::exists(synthPath) &&
                               QFileInfo::exists(QDir(tempDir.path()).filePath(QStringLiteral("AblGates.si"))),
                           "Compile an ABEL-HDL module for the device its device statement names",
                           win.buildLogText().right(400));
            auto *sidebar = win.findChild<QTreeWidget *>(QStringLiteral("ProjectFiles"));
            QStringList roles;
            if (sidebar)
                for (int group = 0; group < sidebar->topLevelItemCount(); ++group)
                    for (int i = 0; i < sidebar->topLevelItem(group)->childCount(); ++i) {
                        auto *item = sidebar->topLevelItem(group)->child(i);
                        roles << QStringLiteral("%1/%2:%3").arg(group).arg(item->text(0), item->text(1));
                    }
            allOk &= check(roles.contains(QStringLiteral("0/AblGates.abl:ABEL-HDL source")) &&
                               roles.contains(QStringLiteral("1/AblGates.synth:CUPL source translated from ABEL-HDL")),
                           "The sidebar lists the ABEL-HDL source and its CUPL translation",
                           roles.join(QStringLiteral(", ")));
            auto *pinBrowser = win.findChild<QTextBrowser *>(QStringLiteral("PinDeclarations"));
            allOk &= check(!pinBrowser || (pinBrowser->toPlainText().contains(QStringLiteral("PIN 19")) &&
                                           pinBrowser->toPlainText().contains(QStringLiteral("AblGates.synth"))),
                           "The pin inspector of an ABEL-HDL design reads its CUPL translation",
                           pinBrowser ? pinBrowser->toPlainText().left(300) : QString());
            captureWorkspace(QStringLiteral("fusecraft-abel.png"));
            if (CodeEditor *ed = win.editorForPath(ablPath)) {
                QString broken = QString::fromLatin1(module);
                broken.replace(QStringLiteral("y = a & b;"), QStringLiteral("y = a & c;"));
                // An edit, unlike setPlainText(), leaves the tab modified, so the build saves it.
                QTextCursor all(ed->document());
                all.select(QTextCursor::Document);
                all.insertText(broken);
                win.openFile(ablPath, true);
                win.startCompile(false);
                win.waitForActiveProcess(15000);
                // The front end fails at once; let the finished process report it.
                QElapsedTimer settle;
                settle.start();
                while (win.currentDiagnostics().isEmpty() && settle.elapsed() < 5000) {
                    QApplication::processEvents(QEventLoop::AllEvents, 50);
                    QThread::msleep(10);
                }
                bool sourceDiag = false;
                QStringList seen;
                for (const DiagnosticItem &d : win.currentDiagnostics()) {
                    sourceDiag |= QFileInfo(d.filePath) == QFileInfo(ablPath) && d.line == 7 &&
                                  d.severity == QStringLiteral("Error");
                    seen << QStringLiteral("%1:%2:%3").arg(d.filePath).arg(d.line).arg(d.severity);
                }
                allOk &= check(!win.lastRunSucceeded() && sourceDiag,
                               "An ABEL-HDL error is reported at its line of the .abl source",
                               seen.join(QStringLiteral(", ")) + QStringLiteral(" | ") + win.buildLogText().right(1200));
                QTextCursor restore(ed->document());
                restore.select(QTextCursor::Document);
                restore.insertText(QString::fromLatin1(module));
                win.openFile(ablPath, true);
                win.saveCurrentTab();
            }
        }

        // 7d. File > New Project: each language's template compiles for
        // the g22v10, the g16v8a and, but PALASM, a CPLD. Verilog and VHDL
        // need Yosys and GHDL, as the RTL workflows below.
        {
            const QString previousProject = win.projectPath();
            win.closeProject();
            QTemporaryDir newDir;
            // The pin numbers are the dialog's defaults for each device:
            // none on power, ground or reserved pins.
            DeviceLibrary &library = win.deviceLibrary();
            auto design = [&](const QString &device, const QList<int> &power) {
                NewDesignSpec s = newProjectDefaults(library, device, 2);
                allOk &= checkDefaultPins(library, s, power);
                s.inputs = {{s.inputs.value(0).pinNumber, QStringLiteral("a"), false, QStringLiteral("Input A")},
                            {s.inputs.value(1).pinNumber, QStringLiteral("b"), true, QString()}};
                s.outputs = {{s.outputs.value(0).pinNumber, QStringLiteral("y"), false, QStringLiteral("AND Output")},
                             {s.outputs.value(1).pinNumber, QStringLiteral("z"), true, QString()}};
                return s;
            };
            NewDesignSpec spec = design(QStringLiteral("g22v10"), {12, 24});
            const NewDesignSpec small = design(QStringLiteral("g16v8a"), {10, 20});
            const NewDesignSpec cpld = design(QStringLiteral("f1504plcc44"), {3, 10, 15, 22, 23, 30, 35, 42});
            allOk &= checkNewProjectPinEdits(library);
            struct Case { NewDesignLanguage language; bool run; };
            const Case cases[] = {
                {NewDesignLanguage::Cupl, true},
                {NewDesignLanguage::Abel, true},
                {NewDesignLanguage::Palasm, true},
                {NewDesignLanguage::Verilog, qEnvironmentVariable("FUSECRAFT_SELFTEST_VERILOG") == QStringLiteral("1")},
                {NewDesignLanguage::Vhdl, qEnvironmentVariable("FUSECRAFT_SELFTEST_VHDL") == QStringLiteral("1")}};
            allOk &= check(newDir.isValid(), "Create New Project workspace");
            for (const Case &c : cases) {
                if (!c.run || !newDir.isValid()) continue;
                spec.language = c.language;
                allOk &= checkNewProjectCompiles(win, newDir.path(), spec);
                NewDesignSpec gal = small;
                gal.language = c.language;
                allOk &= checkNewProjectCompiles(win, newDir.path(), gal);
                // PALASM covers PALs and GALs; the others also fit CPLDs.
                if (c.language == NewDesignLanguage::Palasm) continue;
                NewDesignSpec fitted = cpld;
                fitted.language = c.language;
                allOk &= checkNewProjectCompiles(win, newDir.path(), fitted);
            }
            if (!previousProject.isEmpty()) win.openProject(previousProject);
        }

        // 7e. File > New Project from JED/POF: fuse maps compiled here
        // become validated projects; a map without a project target
        // offers HDL.
        if (!examplesDir.isEmpty() && !ToolPaths::findExecutable(QStringLiteral("jedsim")).isEmpty() &&
            !ToolPaths::findExecutable(QStringLiteral("jedcompare")).isEmpty()) {
            const QString previousProject = win.projectPath();
            win.closeProject();
            const QString library = win.deviceLibrary().libraryPath().isEmpty()
                ? ToolPaths::activeDeviceLibrary() : win.deviceLibrary().libraryPath();
            allOk &= checkRecoverProjects(win, examplesDir, library);
            if (!previousProject.isEmpty()) win.openProject(previousProject);
        } else {
            std::fprintf(stdout, "[INFO] jedsim, jedcompare or the test designs missing; skipped New Project from JED/POF.\n");
        }

        // 7f. File > Export Fuse Map As: a map compiled here written as
        // CUPL and Verilog; a refused format; a PAL map read as a device.
        if (!ToolPaths::findExecutable(QStringLiteral("jedsim")).isEmpty() &&
            !ToolPaths::findExecutable(QStringLiteral("cupl")).isEmpty()) {
            const QString library = win.deviceLibrary().libraryPath().isEmpty()
                ? ToolPaths::activeDeviceLibrary() : win.deviceLibrary().libraryPath();
            allOk &= checkExportFuseMap(win, library);
        } else {
            std::fprintf(stdout, "[INFO] jedsim or cupl missing; skipped Export Fuse Map As.\n");
        }

        // 8. Test Wizard-generated .PLD + .SI with Device-Independent Compile & Simulate + Backpin -f
        const QString wizPldPath = QDir(tempDir.path()).filePath(QStringLiteral("WizGates.pld"));
        const QString wizSiPath = QDir(tempDir.path()).filePath(QStringLiteral("WizGates.si"));
        {
            QFile wp(wizPldPath);
            if (wp.open(QIODevice::WriteOnly | QIODevice::Text)) wp.write(generatedPld.toLatin1());
            QFile ws(wizSiPath);
            if (ws.open(QIODevice::WriteOnly | QIODevice::Text)) ws.write(generatedSi.toLatin1());
        }
        win.openFile(wizPldPath, true);
        win.startCompile(true); // Device Independent ("virtual")
        const bool indepDone = win.waitForActiveProcess(15000);
        allOk &= check(indepDone && win.lastRunSucceeded(),
                       "Device-independent (virtual) compile on wizard-generated .PLD",
                       win.buildLogText().right(250));

        if (!ToolPaths::findExecutable(QStringLiteral("csim")).isEmpty()) {
            win.openFile(wizSiPath, true);
            win.startSimulate(true); // Device Independent ("virtual")
            const bool indepSimDone = win.waitForActiveProcess(15000);
            allOk &= check(indepSimDone && win.lastRunSucceeded(),
                           "Device-independent (virtual) simulate on wizard-generated .SI",
                           win.buildLogText().right(250));
        }

        if (!ToolPaths::findExecutable(QStringLiteral("backpin")).isEmpty() && !mergedDl.isEmpty()) {
            BackpinRequest breq;
            breq.sourcePldPath = wizPldPath;
            breq.deviceMnemonic = QStringLiteral("g16v8a");
            breq.libraryPath = mergedDl;
            breq.floatAllPins = true;
            win.openFile(wizPldPath, true);
            win.startBackpin(breq);
            const bool bpDone = win.waitForActiveProcess(15000);
            CodeEditor *reloadedEd = win.editorForPath(wizPldPath);
            allOk &= check(bpDone && win.lastProcessExitCode() == 0 &&
                               QFileInfo::exists(QDir(tempDir.path()).filePath(QStringLiteral("WizGates.bak"))) &&
                               reloadedEd != nullptr,
                           "Backpin -f floats pins, creates .bak backup, and reloads .PLD in editor",
                           win.buildLogText().right(250));

            // Should backpin write only part of the design, Float All Pins
            // and Nodes puts the design back; changed numbers alone are fine.
            allOk &= check(MainWindow::backpinKeptDesign(QStringLiteral("Pin 4 = a;\nPin [5,6] = [b0..1];\ny = a;\n"),
                                                         QStringLiteral("Pin   = a;\nPin   = [b0..1];\ny = a;\n")) &&
                               MainWindow::backpinKeptDesign(QStringLiteral("Pinnode = r;\r\n"),
                                                             QStringLiteral("Pinnode 615 = r;\r\n")) &&
                               !MainWindow::backpinKeptDesign(QStringLiteral("Pin 4 = a;\nNode n;\ny = a;\n"),
                                                              QStringLiteral("Pin   = a;\n")),
                           "Changes of pin and node numbers only are told apart from a cut-off design");
            const QString nodeDir = QDir(tempDir.path()).filePath(QStringLiteral("nodepins"));
            QDir().mkpath(nodeDir);
            const QString nodePld = QDir(nodeDir).filePath(QStringLiteral("NODEPINS.PLD"));
            const QByteArray nodeDesign =
                "Name NodePins; Partno x; Date x; Revision 01; Designer x; Company x; Assembly x; Location x;\r\n"
                "Device f1502plcc44;\r\n"
                "Pin 4 = a;\r\nPin 5 = b;\r\nPin 21 = y;\r\nNode n;\r\n"
                "n = a # b;\r\ny = n & a;\r\n/* end of design */\r\n";
            {
                QFile np(nodePld);
                if (np.open(QIODevice::WriteOnly)) np.write(nodeDesign);
            }
            win.openFile(nodePld, true);
            CodeEditor *nodeEd = win.editorForPath(nodePld);
            const QString nodeText = nodeEd ? nodeEd->toPlainText() : QString();
            win.startPinPlacement(MainWindow::PinPlacement::FloatAll);
            win.waitForActiveProcess(15000);
            QByteArray nodeAfter;
            {
                QFile np(nodePld);
                if (np.open(QIODevice::ReadOnly)) nodeAfter = np.readAll();
            }
            const QByteArray nodeFloated =
                "Name NodePins; Partno x; Date x; Revision 01; Designer x; Company x; Assembly x; Location x;\r\n"
                "Device f1502plcc44;\r\n"
                "Pin   = a;\r\nPin   = b;\r\nPin   = y;\r\nNode n;\r\n"
                "n = a # b;\r\ny = n & a;\r\n/* end of design */\r\n";
            allOk &= check(nodeAfter == nodeFloated && nodeEd &&
                               nodeEd->toPlainText() == QString::fromLatin1(nodeFloated).remove(QLatin1Char('\r')) &&
                               win.lastRunSucceeded() &&
                               !win.findChild<QMessageBox *>(QStringLiteral("backpinRestoredMessage")),
                           "Float All Pins and Nodes floats the pins of a design with a NODE statement",
                           win.buildLogText().right(500) + QString::fromLatin1(nodeAfter));

            // a statement backpin cannot rewrite leaves the design unchanged
            const QByteArray badDesign =
                "Name NodePins; Partno x; Date x; Revision 01; Designer x; Company x; Assembly x; Location x;\r\n"
                "Device f1502plcc44;\r\n"
                "Pin 4 = a\r\nPin 21 = y;\r\ny = a;\r\n";
            {
                QFile np(nodePld);
                if (np.open(QIODevice::WriteOnly)) np.write(badDesign);
            }
            win.startPinPlacement(MainWindow::PinPlacement::FloatAll);
            win.waitForActiveProcess(15000);
            QByteArray badAfter;
            {
                QFile np(nodePld);
                if (np.open(QIODevice::ReadOnly)) badAfter = np.readAll();
            }
            allOk &= check(badAfter == badDesign && !win.lastRunSucceeded() &&
                               win.buildLogText().contains(QStringLiteral("missing semi-colon on line above")) &&
                               !win.findChild<QMessageBox *>(QStringLiteral("backpinRestoredMessage")),
                           "Float All Pins and Nodes leaves a design unchanged that backpin cannot rewrite",
                           win.buildLogText().right(500) + QString::fromLatin1(badAfter));
        }
        // 9. Function out-params: ADDER.PLD drives C1..C3/Carry only through adder_slice()
        const QString adderSrc = examplesDir.isEmpty() ? QString()
                                                       : QDir(examplesDir).filePath(QStringLiteral("ADDER.PLD"));
        if (!adderSrc.isEmpty() && QFileInfo::exists(adderSrc)) {
            const QString adderPld = QDir(tempDir.path()).filePath(QStringLiteral("ADDER.PLD"));
            const QString adderSi = QDir(tempDir.path()).filePath(QStringLiteral("ADDER.si"));
            QFile::copy(adderSrc, adderPld);
            QFile af(adderPld);
            QString adderText;
            if (af.open(QIODevice::ReadOnly)) adderText = QString::fromLatin1(af.readAll());
            const PldDesignSummary adderSum = NewSimDialog::parsePldForSimulation(adderText);
            QStringList outs, ins;
            for (const PldSignalInfo &s : adderSum.signalsList) {
                (s.isOutput ? outs : ins) << s.name;
            }
            const bool rolesOk = outs.contains(QStringLiteral("C1")) && outs.contains(QStringLiteral("C3")) &&
                                 outs.contains(QStringLiteral("Carry")) && outs.contains(QStringLiteral("Z4")) &&
                                 ins.contains(QStringLiteral("X1")) && ins.contains(QStringLiteral("Y4")) &&
                                 ins.size() == 8 && outs.size() == 8;
            allOk &= check(rolesOk, "New .SI wizard maps function out-params (ADDER C1..C3, Carry) to outputs",
                           QStringLiteral("in=[%1] out=[%2]").arg(ins.join(QLatin1Char(',')), outs.join(QLatin1Char(','))));

            QFile sf(adderSi);
            if (sf.open(QIODevice::WriteOnly | QIODevice::Text)) {
                sf.write(NewSimDialog::generateSiTemplate(adderSum, 16).toLatin1());
                sf.close();
            }
            win.openFile(adderPld, true);
            win.startCompile(false);
            win.waitForActiveProcess(15000);
            const bool adderCompiled = win.lastRunSucceeded();
            win.openFile(adderSi, true);
            win.startSimulate(false);
            win.waitForActiveProcess(15000);
            allOk &= check(adderCompiled && win.lastRunSucceeded() && win.currentDiagnostics().isEmpty(),
                           "Wizard-generated ADDER.si simulates with zero csim errors",
                           QStringLiteral("diags=%1 %2").arg(win.currentDiagnostics().size())
                               .arg(win.buildLogText().right(250)));
        }

        // 10. Binary Table Editor + Define/Reference macro output compiles through cupl
        {
            const QString tbl = TableEditorDialog::generateTable(
                NewSimDialog::expandSignalListExpr(QStringLiteral("a, b")),
                NewSimDialog::expandSignalListExpr(QStringLiteral("y1..0")),
                {QStringLiteral("01"), QStringLiteral("10"), QStringLiteral("10"), QStringLiteral("01")});
            const QString macroDef = MacroDialog::formatDefinition(
                QStringLiteral("AND2"), {QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("Y")},
                QStringLiteral("Y = A & B;"));
            const QList<CuplMacroDef> scanned = MacroDialog::scanMacros(macroDef);
            const QString macroRef = scanned.isEmpty()
                                         ? QString()
                                         : MacroDialog::formatReference(
                                               scanned.first(), {QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("z")});
            allOk &= check(scanned.size() == 1 && scanned.first().params.size() == 3 &&
                               macroRef == QStringLiteral("AND2( a, b, z );\n") &&
                               tbl.contains(QStringLiteral("'b'11 => 'b'01;")),
                           "Table editor and macro Define/Reference generate CUPL syntax",
                           macroRef + tbl);

            const QList<CuplMacroDef> shipped = MacroDialog::discoverMacros(QString(), tempDir.path());
            bool hasT7442 = false;
            bool hasCounter = false;
            for (const CuplMacroDef &d : shipped) {
                if (d.name == QStringLiteral("T7442") && d.params.size() == 14) hasT7442 = true;
                if (d.name == QStringLiteral("Ten_Bit_Counter") && d.params.size() == 10) hasCounter = true;
            }
            // WinCUPL's macro libraries, there when wincupl-extract-data
            // has put them in share/fusecraft/Macro
            if (ToolPaths::findMacroDir().isEmpty()) {
                std::fprintf(stdout, "[INFO] no Macro/*.MAC libraries; macro discovery check skipped\n");
            } else {
                allOk &= check(hasT7442 && hasCounter,
                               "Discover Macro/*.MAC libraries (T7442/14, Ten_Bit_Counter/10)",
                               QString::number(shipped.size()));
            }

            const QString tmPld = QDir(tempDir.path()).filePath(QStringLiteral("TBLMAC.PLD"));
            QFile tf(tmPld);
            if (tf.open(QIODevice::WriteOnly | QIODevice::Text)) {
                tf.write(QStringLiteral(
                             "Name TblMac;\nPartno 01;\nDate 01/01/26;\nRevision 01;\nDesigner T;\n"
                             "Company T;\nAssembly None;\nLocation None;\nDevice g16v8a;\n"
                             "Pin 2 = a;\nPin 3 = b;\nPin 12 = y1;\nPin 13 = y0;\nPin 14 = z;\n")
                             .toLatin1());
                tf.write(macroDef.toLatin1());
                tf.write(tbl.toLatin1());
                tf.write(macroRef.toLatin1());
                tf.close();
            }
            win.openFile(tmPld, true);
            win.startCompile(false);
            win.waitForActiveProcess(15000);
            allOk &= check(win.lastRunSucceeded(), "Table + macro generated design compiles with cupl",
                           win.buildLogText().right(300));
        }

        // 11. Projects: the project's design is compiled whichever tab is
        // active; compiling another .PLD offers to make it the project.
        {
            const QString tblMacPld = QDir(tempDir.path()).filePath(QStringLiteral("TBLMAC.PLD"));
            allOk &= check(win.openProject(tempPldPath) &&
                               QFileInfo(win.projectPath()) == QFileInfo(tempPldPath) &&
                               win.windowTitle().contains(QStringLiteral("Project COUNT10")) &&
                               MainWindow::recentProjects().value(0) == win.projectPath() &&
                               QSettings().value(QStringLiteral("project/last")).toString() == win.projectPath(),
                           "Open project: title, recent projects and last project",
                           win.windowTitle());

            win.openFile(tblMacPld, true);
            auto *sidebar = win.findChild<QTreeWidget *>(QStringLiteral("ProjectFiles"));
            bool hasProjectSource = false;
            QStringList sourceNames;
            if (sidebar && sidebar->topLevelItemCount() > 0) {
                auto *sources = sidebar->topLevelItem(0);
                for (int i = 0; i < sources->childCount(); ++i) {
                    auto *source = sources->child(i);
                    sourceNames << source->text(0);
                    hasProjectSource |= QFileInfo(source->data(0, Qt::UserRole).toString()) == QFileInfo(tempPldPath);
                }
            }
            allOk &= check(hasProjectSource,
                           "Sidebar lists the project's files while another design is active", sourceNames.join(QStringLiteral(", ")));

            QStringList asked;
            win.setProjectSwitchPrompt([&asked](const QString &pld) {
                asked << pld;
                return MainWindow::ProjectSwitch::CompileProject;
            });
            win.startCompile(false);
            win.waitForActiveProcess(15000);
            const QString log1 = win.buildLogText();
            allOk &= check(asked == QStringList{QStringLiteral("TBLMAC.PLD")} && win.lastRunSucceeded() &&
                               log1.contains(QStringLiteral("COUNT10.PLD")) && !log1.contains(QStringLiteral("TBLMAC")),
                           "Compile with another .PLD active asks, then compiles the project",
                           asked.join(QLatin1Char(',')) + QLatin1Char(' ') + log1.left(200));

            win.setProjectSwitchPrompt([](const QString &) { return MainWindow::ProjectSwitch::Cancel; });
            win.startCompile(false);
            allOk &= check(win.buildLogText() == log1 && QFileInfo(win.projectPath()) == QFileInfo(tempPldPath),
                           "Cancelling the question compiles nothing");

            win.setProjectSwitchPrompt([](const QString &) {
                return MainWindow::ProjectSwitch::CompileActiveAsProject;
            });
            win.startCompile(false);
            win.waitForActiveProcess(15000);
            allOk &= check(QFileInfo(win.projectPath()) == QFileInfo(tblMacPld) && win.lastRunSucceeded() &&
                               win.buildLogText().contains(QStringLiteral("TBLMAC.PLD")) &&
                               win.windowTitle().contains(QStringLiteral("Project TBLMAC")),
                           "Compiling another .PLD can make it the project",
                           win.windowTitle());
            win.setProjectSwitchPrompt(nullptr);
            auto *badge = win.findChild<QLabel *>(QStringLiteral("StatusBadge"));
            const bool hadResult = badge && badge->text() == QStringLiteral("Build complete");
            win.openProject(tempPldPath);
            allOk &= check(hadResult && badge->text() == QStringLiteral("Ready"),
                           "A different project does not inherit the previous build result");
            win.openProject(tblMacPld);

            {
                MainWindow restored;
                restored.restoreLastProject();
                allOk &= check(QFileInfo(restored.projectPath()) == QFileInfo(tblMacPld),
                               "Last project is reopened at startup", restored.projectPath());
            }

            allOk &= check(win.closeProject() && win.projectPath().isEmpty() &&
                               win.editorForPath(tblMacPld) == nullptr &&
                               !win.windowTitle().contains(QStringLiteral("Project")) &&
                               !QSettings().contains(QStringLiteral("project/last")),
                           "Close project closes its tabs and leaves project mode", win.windowTitle());

            const auto welcomeRecentPaths = [&win] {
                QStringList paths;
                auto *area = win.findChild<QWidget *>(QStringLiteral("WelcomeRecentProjects"));
                if (!area || !area->layout()) return paths;
                for (int i = 0; i < area->layout()->count(); ++i) {
                    auto *button = qobject_cast<QPushButton *>(area->layout()->itemAt(i)->widget());
                    if (button) paths << button->property("projectPath").toString();
                }
                return paths;
            };
            allOk &= check(!welcomeRecentPaths().isEmpty() &&
                               QFileInfo(welcomeRecentPaths().first()) == QFileInfo(tblMacPld),
                           "Welcome recent projects refresh after opening and closing a project");
            QAction *clearRecent = nullptr;
            for (auto *action : win.findChildren<QAction *>())
                if (action->text() == QStringLiteral("Clear Recent Files")) clearRecent = action;
            if (clearRecent) clearRecent->trigger();
            allOk &= check(clearRecent && welcomeRecentPaths().isEmpty(),
                           "Clear Recent Files also removes welcome project buttons");
        }

        if (qEnvironmentVariable("FUSECRAFT_SELFTEST_VERILOG") == QStringLiteral("1")) {
            QTemporaryDir rtlDirectory;
            const QString primary = rtlDirectory.filePath(QStringLiteral("gates.v"));
            QString error;
            VerilogProject rtl = VerilogProject::defaults(primary);
            rtl.top = QStringLiteral("gates");
            rtl.device = QStringLiteral("g22v10");
            rtl.sources << QStringLiteral("leaf module.v");
            const bool ready = rtlDirectory.isValid() && rtl.save(primary, &error) &&
                ProjectAccess::writeFile(primary, "module gates(input a, input b, output y); leaf u(a,b,y); endmodule\n", &error) &&
                ProjectAccess::writeFile(rtlDirectory.filePath(QStringLiteral("leaf module.v")),
                    "module leaf(input a, input b, output y); assign y = a & b; endmodule\n", &error) &&
                ProjectAccess::writeFile(rtlDirectory.filePath(QStringLiteral("gates.pins")), "a : 2\nb : 3\ny : 23\n", &error) &&
                ProjectAccess::writeFile(rtlDirectory.filePath(QStringLiteral("gates.si")),
                    "Name gates; Device g22v10; ORDER: P2, P3, P23; VECTORS:\n0 0 L\n0 1 L\n1 0 L\n1 1 H\n", &error);
            allOk &= check(ready, "Create a multi-source native Verilog project", error);
            if (ready) {
                win.openProject(primary);
                win.openFile(rtlDirectory.filePath(QStringLiteral("leaf module.v")), true);
                win.startCompile();
                win.waitForActiveProcess(60000);
                allOk &= check(win.lastRunSucceeded() &&
                    QFileInfo::exists(rtlDirectory.filePath(QStringLiteral("gates.jed"))) &&
                    QFileInfo::exists(rtlDirectory.filePath(QStringLiteral("gates.abs"))),
                    "Native Compile builds the primary Verilog project from an additional source tab", win.buildLogText());
                if (win.lastRunSucceeded()) {
                    win.startSimulate();
                    win.waitForActiveProcess(30000);
                    allOk &= check(win.lastRunSucceeded(), "Native Verilog output uses the existing ABS simulation workflow", win.buildLogText());
                    auto *pin = win.findChild<QAbstractButton *>(QStringLiteral("SourcePin23"));
                    allOk &= check(pin && pin->text() == QStringLiteral("y"),
                        "Native chip diagram uses original Verilog port names");
                }
                if (win.lastRunSucceeded()) {
                    auto *leaf = win.editorForPath(rtlDirectory.filePath(QStringLiteral("leaf module.v")));
                    if (leaf) {
                        leaf->setPlainText(QStringLiteral("module leaf(input a, input b, output y); assign y = ; endmodule\n"));
                        leaf->document()->setModified(true);
                    }
                    win.startCompile();
                    win.waitForActiveProcess(30000);
                    bool located = false;
                    for (const auto &diagnostic : win.currentDiagnostics())
                        located |= QFileInfo(diagnostic.filePath).fileName() == QStringLiteral("leaf module.v") && diagnostic.line == 1;
                    allOk &= check(!win.lastRunSucceeded() && located,
                        "Verilog diagnostics navigate to source paths containing spaces", win.buildLogText());
                }
                win.closeProject();
            }
        }

        if (qEnvironmentVariable("FUSECRAFT_SELFTEST_VHDL") == QStringLiteral("1")) {
            QTemporaryDir rtlDirectory;
            const QString primary = rtlDirectory.filePath(QStringLiteral("gates.vhd"));
            const QString leafPath = rtlDirectory.filePath(QStringLiteral("leaf entity.vhdl"));
            QString error;
            VerilogProject rtl = VerilogProject::defaults(primary);
            rtl.device = QStringLiteral("g22v10");
            rtl.architecture = QStringLiteral("rtl");
            rtl.generics.insert(QStringLiteral("INVERT_OUTPUT"), QStringLiteral("false"));
            rtl.sources << QFileInfo(leafPath).fileName();
            rtl.librarySources.append({QStringLiteral("common"), QStringLiteral("logic types.vhd")});
            const bool ready = rtlDirectory.isValid() && rtl.save(primary, &error) &&
                ProjectAccess::writeFile(primary,
                    "library ieee; use ieee.std_logic_1164.all;\n"
                    "entity gates is generic(INVERT_OUTPUT : boolean := true); port(a,b: in std_logic; y: out std_logic); end;\n"
                    "architecture rtl of gates is signal value : std_logic; begin\n"
                    "u: entity work.leaf port map(a,b,value); y <= not value when INVERT_OUTPUT else value; end;\n", &error) &&
                ProjectAccess::writeFile(leafPath,
                    "library ieee; use ieee.std_logic_1164.all; library common; use common.logic_types.all;\n"
                    "entity leaf is port(a,b: in std_logic; y: out std_logic); end;\n"
                    "architecture rtl of leaf is signal pair : logic_pair; begin pair <= a & b; y <= pair(0) and pair(1); end;\n", &error) &&
                ProjectAccess::writeFile(rtlDirectory.filePath(QStringLiteral("logic types.vhd")),
                    "library ieee; use ieee.std_logic_1164.all; package logic_types is\n"
                    "subtype logic_pair is std_logic_vector(1 downto 0); end package;\n", &error) &&
                ProjectAccess::writeFile(rtlDirectory.filePath(QStringLiteral("gates.pins")), "a : 2\nb : 3\ny : 23\n", &error) &&
                ProjectAccess::writeFile(rtlDirectory.filePath(QStringLiteral("gates.si")),
                    "Name gates; Device g22v10; ORDER: P2, P3, P23; VECTORS:\n0 0 L\n0 1 L\n1 0 L\n1 1 H\n", &error);
            allOk &= check(ready, "Create a native VHDL project with a dependency library and generic", error);
            if (ready) {
                win.openProject(primary);
                win.openFile(leafPath, true);
                win.startCompile();
                win.waitForActiveProcess(60000);
                allOk &= check(win.lastRunSucceeded() &&
                    QFileInfo::exists(rtlDirectory.filePath(QStringLiteral("gates.jed"))) &&
                    QFileInfo::exists(rtlDirectory.filePath(QStringLiteral("gates.abs"))),
                    "Native Compile synthesizes the primary VHDL project from a dependency tab", win.buildLogText());
                if (win.lastRunSucceeded()) {
                    win.startSimulate();
                    win.waitForActiveProcess(30000);
                    allOk &= check(win.lastRunSucceeded(), "Native VHDL uses ABS simulation with the selected generic", win.buildLogText());
                    auto *pin = win.findChild<QAbstractButton *>(QStringLiteral("SourcePin23"));
                    allOk &= check(pin && pin->text() == QStringLiteral("y"),
                        "Native chip diagram uses original VHDL port names");
                    auto *leaf = win.editorForPath(leafPath);
                    if (leaf) {
                        leaf->setPlainText(QStringLiteral("entity leaf is\n invalid declaration;\nend;\n"));
                        leaf->document()->setModified(true);
                    }
                    win.startCompile();
                    win.waitForActiveProcess(30000);
                    bool located = false;
                    for (const auto &diagnostic : win.currentDiagnostics())
                        located |= QFileInfo(diagnostic.filePath).fileName() == QFileInfo(leafPath).fileName() &&
                                   diagnostic.line == 2 && diagnostic.column > 0;
                    allOk &= check(!win.lastRunSucceeded() && located,
                        "GHDL diagnostics navigate to original source paths containing spaces", win.buildLogText());
                }
                win.closeProject();
            }
        }

        {
            auto *output = win.findChild<QDockWidget *>(QStringLiteral("BuildDiagnosticsDock"));
            if (output) output->hide();
            QMetaObject::invokeMethod(&win, "actionInspectLibraryToc", Qt::DirectConnection);
            win.waitForActiveProcess(15000);
            auto *badge = win.findChild<QLabel *>(QStringLiteral("StatusBadge"));
            allOk &= check(win.lastRunSucceeded() && output && output->isVisible() && badge &&
                               badge->text() == QStringLiteral("Library listed"),
                           "Device-library listing keeps its output open and reports the right operation");
        }

#ifndef FUSECRAFT_APP_STORE
        // 12. User tools: kept in QSettings, shown in the Tools menu and on
        // the toolbar, run with placeholders filled in from the project.
        {
            ToolContext ctx;
            ctx.design = QStringLiteral("/work/my designs/CNT.pld");
            ctx.dir = QStringLiteral("/work/my designs");
            ctx.name = QStringLiteral("CNT");
            ctx.device = QStringLiteral("f1504plcc44");
            ctx.jed = QStringLiteral("/work/my designs/CNT.jed");
            const QStringList expanded = UserTools::expandArguments(
                QStringLiteral("-p $(device) -w \"$(JED)\" --name=$(NAME).bin $(UNKNOWN)"), ctx);
            const QStringList expected = {
                QStringLiteral("-p"), QStringLiteral("f1504plcc44"), QStringLiteral("-w"),
                QStringLiteral("/work/my designs/CNT.jed"), QStringLiteral("--name=CNT.bin"),
                QStringLiteral("$(UNKNOWN)")};
            allOk &= check(expanded == expected, "User tool placeholders expand within quoted arguments",
                           expanded.join(QLatin1Char('|')));

            const QString echoExe = QStringLiteral("/bin/echo");
            const QString sleepExe = QStringLiteral("/bin/sleep");
            UserTool echoTool;
            echoTool.menuName = QStringLiteral("Echo Design");
            echoTool.toolTip = QStringLiteral("Echo the design's files");
            echoTool.command = echoExe;
            echoTool.arguments = QStringLiteral("name=$(NAME) device=$(DEVICE) jed=$(JED)");
            echoTool.onToolbar = true;
            UserTool sleepTool;
            sleepTool.menuName = QStringLiteral("Sleep");
            sleepTool.command = sleepExe;
            sleepTool.arguments = QStringLiteral("30");
            sleepTool.saveFirst = false;
            win.setUserTools({echoTool, sleepTool});

            QToolBar *toolBar = win.findChild<QToolBar *>(QStringLiteral("UserToolsToolBar"));
            const QList<UserTool> reloaded = UserTool::loadFromSettings();
            allOk &= check(reloaded.size() == 2 && reloaded.at(0) == echoTool && reloaded.at(1) == sleepTool &&
                               toolBar && !toolBar->actions().isEmpty() &&
                               toolBar->actions().first()->toolTip() == echoTool.toolTip,
                           "User tools persist and appear on the toolbar");

            if (QFileInfo(echoExe).isExecutable() && QFileInfo(sleepExe).isExecutable()) {
                win.openProject(tempPldPath);
                win.runUserTool(0);
                win.waitForActiveProcess(10000);
                const QString log = win.buildLogText();
                allOk &= check(win.lastRunSucceeded() && log.contains(QStringLiteral("name=COUNT10 device=g16v8a jed=")) &&
                                   log.contains(QStringLiteral("COUNT10.jed"), Qt::CaseInsensitive),
                               "User tool runs with $(NAME), $(DEVICE) and $(JED) of the project",
                               log.right(300));

                win.runUserTool(1);
                QElapsedTimer t;
                t.start();
                QTimer::singleShot(300, &win, [&win]() { win.stopRunningTool(); });
                const bool stopped = win.waitForActiveProcess(10000);
                allOk &= check(stopped && t.elapsed() < 5000 && !win.lastRunSucceeded() &&
                                   win.buildLogText().contains(QStringLiteral("Stopped by the user")),
                               "A running user tool can be stopped",
                               QStringLiteral("%1 ms").arg(t.elapsed()));
#ifdef Q_OS_UNIX
                const QString treeScript = QDir(tempDir.path()).filePath(QStringLiteral("child-tool.sh"));
                const QString childMarker = QDir(tempDir.path()).filePath(QStringLiteral("child-survived"));
                QString scriptError;
                const bool treeReady = ProjectAccess::writeFile(treeScript,
                    "(sleep 1; : > \"$1\") &\necho child-ready\nwait\n", &scriptError);
                allOk &= check(treeReady, "Create compiler descendant cancellation fixture", scriptError);
                if (treeReady) {
                    UserTool treeTool;
                    treeTool.menuName = QStringLiteral("Compiler descendants");
                    treeTool.command = QStringLiteral("/bin/sh");
                    treeTool.arguments = QStringLiteral("\"%1\" \"%2\"").arg(treeScript, childMarker);
                    win.setUserTools({treeTool});
                    win.runUserTool(0);
                    bool childStarted = false;
                    QTimer::singleShot(300, &win, [&win, &childStarted] {
                        childStarted = win.buildLogText().contains(QStringLiteral("child-ready"));
                        win.stopRunningTool();
                    });
                    win.waitForActiveProcess(10000);
                    QEventLoop pause;
                    QTimer::singleShot(1300, &pause, &QEventLoop::quit);
                    pause.exec();
                    allOk &= check(childStarted && !QFileInfo::exists(childMarker),
                        "Stop terminates compiler descendant processes");
                }
#endif
                win.closeProject();
            } else {
                std::fprintf(stdout, "[INFO] /bin/echo or /bin/sleep missing; skipped running user tools.\n");
            }
            win.setUserTools({});
            allOk &= check(UserTool::loadFromSettings().isEmpty() && toolBar && toolBar->isHidden(),
                           "Removing all user tools empties and hides the toolbar");
        }

#else
        allOk &= check(win.findChild<QToolBar *>(QStringLiteral("UserToolsToolBar"))->actions().isEmpty(),
                       "App Store build has no external tool actions");
#endif

        // 13. Float All Pins and Nodes, then compile (the fitter places the
        // pins), then Assign Pins and Pinnodes, on an ATF1504 example.
        const QString jkSrc = examplesDir.isEmpty() ? QString()
                                                    : QDir(examplesDir).filePath(QStringLiteral("JKTEST.PLD"));
        if (!jkSrc.isEmpty() && QFileInfo::exists(jkSrc) &&
            !ToolPaths::findExecutable(QStringLiteral("backpin")).isEmpty() &&
            !ToolPaths::findExecutable(QStringLiteral("fit1504")).isEmpty()) {
            const QString jkDir = QDir(tempDir.path()).filePath(QStringLiteral("pins"));
            QDir().mkpath(jkDir);
            const QString jkPld = QDir(jkDir).filePath(QStringLiteral("JKTEST.PLD"));
            QFile::copy(jkSrc, jkPld);
            QFile::setPermissions(jkPld, QFile::ReadOwner | QFile::WriteOwner);
            static const QRegularExpression numberedPin(QStringLiteral("^\\s*PIN\\s+\\d+\\s*=\\s*\\w+"),
                                                        QRegularExpression::CaseInsensitiveOption |
                                                            QRegularExpression::MultilineOption);
            auto numberedPins = [](const QString &text) {
                int n = 0;
                for (auto it = numberedPin.globalMatch(text); it.hasNext(); it.next()) ++n;
                return n;
            };

            win.openProject(jkPld);
            CodeEditor *jkEd = win.editorForPath(jkPld);
            const QString original = jkEd ? jkEd->toPlainText() : QString();
            const MainWindow::PinPlacementPlan early = win.planPinPlacement(MainWindow::PinPlacement::AssignPinsAndNodes);
            allOk &= check(early.error.contains(QStringLiteral("Device Dependent Compile")),
                           "Assign Pins before a compile explains that the fitter's placements are missing",
                           early.error);

            win.startPinPlacement(MainWindow::PinPlacement::FloatAll);
            win.waitForActiveProcess(15000);
            const QString floated = jkEd ? jkEd->toPlainText() : QString();
            allOk &= check(win.lastProcessExitCode() == 0 && numberedPins(original) == 4 &&
                               numberedPins(floated) == 0 && floated.contains(QStringLiteral("CLK")) &&
                               QFileInfo::exists(QDir(jkDir).filePath(QStringLiteral("JKTEST.bak"))) &&
                               !jkEd->document()->isModified(),
                           "Float All Pins and Nodes removes the pin numbers and reloads the design",
                           win.buildLogText().right(300));
            jkEd->undo();
            const bool undoOk = jkEd->toPlainText() == original;
            jkEd->redo();
            allOk &= check(undoOk && jkEd->toPlainText() == floated && !jkEd->document()->isModified(),
                           "Undo brings back the design as it was before backpin");

            win.startCompile(false);
            win.waitForActiveProcess(30000);
            allOk &= check(win.lastRunSucceeded() && QFileInfo::exists(QDir(jkDir).filePath(QStringLiteral("JKTEST.pin"))),
                           "Floated ATF1504 design compiles and the fitter places its pins",
                           win.buildLogText().right(300));

            win.startPinPlacement(MainWindow::PinPlacement::AssignPinsAndNodes);
            win.waitForActiveProcess(15000);
            const QString assigned = jkEd->toPlainText();
            allOk &= check(win.lastProcessExitCode() == 0 && numberedPins(assigned) == 4 &&
                               !QFileInfo::exists(QDir(jkDir).filePath(QStringLiteral("JKTEST.plc"))) &&
                               win.buildLogText().contains(QStringLiteral("JKTEST.pin")),
                           "Assign Pins and Pinnodes writes the fitter's pin numbers back",
                           win.buildLogText().right(400));

            win.startCompile(false);
            win.waitForActiveProcess(30000);
            win.startPinPlacement(MainWindow::PinPlacement::AssignPinsOnly);
            win.waitForActiveProcess(15000);
            allOk &= check(win.lastProcessExitCode() == 0 && jkEd->toPlainText() == assigned,
                           "Assign Pins Only keeps the assigned design unchanged",
                           win.buildLogText().right(300));
            win.closeProject();
        } else {
            std::fprintf(stdout, "[INFO] JKTEST.PLD, backpin or fit1504 missing; skipped pin placement test.\n");
        }
    } else if (allowMissingTools) {
        std::fprintf(stdout, "[INFO] Sibling 'cupl' binary not found; skipped live compile step (allowed).\n");
    } else {
        allOk &= check(false, "Live compile/simulate steps require sibling 'cupl'");
    }

    allOk &= checkHelp();
    allOk &= checkAboutThirdParty();

    // The checks of the waveform editor itself (src/gui/waveform), with
    // settings of their own.
    allOk &= check(runWaveformSelfTest() == 0, "Waveform editor self-test passes");

    if (allOk) {
        std::fprintf(stdout, "=== fusecraft --self-test PASSED ===\n");
        return 0;
    }
    std::fprintf(stderr, "=== fusecraft --self-test FAILED ===\n");
    return 1;
}

} // namespace SelfTest

#ifdef FUSECRAFT_APP_STORE
namespace SelfTest {
int runSandboxWorkflow(const QString &folder, bool restoreOnly) {
    if (!check(ProjectAccess::enabled(), "Workflow is running in the App Sandbox")) return 1;
    MainWindow window;
    window.show();
    window.compilerOptions() = CompilerOptions{};
    window.simulatorOptions() = SimulatorOptions{};
    const QDir directory(folder);
    const QString probePath = directory.filePath(QStringLiteral("permission-probe"));
    if (!restoreOnly) {
        QFile denied(probePath);
        if (!check(!denied.open(QIODevice::ReadOnly), "Project is inaccessible before folder authorization")) return 1;
    }
    QString error;
    if (!check(ProjectAccess::ensureDirectory(folder, &window, &error, !restoreOnly),
               restoreOnly ? "Project permission restored without a dialog" : "Project folder authorized", error)) return 1;
    QFile probe(probePath);
    if (!check(probe.open(QIODevice::ReadOnly) && probe.readAll() == "FuseCraft sandbox probe\n",
               "Authorized folder probe is readable")) return 1;
    QFile outside(folder + QStringLiteral("-unrelated/permission-probe"));
    if (!check(!outside.open(QIODevice::ReadOnly), "Unrelated folder remains inaccessible")) return 1;
    // App Review guideline 2.4.5: HOME is the private container, which
    // users do not see; no document or build result is written there, and
    // file dialogs start in the real home folder instead.
    const QString container = QDir::cleanPath(QDir::homePath());
    if (!check(!ProjectAccess::ensureFile(QDir(container).filePath(QStringLiteral("untitled.pld")), &window,
                                          nullptr, false, true) &&
               !ProjectAccess::ensureDirectory(container, &window, nullptr, false, true) &&
               ProjectAccess::ensureFile(QDir(container).filePath(QStringLiteral("untitled.pld")), &window,
                                         nullptr, false, false) &&
               ProjectAccess::ensureDirectory(QDir::tempPath(), &window, nullptr, false, true) &&
               ProjectAccess::privateFolder() == container && ProjectAccess::homeFolder() != container &&
               !ProjectAccess::containsPath(container, ProjectAccess::startFolder()),
               "Documents are not written to the private container", ProjectAccess::startFolder())) return 1;

    const QString pld = directory.filePath(QStringLiteral("workflow.pld"));
    auto create = [&](const QString &name, const QByteArray &text) {
        QFile file(directory.filePath(name));
        if (restoreOnly) return file.open(QIODevice::ReadOnly) && file.readAll() == text;
        return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(text) == text.size();
    };
    if (!check(create(QStringLiteral("workflow.pld"),
        "Name workflow;\nDevice g22v10;\nPin 1 = a;\nPin 2 = b;\nPin 23 = y;\n$include logic.inc\n") &&
        create(QStringLiteral("logic.inc"), "y = a & b;\n") &&
        create(QStringLiteral("workflow.si"), "ORDER: a, b, y;\nVECTORS:\n00 L\n01 L\n10 L\n11 H\n"),
        "Project sources and include are preserved")) return 1;

    if (!check(window.openProject(pld), "Open project through the native IDE")) return 1;
    window.startCompile();
    if (!check(window.waitForActiveProcess(30000) && window.lastRunSucceeded(),
        "Compile with include and generate JEDEC", window.buildLogText())) return 1;
    window.startSimulate();
    if (!check(window.waitForActiveProcess(30000) && window.lastRunSucceeded(),
        "Simulate from the native IDE", window.buildLogText())) return 1;
    if (!check(QFileInfo(directory.filePath(QStringLiteral("workflow.jed"))).size() > 0 &&
               QFileInfo(directory.filePath(QStringLiteral("workflow.wo"))).size() > 0,
               "JEDEC and waveform artifacts are readable")) return 1;

    if (!check(create(QStringLiteral("nested.pld"),
        "Name nested;\nDevice f1502plcc44;\nPin 4 = a;\nPin 5 = b;\nPin 8 = y;\ny = a & b;\n") &&
        create(QStringLiteral("nested.si"), "ORDER: a, b, y;\nVECTORS:\n00 L\n01 L\n10 L\n11 H\n"),
        "Nested fitter project is preserved")) return 1;
    if (!window.openProject(directory.filePath(QStringLiteral("nested.pld")))) return 1;
    window.startCompile();
    if (!check(window.waitForActiveProcess(60000) && window.lastRunSucceeded() &&
               QFileInfo(directory.filePath(QStringLiteral("nested.jed"))).size() > 0,
               "Compiler launches the ATF1502 fitter with folder access", window.buildLogText())) return 1;

    TimingSimulationOptions bundled;
    TimingSimulationRunner::discoverIcarus(&bundled);
    const QDir helpers(QDir(QCoreApplication::applicationDirPath())
        .absoluteFilePath(QStringLiteral("../Helpers")));
    const QString bundledCompiler = QFileInfo(helpers.filePath(QStringLiteral("icarus-iverilog"))).canonicalFilePath();
    const QString bundledSimulator = QFileInfo(helpers.filePath(QStringLiteral("icarus-vvp"))).canonicalFilePath();
    if (!check(!bundledCompiler.isEmpty() && !bundledSimulator.isEmpty() &&
               QFileInfo(bundled.iverilogProgram).canonicalFilePath() == bundledCompiler &&
               QFileInfo(bundled.vvpProgram).canonicalFilePath() == bundledSimulator,
               "Sandbox timing uses the bundled compiler and simulator")) return 1;
    const QString recording = directory.filePath(restoreOnly
        ? QStringLiteral("nested-restored-timing.vcd") : QStringLiteral("nested-timing.vcd"));
    if (!check(window.startTimingSimulation(100000, &error, recording),
               "Start timing simulation with the authorized project folder", error)) return 1;
    if (!check(window.waitForActiveProcess(60000) && window.lastRunSucceeded(),
               "Bundled timing helpers fit and simulate with inherited folder access",
               window.buildLogText())) return 1;
    const auto *timed = window.findChild<TimedWaveformView *>();
    if (!check(timed && timed->document() && timed->document()->filePath == recording &&
               timed->document()->endTime > 0,
               "Sandbox timing automatically opens the generated VCD")) return 1;

    if (!check(create(QStringLiteral("xctiming.pld"),
        "Name xctiming;\nDevice xc9536xlpc44;\nPin 1 = clk;\nPin 2 = a;\nPin 19 = q;\nq.d = a;\nq.ck = clk;\n") &&
        create(QStringLiteral("xctiming.si"), "ORDER: clk, a, q;\nVECTORS:\n00X\n01X\nC1X\n00X\nC0X\n"),
        "XC9500XL timing project is preserved")) return 1;
    if (!window.openProject(directory.filePath(QStringLiteral("xctiming.pld")))) return 1;
    const QString xcRecording = directory.filePath(restoreOnly
        ? QStringLiteral("xc-restored-timing.vcd") : QStringLiteral("xc-timing.vcd"));
    if (!check(window.startTimingSimulation(100000, &error, xcRecording) &&
               window.waitForActiveProcess(60000) && window.lastRunSucceeded(),
               "Sandbox XC9500XL timing uses the packaged fitter and cell library",
               error + window.buildLogText())) return 1;
    if (!check(timed && timed->document() && timed->document()->filePath == xcRecording &&
               timed->document()->endTime > 0,
               "Sandbox XC9500XL timing opens its recording")) return 1;
    if (!check(!outside.open(QIODevice::ReadOnly),
               "Timing helpers do not broaden the application's folder access")) return 1;

    {
        // The waveform editor runs in the application, with its grants.
        WaveformWindow waveforms;
        QString log;
        const QString vectors = directory.filePath(QStringLiteral("workflow.si"));
        const bool exported = waveforms.openDocument(vectors, &error) &&
            waveforms.runSimulation(true, false, &log) &&
            waveforms.waveformEditor()->exportPng(directory.filePath(QStringLiteral("workflow.png")), &error);
        if (!check(exported, "The waveform editor compiles, simulates and exports the waveform", log + error)) return 1;
    }

    return 0;
}

int runSandboxFileWorkflow(const QString &file) {
    if (!check(ProjectAccess::enabled(), "File workflow is running in the App Sandbox")) return 1;
    QString error;
    if (!check(ProjectAccess::ensureFile(file, nullptr, &error, false, true),
               "Selected file is accessible without a folder picker", error)) return 1;
    const QString folder = QFileInfo(file).absolutePath();
    QFile neighbor(QDir(folder).filePath(QStringLiteral("permission-probe")));
    if (!check(!ProjectAccess::ensureDirectory(folder, nullptr, nullptr, false) &&
               !neighbor.open(QIODevice::ReadOnly), "File selection does not grant its neighboring files")) return 1;
    MainWindow window;
    if (!check(window.openFile(file), "Open the selected file in the native IDE")) return 1;
    window.currentEditor()->document()->setModified(true);
    if (!check(window.saveCurrentTab(), "Save the selected file atomically")) return 1;
    if (!check(!neighbor.open(QIODevice::ReadOnly), "Atomic saving preserves the file-only scope")) return 1;

    {
        WaveformWindow waveforms;
        const bool saved = waveforms.openDocument(file, &error) && waveforms.saveDocument(&error);
        if (!check(saved && !ProjectAccess::ensureDirectory(folder, nullptr, nullptr, false) &&
                   !neighbor.open(QIODevice::ReadOnly),
                   "The waveform editor saves the selected file without gaining sibling access", error)) return 1;
    }
    return 0;
}
}
#endif
