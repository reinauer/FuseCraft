// SPDX-License-Identifier: BSD-2-Clause
#include "timing_runner.h"
#include "timing_stimulus.h"
#include "vcd_document.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTimer>

#include <cstdio>

namespace {
int failures = 0;
void check(bool value, const char *message, const QString &detail = {}) {
    if (value) return;
    std::fprintf(stderr, "FAIL: %s %s\n", message, qPrintable(detail));
    ++failures;
}
bool put(const QString &path, const QByteArray &data) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}
QByteArray get(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
bool run(TimingSimulationRunner &runner, const TimingSimulationOptions &options, const SimDocument &doc,
         int cancel, QString *error) {
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    bool success = false;
    const auto done = QObject::connect(&runner, &TimingSimulationRunner::finished, &loop,
        [&](bool ok, const QString &, const QString &message) { success = ok; *error = message; loop.quit(); });
    QObject::connect(&guard, &QTimer::timeout, &loop, [&] { runner.cancel(); *error = QStringLiteral("Test timed out"); loop.quit(); });
    const auto phase = QObject::connect(&runner, &TimingSimulationRunner::phaseChanged, &loop, [&](const QString &label) {
        if (cancel == 2 && label == QStringLiteral("Simulating timing"))
            QTimer::singleShot(100, &runner, &TimingSimulationRunner::cancel);
    });
    const bool started = runner.start(options, doc, error);
    if (started && runner.isRunning()) {
        if (cancel == 1) QTimer::singleShot(0, &runner, &TimingSimulationRunner::cancel);
        guard.start(120000);
        loop.exec();
    }
    QObject::disconnect(done);
    QObject::disconnect(phase);
    return started && success;
}
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const QStringList arguments = app.arguments();
    if (arguments.size() >= 3 && arguments[1] == QStringLiteral("--inspect-rtl-snapshot")) {
        check(get(QStringLiteral("sub/inner.vh")) == "local include\n", "snapshot nested header");
        check(!QFileInfo::exists(QStringLiteral("inner.vh")), "snapshot excludes shadowed project header");
        check(get(QStringLiteral("fallback.vh")) == "project fallback\n", "snapshot project fallback");
        check(get(QStringLiteral("includes/configured.vh")) == "configured include\n", "snapshot include directory");
        check(get(QStringLiteral("shared.vh")) == "absolute include\n", "snapshot absolute header");
        check(get(QStringLiteral("sub/outer.vh")).contains("`include \"../shared.vh\""),
              "snapshot absolute include rewrite", QString::fromUtf8(get(QStringLiteral("sub/outer.vh"))));
        if (!failures) std::puts("VERILOG_SNAPSHOT_OK");
        // This helper inspects the snapshot without invoking synthesis.
        return 1;
    }
    if (arguments.size() >= 3 && arguments[1] == QStringLiteral("--crlf-compiler")) {
        QProcess compiler;
        compiler.setProcessChannelMode(QProcess::ForwardedChannels);
        compiler.start(arguments[2], arguments.mid(3));
        if (!compiler.waitForFinished(120000) || compiler.exitStatus() != QProcess::NormalExit) return 1;
        if (compiler.exitCode()) return compiler.exitCode();
        const QStringList reports = QDir::current().entryList({QStringLiteral("*.fit")}, QDir::Files);
        if (reports.size() != 1) return 1;
        QByteArray report = get(reports.first());
        report.replace("\r\n", "\n");
        report.replace("\n", "\r\n");
        return put(reports.first(), report) ? 0 : 1;
    }
    if (argc < 3) { std::fprintf(stderr, "usage: timing_simulation_test source-root tool-directory [icarus-prefix]\n"); return 2; }
    QString error;
    TimingNetlist parsed;
    const QString interface = QStringLiteral("module \\module (clk, \\input , d0, d1, io, y);\n"
        "input clk; input \\input ; input d0; input d1; inout io; output y; endmodule\n");
    check(parseTimingNetlist(interface, &parsed, &error) && parsed.module == QStringLiteral("module") && parsed.ports.size() == 6,
          "escaped scalar module and port names", error);
    SimDocument stimulus;
    check(stimulus.loadSiText(QStringLiteral("Name test; FIELD data = [!d0,d1];\n"
        "ORDER: !clk, input, data, io, y;\nBASE: binary;\nVECTORS:\nC 1 01 0 X\nK 0 10 H H\n"), QString(), &error),
          "load active-low FIELD and scalar stimulus", error);
    TimingStimulus generated;
    check(makeTimingStimulus(stimulus, parsed, {100000, QStringLiteral("test.timing.vcd")}, &generated, &error),
          "generate clock and field stimulus", error);
    check(generated.durationPs == 200000 && generated.verilog.contains(QStringLiteral("$dumpvars(0, __fusecraft_dut)")) &&
              generated.verilog.contains(QStringLiteral("__fusecraft_drive_0 = 1'b1;")) &&
              generated.verilog.contains(QStringLiteral("#25000;")) && generated.verilog.contains(QStringLiteral("#50000;")) &&
              generated.verilog.contains(QStringLiteral("__fusecraft_drive_4 = 1'bz;")),
          "clock pulse phases and inout release are represented");
    SimDocument preload = stimulus;
    preload.setPinState(0, QStringLiteral("clk"), QLatin1Char('P'));
    check(!makeTimingStimulus(preload, parsed, {100000, QStringLiteral("test.vcd")}, &generated, &error) &&
              error.contains(QStringLiteral("preload")), "preload without a fitted mapping is rejected", error);
    check(!makeTimingStimulus(stimulus, parsed, {5, QStringLiteral("test.vcd")}, &generated, &error),
          "fractional quarter-cycle periods are rejected");
    TimingNetlist invalid;
    check(!parseTimingNetlist(QStringLiteral("module bad(a); input [3:0] a; endmodule"), &invalid, &error),
          "unsupported vector port interfaces are rejected");
    check(!parseTimingNetlist(QStringLiteral("module bad(a,a); input a; endmodule"), &invalid, &error),
          "duplicate port interfaces are rejected");

    TimingNetlist mapped;
    check(parseTimingNetlist(QStringLiteral(
        "// FUSECRAFT_PRELOAD 19 q\n// FUSECRAFT_REGISTER FB1_1 q\n"
        "module mapped(clk,d,q); input clk; input d; inout q;\n"
        "task fusecraft$preload; input integer pin; input value; begin end endtask\nendmodule\n"),
        &mapped, &error) && mapped.ports.size() == 3 && mapped.preload.size() == 1,
        "task arguments are not module ports and raw preload metadata is retained", error);
    TimingNetlist keywordPort;
    check(parseTimingNetlist(QStringLiteral(
        "module keyword(clk, \\task , \\function );\ninput clk; inout \\task ; output \\function ;\n"
        "    task fusecraft$preload; input value; begin end endtask\nendmodule\n"), &keywordPort, &error) &&
          keywordPort.ports.size() == 3, "escaped task and function port names remain valid", error);
    SimDocument raw;
    check(raw.loadSiText(QStringLiteral("Name raw;\nORDER: clk,d,!q;\n"
        "VECTORS:\nP01\n$REPEAT 2\nPNN\n00X\n"), {}, &error), "parse preload and repeat rows", error);
    check(raw.vectors.size() == 4 && raw.vectors[0].sourceLine == 4 && raw.vectors[1].sourceLine == 6 &&
          raw.vectors[2].sourceLine == 6 && raw.vectors[3].sourceLine == 7,
          "diagnostic source lines retain repeated-vector provenance");
    check(makeTimingStimulus(raw, mapped, {100000, QStringLiteral("raw.vcd")}, &generated, &error) &&
          generated.verilog.count(QStringLiteral(".fusecraft$preload_begin()")) == 1 &&
          generated.verilog.count(QStringLiteral(".fusecraft$preload_end()")) == 1 &&
          generated.verilog.contains(QStringLiteral(".fusecraft$preload(19, 1'b1)")) &&
          !generated.verilog.contains(QStringLiteral(".fusecraft$preload(19, 1'b0)")) &&
          generated.verilog.contains(QStringLiteral("__fusecraft_drive_2 = 1'bz")),
          "consecutive preload vectors retain raw Q polarity and release the pad", error);
    raw.setPinState(0, QStringLiteral("q"), QLatin1Char('X'));
    check(makeTimingStimulus(raw, mapped, {100000, QStringLiteral("raw.vcd")}, &generated, &error) &&
          generated.verilog.contains(QStringLiteral(".fusecraft$preload(19, 1'bx)")), "unknown register preload is retained", error);

    // ispMACH 4000: the preload tasks FuseCraft adds to machfitr's netlist,
    // the same text as FuseCraft Web's (tests/webcupl_timing_stimulus.ts).
    // A Windows checkout may turn the fixtures' line ends into CRLF.
    const QDir fixtures(QDir(QString::fromLocal8Bit(argv[1])).filePath(QStringLiteral("tests/timing")));
    const auto fixture = [&fixtures](const char *name) {
        return QString::fromUtf8(get(fixtures.filePath(QString::fromLatin1(name))))
            .replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    };
    const QString lc4kFitted = fixture("lc4k_preload.vo");
    const QString lc4kPreloaded = addLc4kPreload(lc4kFitted);
    check(!lc4kFitted.isEmpty() && lc4kPreloaded == fixture("lc4k_preload_expected.vo"),
          "ispMACH 4000 netlists gain the preload tasks of the storage that drives pins", lc4kPreloaded);
    check(addLc4kPreload(lc4kPreloaded) == lc4kPreloaded && addLc4kPreload(interface) == interface,
          "preload tasks are added once and only to ispMACH 4000 netlists");
    TimingNetlist lc4kMapped;
    check(parseTimingNetlist(lc4kPreloaded, &lc4kMapped, &error) && lc4kMapped.preload.size() == 2 &&
              lc4kMapped.preload[0].pin == 14 && lc4kMapped.preload[0].name == QStringLiteral("q") &&
              lc4kMapped.preload[1].pin == 15 && lc4kMapped.registers.value(QStringLiteral("A14$latch")) == QStringLiteral("l") &&
              lc4kMapped.ports.size() == 5,
          "ispMACH 4000 preload metadata names pins and registers", error);

    QTemporaryDir temp;
    check(temp.isValid(), "temporary timing project");
    if (!temp.isValid()) return 1;
    const QDir dir(temp.path());
    const QDir tools(QString::fromLocal8Bit(argv[2]));
    TimingSimulationOptions options;
    options.sourcePath = dir.filePath(QStringLiteral("timed.pld"));
    options.simulationPath = dir.filePath(QStringLiteral("timed.si"));
    options.outputPath = dir.filePath(QStringLiteral("timed.timing.vcd"));
    options.compilerProgram = tools.filePath(QStringLiteral("cupl"));
#ifdef Q_OS_WIN
    options.compilerProgram += QStringLiteral(".exe");
#endif
    options.libraryPath = tools.filePath(QStringLiteral("../share/fusecraft/fusecraft.dl"));
    options.cellsPath = QDir(QString::fromLocal8Bit(argv[1])).filePath(QStringLiteral("src/fit150x/atf150x_cells.v"));
    options.compilerArguments = {QStringLiteral("-j"), QStringLiteral("-m4"), QStringLiteral("-u"), options.libraryPath};
    if (argc > 3) {
        const QDir prefix(QString::fromLocal8Bit(argv[3]));
        options.iverilogProgram = prefix.filePath(QStringLiteral("bin/iverilog"));
        options.vvpProgram = prefix.filePath(QStringLiteral("bin/vvp"));
#ifdef Q_OS_WIN
        options.iverilogProgram += QStringLiteral(".exe");
        options.vvpProgram += QStringLiteral(".exe");
#endif
        options.iverilogBase = prefix.filePath(QStringLiteral("lib/ivl"));
    }
    TimingSimulationRunner::discoverIcarus(&options);
    if (options.iverilogProgram.isEmpty() || options.vvpProgram.isEmpty()) {
        std::puts("SKIP: install Icarus Verilog for timed pipeline checks");
        return failures ? 1 : 0;
    }
    const QByteArray source = "Name timed; Device f1502plcc44;\nproperty atmel {Verilog_sim = OFF};\n$include logic.inc\n";
    const QByteArray logic = "pin 43 = clk; pin 4 = a; pin 5 = b; pin 6 = en;\n"
        "pin 16 = y; pin 17 = q; pin 18 = z;\ny = a & b; q.d = a; q.ck = clk; z = a; z.oe = en;\n";
    const QString si = QStringLiteral("Name timed; Device f1502plcc44;\nORDER: clk,a,b,en,y,q,z;\nVECTORS:\n"
        "0 0 1 1 X X X\n0 1 1 1 X X X\nC 1 1 1 X X X\n0 1 1 0 X X Z\n0 1 1 1 X X X\n");
    check(put(options.sourcePath, source) && put(dir.filePath(QStringLiteral("logic.inc")), logic) &&
              put(options.simulationPath, si.toUtf8()), "write timing project");
    check(stimulus.loadSiText(si, options.simulationPath, &error), "load timing vectors", error);
    const QByteArray previous = "previous project artifact\n";
    put(dir.filePath(QStringLiteral("timed.jed")), previous);
    put(dir.filePath(QStringLiteral("timed.fit")), previous);
    TimingSimulationRunner runner;
    {
        const QDir rtl(dir.filePath(QStringLiteral("rtl")));
        check(QDir().mkpath(rtl.filePath(QStringLiteral("sub"))) &&
                  QDir().mkpath(rtl.filePath(QStringLiteral("includes"))),
              "create nested Verilog include folders");
        TimingSimulationOptions snapshot = options;
        snapshot.projectDirectory = rtl.absolutePath();
        snapshot.sourcePath = rtl.filePath(QStringLiteral("top.v"));
        snapshot.outputPath = rtl.filePath(QStringLiteral("snapshot.vcd"));
        snapshot.compilerProgram = QCoreApplication::applicationFilePath();
        snapshot.compilerArguments = {QStringLiteral("--inspect-rtl-snapshot"),
            QStringLiteral("--include"), QStringLiteral("includes")};
        const QString absoluteHeader = QDir(QFileInfo(rtl.path()).canonicalFilePath()).filePath(QStringLiteral("shared.vh"));
        const QByteArray header = "`include \"inner.vh\"\n`include \"fallback.vh\"\n"
            "`include \"configured.vh\"\n`include \"" + absoluteHeader.toUtf8() + "\"\n";
        check(put(snapshot.sourcePath, "`include \"sub/outer.vh\"\n") &&
                  put(rtl.filePath(QStringLiteral("sub/outer.vh")), header) &&
                  put(rtl.filePath(QStringLiteral("sub/inner.vh")), "local include\n") &&
                  put(rtl.filePath(QStringLiteral("inner.vh")), "wrong project include\n") &&
                  put(rtl.filePath(QStringLiteral("fallback.vh")), "project fallback\n") &&
                  put(rtl.filePath(QStringLiteral("includes/configured.vh")), "configured include\n") &&
                  put(rtl.filePath(QStringLiteral("shared.vh")), "absolute include\n"),
              "write nested Verilog include fixture");
        check(!run(runner, snapshot, stimulus, 0, &error) &&
                  runner.log().contains(QStringLiteral("VERILOG_SNAPSHOT_OK")),
              "Verilog snapshots resolve nested includes before project and configured fallbacks",
              error + runner.log());
        check(get(rtl.filePath(QStringLiteral("sub/outer.vh"))) == header,
              "snapshot include rewriting preserves the original header");
    }
    const SimDocument physicalStimulus = [&] {
        SimDocument doc;
        doc.loadSiText(QStringLiteral("Name test; FIELD data = [!d0,d1];\n"
            "ORDER: !clk, input, data, io, y;\nBASE: binary;\nVECTORS:\nC 1 01 0 X\nK 0 10 H H\n"), QString());
        return doc;
    }();
    const QByteArray artifact = "`timescale 1ns/1ps\nmodule \\module (clk, \\input , d0, d1, io, y);\n"
        "input clk; input \\input ; input d0; input d1; inout io; output y;\n"
        "atf150x_ibuf buffer (.pad(clk), .o(y));\n"
        // Windows simulator output uses CRLF, including accepted SDF notices.
        "initial $write(\"SDF WARNING: artifact.sdo:1: TIMINGCHECK not supported.\\r\\n\");\n"
        "`ifdef FUSECRAFT_SDF_ANNOTATE\ninitial $sdf_annotate(\"artifact.sdo\");\n`endif\nendmodule\n";
    const QByteArray delay = "(DELAYFILE (SDFVERSION \"3.0\") (DESIGN \"module\") (TIMESCALE 1ns)\n"
        "(CELL (CELLTYPE \"atf150x_ibuf\") (INSTANCE buffer)\n"
        "(DELAY (ABSOLUTE (IOPATH pad o (7:7:7) (7:7:7))))))\n";
    TimingSimulationOptions artifactOptions = options;
    artifactOptions.netlistPath = dir.filePath(QStringLiteral("artifact.vo"));
    artifactOptions.sdfPath = dir.filePath(QStringLiteral("artifact.sdo"));
    artifactOptions.outputPath = dir.filePath(QStringLiteral("artifact.timing.vcd"));
    put(artifactOptions.netlistPath, artifact);
    put(artifactOptions.sdfPath, delay);
    const bool physicalRun = run(runner, artifactOptions, physicalStimulus, false, &error);
    check(physicalRun, "simulate escaped ports and physical ORDER polarity", error + runner.log());
    VcdDocument physical;
    if (physicalRun && physical.loadFile(artifactOptions.outputPath, &error)) {
        const auto clock = physical.matchingSignals({QStringLiteral("clk")});
        const auto d0 = physical.matchingSignals({QStringLiteral("d0")});
        const auto d1 = physical.matchingSignals({QStringLiteral("d1")});
        const auto io = physical.matchingSignals({QStringLiteral("io")});
        check(!clock.isEmpty() && !d0.isEmpty() && !d1.isEmpty() && !io.isEmpty(), "physical test ports recorded");
        if (!clock.isEmpty() && !d0.isEmpty() && !d1.isEmpty() && !io.isEmpty()) {
            check(physical.valueAt(clock[0], 0) == QStringLiteral("1") && physical.valueAt(clock[0], 25000) == QStringLiteral("0") &&
                      physical.valueAt(clock[0], 75000) == QStringLiteral("1") && physical.valueAt(clock[0], 100000) == QStringLiteral("0") &&
                      physical.valueAt(clock[0], 125000) == QStringLiteral("1") && physical.valueAt(clock[0], 175000) == QStringLiteral("0"),
                  "C and K pulses obey active-low ORDER at every edge");
            check(physical.valueAt(d0[0], 0) == QStringLiteral("1") && physical.valueAt(d1[0], 0) == QStringLiteral("1") &&
                      physical.valueAt(d0[0], 100000) == QStringLiteral("0") && physical.valueAt(d1[0], 100000) == QStringLiteral("0"),
                  "FIELD member polarity maps to physical pins");
            check(physical.valueAt(io[0], 0) == QStringLiteral("0") && physical.valueAt(io[0], 100000) == QStringLiteral("z"),
                  "an inout expectation releases its external driver");
        }
        QByteArray badDelay = delay;
        badDelay.replace("INSTANCE buffer", "INSTANCE missing");
        put(artifactOptions.sdfPath, badDelay);
        const QByteArray saved = get(artifactOptions.outputPath);
        check(!run(runner, artifactOptions, physicalStimulus, false, &error) && get(artifactOptions.outputPath) == saved,
              "SDF annotation warnings fail even when vvp exits zero", error);
    }
    const bool completed = run(runner, options, stimulus, false, &error);
    check(completed, "compile, regenerate timing netlist and simulate", error + runner.log());
    check(get(options.sourcePath) == source && get(dir.filePath(QStringLiteral("logic.inc"))) == logic &&
              get(dir.filePath(QStringLiteral("timed.jed"))) == previous && get(dir.filePath(QStringLiteral("timed.fit"))) == previous,
          "timing compilation preserves source and existing build artifacts");
    VcdDocument recording;
    if (completed) {
        check(recording.loadFile(options.outputPath, &error), "load published timing waveform", error);
        const auto a = recording.matchingSignals({QStringLiteral("a")});
        const auto y = recording.matchingSignals({QStringLiteral("y")});
        const auto q = recording.matchingSignals({QStringLiteral("q")});
        const auto z = recording.matchingSignals({QStringLiteral("z")});
        check(!a.isEmpty() && !y.isEmpty() && !q.isEmpty() && !z.isEmpty(), "record fitted physical ports");
        if (!a.isEmpty() && !y.isEmpty() && !q.isEmpty() && !z.isEmpty()) {
            check(recording.valueAt(a[0], 100000) == QStringLiteral("1") && recording.valueAt(y[0], 100000) == QStringLiteral("0") &&
                      recording.valueAt(y[0], 125000) == QStringLiteral("1"), "SDF propagation delay is visible after input transitions");
            check(recording.valueAt(q[0], 225000) == QStringLiteral("0") && recording.valueAt(q[0], 250000) == QStringLiteral("1"),
                  "C clock drives the fitted register after a quarter cycle");
            check(recording.valueAt(z[0], 325000) == QStringLiteral("z") && recording.valueAt(z[0], 425000) == QStringLiteral("1"),
                  "SDF output-enable delays include tristate release");
        }
        const QByteArray saved = get(options.outputPath);
        const QString nestedDir = dir.filePath(QStringLiteral("nested"));
        QDir().mkpath(nestedDir);
        TimingSimulationOptions nested = options;
        nested.projectDirectory = temp.path();
        nested.sourcePath = QDir(nestedDir).filePath(QStringLiteral("timed.pld"));
        nested.simulationPath = QDir(nestedDir).filePath(QStringLiteral("timed.si"));
        nested.outputPath = QDir(nestedDir).filePath(QStringLiteral("timed.timing.vcd"));
        put(nested.sourcePath, QByteArray("Name timed; Device f1502plcc44;\n$include ../logic.inc\n"));
        put(nested.simulationPath, si.toUtf8());
        const bool nestedRun = run(runner, nested, stimulus, false, &error);
        check(nestedRun && QFileInfo::exists(nested.outputPath) &&
                  get(dir.filePath(QStringLiteral("timed.fit"))) == previous,
              "nested project compilation retains source-relative include resolution", error + runner.log());
        check(!run(runner, options, stimulus, true, &error) && error.contains(QStringLiteral("cancelled")) &&
                  get(options.outputPath) == saved, "cancellation preserves the previous recording", error);
        put(options.sourcePath, QByteArray("Name timed; Device f1502plcc44; invalid syntax!\n"));
        check(!run(runner, options, stimulus, false, &error) && get(options.outputPath) == saved,
              "compiler failure preserves the previous recording", error);
    }
    {
        // An ABEL-HDL module reads @include files relative to the file that names them.
        const QDir abel(dir.filePath(QStringLiteral("abel")));
        check(QDir().mkpath(abel.filePath(QStringLiteral("inc"))), "create ABEL-HDL include folder");
        TimingSimulationOptions abelOptions = options;
        abelOptions.projectDirectory = abel.absolutePath();
        abelOptions.sourcePath = abel.filePath(QStringLiteral("timed.abl"));
        abelOptions.simulationPath = abel.filePath(QStringLiteral("timed.si"));
        abelOptions.outputPath = abel.filePath(QStringLiteral("timed.timing.vcd"));
        abelOptions.compilerArguments << QStringLiteral("f1502plcc44");
        check(put(abelOptions.sourcePath, "module timed\nclk pin 43;\n@include 'inc/pins.inc'\n"
                  "q pin 17 istype 'reg';\nequations\ny = a & b;\nq.clk = clk;\nq := a;\nz = a;\nz.oe = en;\nend\n") &&
                  put(abel.filePath(QStringLiteral("inc/pins.inc")), "a, b, en pin 4, 5, 6;\n@include 'outputs.inc'\n") &&
                  put(abel.filePath(QStringLiteral("inc/outputs.inc")), "y pin 16 istype 'com';\nz pin 18 istype 'com';\n") &&
                  put(abelOptions.simulationPath, si.toUtf8()),
              "write ABEL-HDL timing project");
        const bool abelRun = run(runner, abelOptions, stimulus, false, &error);
        check(abelRun, "ABEL-HDL timing compiles a snapshot with its nested includes", error + runner.log());
        VcdDocument abelRecording;
        if (abelRun && abelRecording.loadFile(abelOptions.outputPath, &error)) {
            const auto y = abelRecording.matchingSignals({QStringLiteral("y")});
            check(!y.isEmpty() && abelRecording.valueAt(y[0], 100000) == QStringLiteral("0") &&
                      abelRecording.valueAt(y[0], 125000) == QStringLiteral("1"),
                  "ABEL-HDL fit shows the SDF propagation delay");
        }
        check(!QFileInfo::exists(abel.filePath(QStringLiteral("timed.jed"))) &&
                  !QFileInfo::exists(abel.filePath(QStringLiteral("timed.synth"))),
              "ABEL-HDL timing leaves the project without build artifacts");
    }
    // ispMACH 4000: machfitr fits the PLA again with the options of the
    // design's PROPERTY lattice statement; tPD = 7.5 selects the -75 grade,
    // whose 7.5 ns 5-PT path the recording shows instead of the 2.5 ns of -25.
    if (QFileInfo(tools.filePath(QStringLiteral("machfitr"))).isFile() ||
        QFileInfo(tools.filePath(QStringLiteral("machfitr.exe"))).isFile()) {
        TimingSimulationOptions lc = options;
        lc.sourcePath = dir.filePath(QStringLiteral("lctiming.pld"));
        lc.simulationPath = dir.filePath(QStringLiteral("lctiming.si"));
        lc.outputPath = dir.filePath(QStringLiteral("lctiming.vcd"));
        put(lc.sourcePath, QByteArray("Name lctiming; Device lc4032v-tq44;\n"
            "PROPERTY lattice { tPD = 7.5 };\n"
            "pin 43 = clk; pin 2 = a; pin 3 = b; pin 4 = en;\npin 14 = y; pin 15 = q; pin 16 = z;\n"
            "y = a & b; q.d = a; q.ck = clk; z = a; z.oe = en;\n"));
        const QString lcVectors = QStringLiteral("Name lctiming; ORDER: clk,a,b,en,y,q,z;\nVECTORS:\n"
            "0 0 1 1 X X X\n0 1 1 1 X X X\nC 1 1 1 X X X\n0 1 1 0 X X Z\n0 1 1 1 X X X\n");
        put(lc.simulationPath, lcVectors.toUtf8());
        SimDocument lcDoc;
        check(lcDoc.loadSiText(lcVectors, lc.simulationPath, &error), "load ispMACH 4000 vectors", error);
        const bool lcRun = run(runner, lc, lcDoc, 0, &error);
        check(lcRun && runner.violations().isEmpty() &&
                  !QFileInfo::exists(dir.filePath(QStringLiteral("lctiming.jed"))),
              "ispMACH 4000 compilation and fitted SDF simulation", error + runner.log());
        VcdDocument lcRecording;
        if (lcRun && lcRecording.loadFile(lc.outputPath, &error)) {
            const auto y = lcRecording.matchingSignals({QStringLiteral("y")});
            const auto q = lcRecording.matchingSignals({QStringLiteral("q")});
            const auto z = lcRecording.matchingSignals({QStringLiteral("z")});
            check(!y.isEmpty() && lcRecording.valueAt(y[0], 100000) == QStringLiteral("0") &&
                      lcRecording.valueAt(y[0], 107000) == QStringLiteral("0") &&
                      lcRecording.valueAt(y[0], 108000) == QStringLiteral("1"),
                  "ispMACH 4000 timing keeps the speed grade of PROPERTY lattice");
            check(!q.isEmpty() && lcRecording.valueAt(q[0], 225000) != QStringLiteral("1") &&
                      lcRecording.valueAt(q[0], 250000) == QStringLiteral("1"),
                  "the C clock drives the ispMACH 4000 register after its tCO");
            check(!z.isEmpty() && lcRecording.valueAt(z[0], 325000) == QStringLiteral("z") &&
                      lcRecording.valueAt(z[0], 425000) == QStringLiteral("1"),
                  "ispMACH 4000 output enables release and drive the pin");
        } else check(false, "ispMACH 4000 recording published", error);

        // Preload (P) vectors: FuseCraft adds the preload tasks of the pin
        // registers to the machfitr netlist.  At the end of each vector the
        // pins are those of the fuse-map simulation (csim -f) of the same
        // design, with the active-low q2 compared as its pin level.
        TimingSimulationOptions lp = lc;
        lp.sourcePath = dir.filePath(QStringLiteral("lcpre.pld"));
        lp.simulationPath = dir.filePath(QStringLiteral("lcpre.si"));
        lp.outputPath = dir.filePath(QStringLiteral("lcpre.vcd"));
        const QByteArray lpDesign("Name lcpre; Device lc4032v-tq44;\n"
            "pin 43 = clk; pin 2 = rst; pin 3 = en;\npin 14 = q0; pin 15 = q1; pin 16 = !q2;\n"
            "q0.d = !q0 & !rst; q0.ck = clk;\nq1.d = (q1 $ q0) & !rst; q1.ck = clk;\n"
            "q2.d = (q2 $ (q1 & q0)) & !rst; q2.ck = clk; q2.oe = en;\n");
        const QByteArray lpVectors("Name lcpre; Device lc4032v-tq44;\nORDER: clk, rst, en, q0, q1, q2;\nVECTORS:\n"
            "0 0 1 * * *\nP 0 1 1 0 1\n0 0 1 * * *\nC 0 1 * * *\nC 0 1 * * *\nP 0 1 0 1 0\n"
            "0 0 1 * * *\nC 0 1 * * *\nC 1 1 * * *\nP 0 0 1 1 X\n0 0 1 * * *\nC 0 1 * * *\n");
        put(lp.sourcePath, lpDesign);
        put(lp.simulationPath, lpVectors);
        SimDocument lpDoc;
        check(lpDoc.loadSiText(QString::fromLatin1(lpVectors), lp.simulationPath, &error), "load ispMACH 4000 preload vectors", error);
        const bool lpRun = run(runner, lp, lpDoc, 0, &error);
        check(lpRun && runner.violations().isEmpty(), "ispMACH 4000 preload vectors simulate", error + runner.log());
        const QDir functional(dir.filePath(QStringLiteral("lcpre-csim")));
        dir.mkpath(QStringLiteral("lcpre-csim"));
        put(functional.filePath(QStringLiteral("lcpre.pld")), lpDesign);
        put(functional.filePath(QStringLiteral("lcpre.si")), lpVectors);
        auto tool = [&](const QString &name, const QStringList &args) {
            QProcess process;
            process.setWorkingDirectory(functional.path());
            process.setProcessChannelMode(QProcess::MergedChannels);
            process.start(QFileInfo(lp.compilerProgram).dir().filePath(name), args);
            const bool ok = process.waitForFinished(120000) && process.exitStatus() == QProcess::NormalExit &&
                            process.exitCode() == 0;
            if (!ok) std::fprintf(stderr, "%s\n", process.readAll().constData());
            return ok;
        };
        const bool fused = tool(QStringLiteral("cupl"), {QStringLiteral("-j"), QStringLiteral("-m4"), QStringLiteral("-u"),
                                                         options.libraryPath, QStringLiteral("lcpre.pld")}) &&
                           tool(QStringLiteral("csim"), {QStringLiteral("-fl"), QStringLiteral("-u"), options.libraryPath,
                                                         QStringLiteral("lcpre")});
        check(fused, "fuse-map simulation of the preload vectors");
        QStringList expected;
        static const QRegularExpression result(QStringLiteral("^\\d{4}: (\\S{6})\\s*$"), QRegularExpression::MultilineOption);
        for (auto it = result.globalMatch(QString::fromLatin1(get(functional.filePath(QStringLiteral("lcpre.so"))))); it.hasNext();)
            expected << it.next().captured(1);
        VcdDocument lpRecording;
        if (lpRun && fused && expected.size() == lpDoc.vectors.size() && lpRecording.loadFile(lp.outputPath, &error)) {
            QStringList problems;
            int compared = 0;
            for (int row = 0; row < expected.size(); ++row) {
                if (expected[row].startsWith(QLatin1Char('P'))) continue;
                const quint64 end = quint64(row + 1) * lp.vectorPeriodPs - 1000;
                for (int column = 3; column < 6; ++column) {
                    const QString name = QStringLiteral("q%1").arg(column - 3);
                    const auto signal = lpRecording.matchingSignals({name});
                    QChar level = expected[row][column];
                    if (column == 5 && (level == QLatin1Char('H') || level == QLatin1Char('L')))
                        level = level == QLatin1Char('H') ? QLatin1Char('L') : QLatin1Char('H');
                    const QString want = level == QLatin1Char('H') ? QStringLiteral("1")
                                         : level == QLatin1Char('L') ? QStringLiteral("0") : QStringLiteral("x");
                    const QString got = signal.isEmpty() ? QString() : lpRecording.valueAt(signal[0], end);
                    ++compared;
                    if (got != want) problems << QStringLiteral("vector %1 %2: %3, csim %4").arg(row + 1).arg(name, got, want);
                }
            }
            check(compared == 27 && problems.isEmpty(), "ispMACH 4000 preload matches the fuse-map simulation",
                  problems.join(QStringLiteral("; ")) + QStringLiteral(" csim: ") + expected.join(QLatin1Char(' ')));
        } else check(false, "ispMACH 4000 preload recording and csim results", error + expected.join(QLatin1Char(' ')));
    }
    TimingSimulationOptions xc = options;
    xc.sourcePath = dir.filePath(QStringLiteral("xctiming.pld"));
    xc.simulationPath = dir.filePath(QStringLiteral("xctiming.si"));
    xc.outputPath = dir.filePath(QStringLiteral("xctiming.vcd"));
    put(xc.sourcePath, QByteArray("Name xctiming; Device xc9536xlpc44;\n"
        "Pin 5 = clk; Pin 1 = a; Pin 2 = q;\nq.d = a; q.ck = clk;\n"));
    const QString xcVectors = QStringLiteral("Name xctiming; ORDER: clk,a,q; VECTORS:\n"
        "00X\n01X\nC1X\n00X\nC0X\n");
    put(xc.simulationPath, xcVectors.toUtf8());
    SimDocument xcDoc;
    check(xcDoc.loadSiText(xcVectors, xc.simulationPath, &error), "load XC9500XL vectors", error);
    const bool xcRun = run(runner, xc, xcDoc, 0, &error);
    check(xcRun && runner.violations().isEmpty(),
          "XC9500XL compilation and fitted SDF simulation", error + runner.log());
    VcdDocument xcRecording;
    if (xcRecording.loadFile(xc.outputPath, &error)) {
        const auto q = xcRecording.matchingSignals({QStringLiteral("q")});
        check(!q.isEmpty() && xcRecording.valueAt(q[0], 260000) == QStringLiteral("1") &&
              xcRecording.valueAt(q[0], 460000) == QStringLiteral("0"), "XC9500XL register clock reaches pad");
    } else check(false, "XC9500XL recording published", error);
    // Exercise Windows report bytes on every host using the real compiler.
    TimingSimulationOptions crlf = xc;
    crlf.compilerProgram = app.applicationFilePath();
    crlf.compilerArguments = QStringList{QStringLiteral("--crlf-compiler"), xc.compilerProgram} + xc.compilerArguments;
    crlf.outputPath = dir.filePath(QStringLiteral("xctiming-crlf.vcd"));
    const bool crlfRun = run(runner, crlf, xcDoc, 0, &error);
    check(crlfRun && runner.violations().isEmpty(), "XC9500XL CRLF fitter report simulation", error + runner.log());
    check(xcDoc.loadSiText(QStringLiteral("Name xctiming; ORDER: clk,a,q; VECTORS:\n00X\nC1X\nC0X\n"),
                           xc.simulationPath, &error), "load violating vectors", error);
    xc.vectorPeriodPs = 8000;
    const bool violationRun = run(runner, xc, xcDoc, 0, &error);
    check(violationRun && !runner.violations().isEmpty() && QFileInfo::exists(xc.outputPath),
          "setup violations retain a usable timing recording", error + runner.log());
    if (!runner.violations().isEmpty()) {
        const auto &violation = runner.violations().first();
        check(violation.kind == QStringLiteral("setup") && violation.requiredPs > violation.observedPs &&
              violation.registerName == QStringLiteral("q") && violation.vector > 0 && violation.line > 0,
              "violation carries source register, timing intervals and SI location", violation.description());
    }
    const QString xcPreload = QStringLiteral("Name xctiming; ORDER: !clk,a,!q; VECTORS:\n"
        "P01\nPNN\nP00\nPNN\n");
    SimDocument preloadDoc;
    check(preloadDoc.loadSiText(xcPreload, xc.simulationPath, &error), "load XC9500XL preload vectors", error);
    xc.vectorPeriodPs = 100000;
    const bool preloadRun = run(runner, xc, preloadDoc, 0, &error);
    check(preloadRun && runner.violations().isEmpty(),
          "XC9500XL raw preload bypasses polarity and timing checks", error + runner.log());
    if (xcRecording.loadFile(xc.outputPath, &error)) {
        const auto q = xcRecording.matchingSignals({QStringLiteral("q")});
        check(!q.isEmpty() && xcRecording.valueAt(q[0], 150000) == QStringLiteral("1") &&
              xcRecording.valueAt(q[0], 350000) == QStringLiteral("0"), "XC9500XL preload values reach registered pad");
    }
    // Cell-family selection must inspect primitive instances, not names in
    // a legal module interface. Stream validation continues beyond log limits.
    QByteArray noisy = artifact;
    noisy.replace("module \\module ", "module xc95xl_demo ");
    noisy.replace("endmodule", "initial begin\n"
        "repeat (60000) $display(\"Timing log padding abcdefghijklmnopqrstuvwxyz abcdefghijklmnopqrstuvwxyz abcdefghijklmnopqrstuvwxyz\");\n"
        "repeat (10005) $display(\"FUSECRAFT_TIMING_VIOLATION\\t5000\\ttb.buffer.checked.timing_checks\\tsetup\\td\\t2000\\t1000\");\n"
        "end\nendmodule");
    put(artifactOptions.netlistPath, noisy);
    put(artifactOptions.sdfPath, delay);
    check(run(runner, artifactOptions, physicalStimulus, 0, &error) && runner.violations().size() == 10000,
          "bounded diagnostic display retains completion and recording after a large log", error);

    // Keep vvp busy without generating an unbounded recording, then cancel
    // after the actual simulator phase has started on each native platform.
    QByteArray endless = artifact;
    endless.replace("endmodule", "initial forever #1;\nendmodule");
    put(artifactOptions.netlistPath, endless);
    put(artifactOptions.sdfPath, delay);
    artifactOptions.vectorPeriodPs = 1000000000000ULL;
    const QByteArray previousRecording = get(artifactOptions.outputPath);
    check(!run(runner, artifactOptions, physicalStimulus, 2, &error) && error.contains(QStringLiteral("cancelled")) &&
          runner.log().contains(QStringLiteral("Simulating timing")) && get(artifactOptions.outputPath) == previousRecording,
          "cancellation stops active vvp and preserves the previous recording", error);

    if (failures) return 1;
    std::puts("PASS: timing stimulus, fitted SDF delays, register clocks, output enables and cancellation");
    return 0;
}
