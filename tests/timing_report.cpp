// SPDX-License-Identifier: BSD-2-Clause
#include "timing_report.h"
#include "timing_widget.h"
#include "../src/gui/fusecraft/pin_diagram.h"
#include "../src/gui/waveform/WaveformView.h"
#include <QAbstractButton>

#include <QApplication>
#include <QLabel>
#include <QLineEdit>
#include <QTemporaryFile>
#include <QTreeWidget>
#include <cmath>
#include <cstdio>

namespace {
int failures = 0;
void check(bool ok, const char *message) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", message); ++failures; }
}

const char atf[] = R"(Fitter report
** Path Delays **

Timing model : ATF1504AS(L), speed grade -10
Technology   : AS (5 V) assumed; the legacy mode cannot tell an ASV part.
               The extended mode times one with -tech ATF1504ASV.
Output buffer: VCCIO 5.0 V assumed
               fast slew tOD 1.5, tZX 4.0; slow slew tOD 5.0, tZX 9.0; tXZ 4.0 ns
The delays follow the internal timing model of the data sheet: worst-case
estimates in ns, summed along the paths of the fitted design.

Outputs
Pin  Output Type Slew    tPD from    tCO clock    tAO from    tOE    tOD OE
16   y      comb fast    9.0 a         - -          - -       8.0    8.0 PT en
17   q      D    slow      - -     12.0+ clk        - -         -      - on
18   other  comb fast   2.0~ b         - -          - -         -      - on

Registers
MC   Register Type Clock Kind      tSU     tH data
4    q        D    clk   global    7.0    0.0 a
5    buried   T    clk   global      -      - -

Clock frequency
clk (global): register to register 12.0+ ns, minimum clock period 14.0+ ns, fMAX 71.4 MHz or less

+ : the path ends at or passes through a slow-slew pad.
the actual delay is longer.
~ : the value uses the available VCCIO output delay.
tPD: input to output through logic only.  tCO: clock input to output.
Creating pla file
unrelated trailing content
)";

const char mach[] = R"(***********************
* Design Name = demo *
***********************
* TIMING ANALYSIS *
Timing Analysis KEY:
One unit of delay time is equivalent to one pass
     through the Central Switch Matrix.
                    TSU       TCO       TPD       TCR
                  #passes   #passes   #passes   #passes
