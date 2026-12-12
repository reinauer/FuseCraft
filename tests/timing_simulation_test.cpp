// SPDX-License-Identifier: BSD-2-Clause
#include "timing_runner.h"
#include "timing_stimulus.h"
#include "vcd_document.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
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
         bool cancel, QString *error) {
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    bool success = false;
    const auto done = QObject::connect(&runner, &TimingSimulationRunner::finished, &loop,
        [&](bool ok, const QString &, const QString &message) { success = ok; *error = message; loop.quit(); });
    QObject::connect(&guard, &QTimer::timeout, &loop, [&] { runner.cancel(); *error = QStringLiteral("Test timed out"); loop.quit(); });
    const bool started = runner.start(options, doc, error);
    if (started && runner.isRunning()) {
        if (cancel) QTimer::singleShot(0, &runner, &TimingSimulationRunner::cancel);
        guard.start(120000);
        loop.exec();
    }
    QObject::disconnect(done);
    return started && success;
}
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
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
    check(generated.durationPs == 200000 && generated.verilog.contains(QStringLiteral("$dumpvars(0, __lincupl_dut)")) &&
              generated.verilog.contains(QStringLiteral("__lincupl_drive_0 = 1'b1;")) &&
              generated.verilog.contains(QStringLiteral("#25000;")) && generated.verilog.contains(QStringLiteral("#50000;")) &&
              generated.verilog.contains(QStringLiteral("__lincupl_drive_4 = 1'bz;")),
          "clock pulse phases and inout release are represented");
    SimDocument preload = stimulus;
    preload.setPinState(0, QStringLiteral("clk"), QLatin1Char('P'));
    check(!makeTimingStimulus(preload, parsed, {100000, QStringLiteral("test.vcd")}, &generated, &error) &&
              error.contains(QStringLiteral("preload")), "preload is explicitly unsupported", error);
    check(!makeTimingStimulus(stimulus, parsed, {5, QStringLiteral("test.vcd")}, &generated, &error),
          "fractional quarter-cycle periods are rejected");
    TimingNetlist invalid;
    check(!parseTimingNetlist(QStringLiteral("module bad(a); input [3:0] a; endmodule"), &invalid, &error),
          "unsupported vector port interfaces are rejected");
    check(!parseTimingNetlist(QStringLiteral("module bad(a,a); input a; endmodule"), &invalid, &error),
          "duplicate port interfaces are rejected");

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
    options.libraryPath = tools.filePath(QStringLiteral("../share/lincupl/lincupl.dl"));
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
    const SimDocument physicalStimulus = [&] {
        SimDocument doc;
        doc.loadSiText(QStringLiteral("Name test; FIELD data = [!d0,d1];\n"
            "ORDER: !clk, input, data, io, y;\nBASE: binary;\nVECTORS:\nC 1 01 0 X\nK 0 10 H H\n"), QString());
        return doc;
    }();
    const QByteArray artifact = "`timescale 1ns/1ps\nmodule \\module (clk, \\input , d0, d1, io, y);\n"
        "input clk; input \\input ; input d0; input d1; inout io; output y;\n"
        "atf150x_ibuf buffer (.pad(clk), .o(y));\n"
        "`ifdef LINCUPL_SDF_ANNOTATE\ninitial $sdf_annotate(\"artifact.sdo\");\n`endif\nendmodule\n";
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
        check(run(runner, nested, stimulus, false, &error) && QFileInfo::exists(nested.outputPath) &&
                  get(dir.filePath(QStringLiteral("timed.fit"))) == previous,
              "nested project compilation retains source-relative include resolution", error + runner.log());
        check(!run(runner, options, stimulus, true, &error) && error.contains(QStringLiteral("cancelled")) &&
                  get(options.outputPath) == saved, "cancellation preserves the previous recording", error);
        put(options.sourcePath, QByteArray("Name timed; Device f1502plcc44; invalid syntax!\n"));
        check(!run(runner, options, stimulus, false, &error) && get(options.outputPath) == saved,
              "compiler failure preserves the previous recording", error);
    }
    if (failures) return 1;
    std::puts("PASS: timing stimulus, fitted SDF delays, register clocks, output enables and cancellation");
    return 0;
}
