// SPDX-License-Identifier: BSD-2-Clause
#include "vcd_document.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>

#include <cstdio>
#include <limits>

namespace {
int failures = 0;
void check(bool value, const char *message) {
    if (!value) { std::fprintf(stderr, "FAIL: %s\n", message); ++failures; }
}

QString simple(const QString &body, const QString &scale = QStringLiteral("1 ns")) {
    return (scale.isEmpty() ? QString() : QStringLiteral("$timescale %1 $end\n").arg(scale)) +
           QStringLiteral("$scope module top $end\n$var wire 1 ! a $end\n"
                          "$upscope $end\n$enddefinitions $end\n") + body;
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (argc != 2) { std::fprintf(stderr, "usage: vcd_document_test timed_aliases.vcd\n"); return 2; }
    VcdDocument doc;
    QString error;
    check(doc.loadFile(QString::fromLocal8Bit(argv[1]), &error), qPrintable(error));
    check(doc.signalsList.size() == 7 && doc.traces.size() == 5, "aliases share value storage");
    check(doc.timescaleMultiplier == 10 && doc.timescaleUnit == QStringLiteral("ps"), "multiline timescale");
    check(doc.endTime == 250, "idle tail preserves recording duration");
    check(doc.formatTime(105) == QStringLiteral("1.05 ns"), "physical time uses exact timescale");
    check(doc.signalsList[3].left == 0 && doc.signalsList[3].right == 7, "ascending range is retained");
    check(doc.signalsList[3].fullName == QStringLiteral("tb.escaped.signal[0:7]"), "escaped signal name");
    check(doc.valueAt(2, 0) == QStringLiteral("00000001"), "short binary values zero extend");
    check(doc.valueAt(3, 0) == QStringLiteral("zzzzzzzz"), "short Z values extend with Z");
    check(doc.valueAt(3, 100) == QStringLiteral("000010xz"), "mixed unknown bus retains exact bits");
    check(doc.valueAt(2, 104) == QStringLiteral("00001010"), "value before a transition");
    check(doc.valueAt(2, 105) == QStringLiteral("00000011"), "last event at the same timestamp wins");
    check(doc.valueAt(6, 105) == doc.valueAt(2, 105), "alias follows every event");
    check(doc.valueAt(4, 105) == QStringLiteral("-2.5e1"), "real values are preserved");
    check(doc.formatValue(2, 100, 16) == QStringLiteral("0A"), "hex display preserves bus width");
    check(doc.formatValue(2, 100, 10) == QStringLiteral("10"), "decimal bus display");
    check(doc.formatValue(2, 100, 8) == QStringLiteral("012"), "octal bus display");
    check(doc.formatValue(3, 100, 16) == QStringLiteral("000010XZ"), "mixed X/Z buses are not invented numbers");
    check(doc.matchingSignals({QStringLiteral("data")}) == QVector<int>{2}, "source bus name selects ranged declaration");
    check(doc.matchingSignals({QStringLiteral("clock")}) == QVector<int>{1}, "leaf signal selection");
    check(doc.matchingSignals({QStringLiteral("tb.dut.data_alias[7:0]")}) == QVector<int>{6}, "hierarchical signal selection");

    const QString savedPath = doc.filePath;
    const QStringList malformed = {
        QStringLiteral("$timescale 1 ns"),
        simple(QStringLiteral("#4\n1!\n#3\n0!\n")),
        simple(QStringLiteral("#18446744073709551616\n1!\n")),
        simple(QStringLiteral("#-1\n1!\n")),
        simple(QStringLiteral("#1\n1?\n")),
        simple(QStringLiteral("$dumpvars\n0!\n")),
        simple(QStringLiteral("b101\n")),
        simple(QStringLiteral("b10 !\n")),
        simple(QStringLiteral("bq !\n")),
        simple(QStringLiteral("r1.2 !\n")),
        simple(QStringLiteral("0!\n"), QStringLiteral("2 ns")),
        QStringLiteral("$var wire 0 ! a $end\n$enddefinitions $end\n"),
        QStringLiteral("$var wire 4097 ! a $end\n$enddefinitions $end\n"),
        QStringLiteral("$var wire 8 ! a [0:6] $end\n$enddefinitions $end\n"),
        QStringLiteral("$scope module top $end\n$var wire 1 ! a $end\n$enddefinitions $end\n"),
        QStringLiteral("$var wire 1 ! a $end\n$var wire 2 ! alias $end\n$enddefinitions $end\n"),
        QStringLiteral("$var wire 1 ! a $end\n$var wire 1 ? a $end\n$enddefinitions $end\n"),
        simple(QStringLiteral("$end\n")),
        simple(QStringLiteral("$dumpon\n$dumpoff\n$end\n$end\n")),
        QStringLiteral("$upscope $end\n$enddefinitions $end\n"),
        QStringLiteral("$enddefinitions $end\n"),
    };
    for (int i = 0; i < malformed.size(); ++i) {
        error.clear();
        check(!doc.loadText(malformed[i], &error), qPrintable(QStringLiteral("malformed input %1 rejected").arg(i)));
        check(!error.isEmpty(), "malformed input has a diagnostic");
        check(doc.filePath == savedPath && doc.signalsList.size() == 7 && doc.endTime == 250,
              "failed import preserves the loaded recording");
    }
    check(doc.loadText(simple(QStringLiteral("#0\n0!\n#18446744073709551614\n1!\n"
                                               "#18446744073709551615\n0!\n"), QStringLiteral("100 s")), &error),
          "full uint64 timestamp range is accepted without conversion overflow");
    check(doc.endTime == std::numeric_limits<quint64>::max(), "maximum tick stays exact");
    check(doc.valueAt(0, std::numeric_limits<quint64>::max() - 1) == QStringLiteral("1"), "adjacent large timestamps stay distinct");
    check(doc.formatTime(doc.endTime) == QStringLiteral("1844674407370955161500 s"), "time formatting has no floating-point rounding");
    check(doc.loadText(simple(QStringLiteral("#10\n1!\n"), QString()), &error), "missing timescale is supported as ticks");
    check(!doc.hasTimescale && !doc.notes.isEmpty() && doc.formatTime(10) == QStringLiteral("10 ticks"), "missing timescale is explicit");
    check(doc.valueAt(0, 0) == QStringLiteral("x"), "signals are unknown before their first event");
    check(doc.loadText(simple(QStringLiteral("$dumpvars\n0!\n$end\n#1\n$dumpoff\nx!\n$end\n#2\n$dumpon\n1!\n$end\n")), &error), "dump commands retain values");
    check(doc.valueAt(0, 1) == QStringLiteral("x") && doc.valueAt(0, 2) == QStringLiteral("1"), "dump off and on values");

    QString wide = QStringLiteral("$timescale 1fs $end\n$var wire 80 ! wide [79:0] $end\n$enddefinitions $end\n") +
                   QStringLiteral("b") + QString(80, QLatin1Char('1')) + QStringLiteral(" !\n");
    check(doc.loadText(wide, &error), "wide buses load");
    check(doc.formatValue(0, 0, 10) == QStringLiteral("1208925819614629174706175"), "wide decimal value remains exact");
    check(doc.formatValue(0, 0, 16) == QStringLiteral("FFFFFFFFFFFFFFFFFFFF"), "wide hexadecimal value remains exact");

    QTemporaryDir temporary;
    check(temporary.isValid(), "temporary directory");
    QFile file(temporary.filePath(QStringLiteral("recording.vcd")));
    check(file.open(QIODevice::WriteOnly), "temporary file opens");
    file.write(simple(QStringLiteral("#7\n1!\n")).toUtf8());
    file.close();
    check(doc.loadFile(file.fileName(), &error) && doc.endTime == 7, "file import");
    check(!doc.loadFile(temporary.filePath(QStringLiteral("missing.vcd")), &error) && doc.endTime == 7,
          "file-open failure preserves recording");
    if (failures) return 1;
    std::puts("PASS: VCD aliases, timescales, exact events, values and malformed input");
    return 0;
}