SIGNAL NAME       min  max  min  max  min  max  min  max
             reg   0    2    0    0   ..   ..    1    3
             out  ..   ..   ..   ..    1    4   ..   ..
)";
}

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    const auto report = TimingReport::parse(QString::fromLatin1(atf), QStringLiteral("design.fit"));
    check(report.recognized() && !report.unavailable, "ATF report recognized");
    check(report.device == QStringLiteral("ATF1504AS(L)") && report.speedGrade == QStringLiteral("-10"),
          "device and speed grade preserved");
    check(report.paths.size() == 15 && report.registers.size() == 2 && report.clocks.size() == 1,
          "output classes, registers and clock parsed");
    check(report.paths[0].from == QStringLiteral("a") && report.paths[0].to == QStringLiteral("y") &&
          report.paths[0].pin == QStringLiteral("16"), "output endpoints and pin preserved");
    check(report.paths[3].from == QStringLiteral("en") && report.paths[4].from == QStringLiteral("en"),
          "enable and disable paths retain their source");
    check(!report.paths[1].maximum.known && report.paths[6].maximum.text == QStringLiteral("12.0+"),
          "absent paths and estimate markers preserved");
    check(report.registers[0].hold.known && report.registers[0].hold.number == 0 &&
          !report.registers[1].hold.known, "zero hold distinguished from unavailable hold");
    check(report.clocks[0].frequency.text == QStringLiteral("71.4") &&
          report.clocks[0].detail == QStringLiteral("or less"), "clock limit qualification preserved");
    check(report.conditions.join(QLatin1Char('\n')).contains(QStringLiteral("extended mode")),
          "multiline model conditions preserved");
    check(!report.notes.join(QLatin1Char('\n')).contains(QStringLiteral("unrelated trailing")),
          "parser stops at next fitter section");
    auto crlf = QString::fromLatin1(atf); crlf.replace(QStringLiteral("\n"), QStringLiteral("\r\n"));
    check(TimingReport::parse(crlf).paths.size() == report.paths.size(), "CRLF reports parse identically");
    const auto absent = TimingReport::parse(QStringLiteral("** Path Delays **\nTiming data for ATF1508BE is not available yet.\n"));
    check(absent.unavailable && absent.device == QStringLiteral("ATF1508BE") && !absent.hasRows(),
          "unsupported timing data is explicit");
    check(!TimingReport::parse(QStringLiteral("Design fits successfully")).recognized(),
          "ordinary fitter output is not timing data");
    check(!TimingValue::parse(QStringLiteral("nan")).known && !TimingValue::parse(QStringLiteral("inf")).known,
          "invalid numeric values cannot become delays");

    const auto xc95 = TimingReport::parse(QStringLiteral(
        "xc95fit fit report\n** Path Delays **\n"
        "Timing model : XC9536XL, speed grade -10\n"
        "Registers\nMC Register Type Clock Kind tSU tH data tSUCE tHCE\n"
        "FB1_1 q D clk global 7.0 0.0 d 6.0 0.0\n"
        "Clock frequency\nclk (global): minimum clock period 14.0 ns, fMAX 71.4 MHz\n"
        "Derived clocks\nq (derived): register to register 18.0 ns (a to b), minimum clock period 21.0 ns, fMAX 47.6 MHz\n"));
    check(xc95.format == TimingReport::Format::Xc9500xl && xc95.registers.size() == 1 && xc95.clocks.size() == 2,
          "XC9500XL registers, CE requirements and derived clocks recognized");
    if (xc95.registers.size() == 1 && xc95.clocks.size() == 2) {
        check(xc95.registers[0].ceSetup.number == 6.0 && xc95.registers[0].ceHold.known && xc95.registers[0].ceHold.number == 0,
              "clock-enable setup and zero hold retained");
        check(!xc95.clocks[0].pathDelay.known && xc95.clocks[0].minPeriod.number == 14.0 &&
                  xc95.clocks[1].from == QStringLiteral("a") && xc95.clocks[1].to == QStringLiteral("b"),
              "clock periods without register paths and derived endpoints retained");
    }

    // machfitr's ispMACH 4000 report has a Path column after Slew.
    const auto lc4k = TimingReport::parse(QStringLiteral(
        "Design t fitted to lc4032v-tq48 (LC4032V-T48)\n\n** Path Delays **\n\n"
        "Timing model : LC4032V, speed grade -5 (5 ns)\n\nOutputs\n"
        "Pin   Output          Type Slew Path      tPD from               tCO clock               tR from               tOE    tOD OE\n"
        "3     q               D    fast direct      - -                 3.35 clk                  - -                    -      - on\n"
        "44    t               C    fast ORP      5.45 a                    - -                    - -                 9.00   9.00 global\n"
        "\nRegisters\nMC    Register        Type Clock           Kind       tSU    tH data             tSU CE  tH CE\n"
        "A6    q               D    clk             block     3.00  0.00 d                     -      -\n"));
    check(lc4k.recognized() && lc4k.device == QStringLiteral("LC4032V") && lc4k.paths.size() == 10 &&
              lc4k.registers.size() == 1, "ispMACH 4000 outputs and registers recognized");
    if (lc4k.paths.size() == 10) {
        check(lc4k.paths[1].kind == QStringLiteral("tCO") && lc4k.paths[1].maximum.number == 3.35 &&
                  lc4k.paths[1].from == QStringLiteral("clk") && lc4k.paths[5].maximum.number == 5.45 &&
                  lc4k.paths[8].kind == QStringLiteral("tOE") && lc4k.paths[8].maximum.number == 9.0 &&
                  lc4k.paths[5].detail == QStringLiteral("C, fast slew, ORP; OE global"),
              "ispMACH 4000 Path column kept out of the delays");
    }

    const auto structural = TimingReport::parse(QString::fromLatin1(mach));
    check(structural.paths.size() == 8 && structural.units == QStringLiteral("switch-matrix passes"),
          "MACH structural units preserved");
    check(structural.paths[0].to == QStringLiteral("reg") && structural.paths[1].from == QStringLiteral("reg"),
          "MACH reported endpoint direction preserved");
    check(structural.paths[1].minimum.known && structural.paths[1].minimum.number == 0 &&
          !structural.paths[2].maximum.known, "MACH zero and not applicable remain distinct");
    auto levels = QString::fromLatin1(mach); levels.replace(QStringLiteral("#passes"), QStringLiteral("#levels"));
    check(TimingReport::parse(levels).units == QStringLiteral("interconnect levels"), "MACH5 units remain levels");
    const auto recursive = TimingReport::parse(QStringLiteral(
        "TIMING ANALYSIS\nTiming Analysis KEY:\n"
        "Design contains recursive combinatorial paths of indeterminate timing.\n"));
    check(recursive.recognized() && recursive.unavailable && !recursive.hasRows(),
          "recursive paths remain indeterminate");
    QTemporaryFile file;
    check(file.open(), "temporary report can be opened");
    file.write(atf); file.flush();
    QString error;
    check(TimingReport::load(file.fileName(), &error).paths.size() == 15 && error.isEmpty(),
          "report file loader preserves all paths");
    check(!TimingReport::load(file.fileName() + QStringLiteral(".missing"), &error).recognized() && !error.isEmpty(),
          "report file loader reports missing files");

    TimingWidget widget;
    widget.setReport(report);
    auto *paths = widget.findChild<QTreeWidget *>(QStringLiteral("TimingPaths"));
    check(paths && paths->topLevelItemCount() == 15, "widget displays parsed rows");
    paths->sortItems(5, Qt::AscendingOrder);
    check(paths->topLevelItem(0)->text(5) == QStringLiteral("2.0~") &&
          paths->topLevelItem(14)->text(5) == QString::fromUtf8("—"), "ascending delays sort numerically with unknowns last");
    paths->sortItems(5, Qt::DescendingOrder);
    check(paths->topLevelItem(0)->text(5) == QStringLiteral("12.0+") &&
          paths->topLevelItem(14)->text(5) == QString::fromUtf8("—"), "descending delays sort numerically with unknowns last");
    QStringList selectedNames, selectedPins;
    QObject::connect(&widget, &TimingWidget::pathSelected, [&selectedNames, &selectedPins](const QStringList &names, const QStringList &pins) {
        selectedNames = names; selectedPins = pins;
    });
    paths->setCurrentItem(paths->topLevelItem(0));
    check(selectedNames.contains(QStringLiteral("clk")) && selectedNames.contains(QStringLiteral("q")) &&
          selectedPins == QStringList{QStringLiteral("17")}, "selecting a path emits real endpoints and pin");
    auto *filter = widget.findChild<QLineEdit *>(QStringLiteral("TimingFilter"));
    filter->setText(QStringLiteral("other"));
    int visible = 0;
    for (int i = 0; i < paths->topLevelItemCount(); ++i) if (!paths->topLevelItem(i)->isHidden()) ++visible;
    check(visible == 5, "filter retains all paths of selected output");
    widget.setReport(absent);
    check(widget.findChild<QLabel *>(QStringLiteral("TimingStatus"))->text().contains(QStringLiteral("unavailable")),
          "missing timing is visible in widget");

    PinDiagram pins;
    pins.setDesign(QStringLiteral("g22v10"), 24, QStringLiteral("DIP24"),
                   QStringLiteral("pin 2 = a; pin 18 = !y; y = a;"));
    pins.setHighlightedSignals({QStringLiteral("a"), QStringLiteral("y")});
    int selected = 0;
    for (auto *pin : pins.findChildren<QAbstractButton *>())
        if (pin->property("timingSelected").toBool()) ++selected;
    check(selected == 2, "path highlights input and active-low output pins");
    pins.setHighlightedSignals({}, {QStringLiteral("20")});
    check(pins.findChild<QAbstractButton *>(QStringLiteral("SourcePin20"))->property("timingSelected").toBool(),
          "fitted pin number highlights an unassigned source pin");

    SimDocument stimulus;
    check(stimulus.loadSiText(QStringLiteral("Name wave; ORDER: a, y; VECTORS: 0L 1H"), {}, &error),
          "vector fixture loads");
    WaveformEditorWidget wave;
    wave.setDocument(&stimulus);
    wave.setReadOnly(true);
    const auto before = stimulus.serializeSi();
    wave.selectAll();
    wave.applyStateToSelection(QLatin1Char('X'));
    wave.applyStateToWholeSignal(0, QLatin1Char('1'));
    wave.setHighlightedSignals({QStringLiteral("a"), QStringLiteral("y")});
    check(stimulus.serializeSi() == before, "read-only workbench selection cannot change stimulus");

    std::printf("Timing report and widget checks: %s\n", failures ? "FAILED" : "PASS");
    return failures ? 1 : 0;
}
