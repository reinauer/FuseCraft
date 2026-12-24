// SPDX-License-Identifier: BSD-2-Clause
#include "timing_stimulus.h"
#include "../waveform/SimDocument.h"

#include <QFileInfo>
#include <QPair>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace {
QString nameOf(QString name) {
    name = name.trimmed();
    if (name.startsWith(QLatin1Char('\\'))) name.remove(0, 1);
    return name;
}

QString identifier(const QString &name) { return QLatin1Char('\\') + name + QLatin1Char(' '); }

bool validName(const QString &name) {
    if (name.isEmpty() || name.size() > 1024) return false;
    for (QChar ch : name)
        if (ch.isSpace() || ch.unicode() < 33 || ch.unicode() > 126 || ch == QLatin1Char('\\')) return false;
    return true;
}

bool failed(QString *errorOut, const QString &message) {
    if (errorOut) *errorOut = message;
    return false;
}

QString stripComments(QString text) {
    static const QRegularExpression comments(QStringLiteral("/\\*.*?\\*/|//[^\\r\\n]*"),
                                              QRegularExpression::DotMatchesEverythingOption);
    text.replace(comments, QStringLiteral(" "));
    return text;
}
} // namespace

bool parseTimingNetlist(const QString &text, TimingNetlist *result, QString *errorOut) {
    if (!result) return failed(errorOut, QStringLiteral("Missing netlist destination."));
    if (text.size() > 16 * 1024 * 1024)
        return failed(errorOut, QStringLiteral("The timing netlist exceeds 16 MiB."));
    QString source = stripComments(text);
    source.remove(QRegularExpression(QStringLiteral("(?:^|[\\r\\n])[ \\t]*(?:task\\b.*?\\bendtask\\b|function\\b.*?\\bendfunction\\b)"),
                                     QRegularExpression::DotMatchesEverythingOption));
    static const QString id = QStringLiteral("(\\\\[^\\s]+|[A-Za-z_][A-Za-z0-9_$]*)");
    const QRegularExpression module(QStringLiteral("\\bmodule\\s+") + id + QStringLiteral("\\s*\\((.*?)\\)\\s*;"),
                                     QRegularExpression::DotMatchesEverythingOption);
    auto modules = module.globalMatch(source);
    if (!modules.hasNext()) return failed(errorOut, QStringLiteral("The fitted netlist has no supported module interface."));
    const auto match = modules.next();
    if (modules.hasNext()) return failed(errorOut, QStringLiteral("A fitted timing netlist must contain exactly one module."));
    TimingNetlist parsed;
    parsed.module = nameOf(match.captured(1));
    if (!validName(parsed.module)) return failed(errorOut, QStringLiteral("Invalid fitted module name."));
    const QStringList names = match.captured(2).split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (names.isEmpty() || names.size() > 1024)
        return failed(errorOut, QStringLiteral("The fitted timing interface has no ports or exceeds 1024 ports."));
    QMap<QString, TimingPort::Direction> declarations;
    const QRegularExpression declaration(QStringLiteral("\\b(input|output|inout)\\s+") + id + QStringLiteral("\\s*;"));
    auto variables = declaration.globalMatch(source);
    while (variables.hasNext()) {
        const auto variable = variables.next();
        const QString name = nameOf(variable.captured(2));
        if (!validName(name) || declarations.contains(name))
            return failed(errorOut, QStringLiteral("Invalid or duplicate fitted port %1.").arg(name));
        declarations.insert(name, variable.captured(1) == QStringLiteral("input") ? TimingPort::Direction::Input :
                                  variable.captured(1) == QStringLiteral("output") ? TimingPort::Direction::Output : TimingPort::Direction::InOut);
    }
    QSet<QString> used;
    for (const QString &raw : names) {
        const QString name = nameOf(raw);
        if (!validName(name) || !declarations.contains(name) || used.contains(name))
            return failed(errorOut, QStringLiteral("Fitted port %1 is missing a scalar declaration or appears twice.").arg(name));
        used.insert(name);
        parsed.ports.append({name, declarations.value(name)});
    }
    if (used.size() != declarations.size())
        return failed(errorOut, QStringLiteral("The fitted port declarations differ from the module interface."));
    const QRegularExpression metadata(QStringLiteral("^\\s*// FUSECRAFT_(PRELOAD|REGISTER) (\\S+) (.+?)\\s*$"),
                                      QRegularExpression::MultilineOption);
    auto mappings = metadata.globalMatch(text);
    QSet<QString> preloadNames;
    while (mappings.hasNext()) {
        const auto mapping = mappings.next();
        const QString name = nameOf(mapping.captured(3));
        if (!validName(name)) return failed(errorOut, QStringLiteral("Invalid fitted register metadata."));
        if (mapping.captured(1) == QStringLiteral("PRELOAD")) {
            bool ok = false;
            const int pin = mapping.captured(2).toInt(&ok);
            if (!ok || pin < 1 || preloadNames.contains(name.toLower()) || parsed.preload.size() >= 1024)
                return failed(errorOut, QStringLiteral("Invalid or duplicate preload mapping."));
            preloadNames.insert(name.toLower());
            parsed.preload.append({pin, name});
        } else {
            const QString instance = mapping.captured(2);
            if (!validName(instance) || parsed.registers.contains(instance) || parsed.registers.size() >= 1024)
                return failed(errorOut, QStringLiteral("Invalid or duplicate register mapping."));
            parsed.registers.insert(instance, name);
        }
    }
    *result = std::move(parsed);
    if (errorOut) errorOut->clear();
    return true;
}

QString addLc4kPreload(const QString &netlist) {
    if (netlist.contains(QStringLiteral("FUSECRAFT_PRELOAD")) || netlist.contains(QStringLiteral("fusecraft$preload")))
        return netlist;
    // A parameter list may hold one level of parentheses, as in .INIT(1'b0).
    static const QString parameters = QStringLiteral("\\s*(#\\s*\\((?:[^()]|\\([^()]*\\))*\\))?\\s*");
    static const QString plain = QStringLiteral("[A-Za-z_][A-Za-z0-9_$]*");
    static const QRegularExpression storage(QStringLiteral("^[ \\t]*lc4k_(dff|tff|latch)") + parameters +
                                            QStringLiteral("(") + plain + QStringLiteral(")\\s*\\("),
                                            QRegularExpression::MultilineOption);
    static const QRegularExpression buffer(QStringLiteral("^[ \\t]*lc4k_obuf") + parameters +
                                           QStringLiteral("P([0-9]+)\\$obuf\\s*\\(\\s*\\.i\\(\\s*(") + plain +
                                           QStringLiteral(")\\s*\\)\\s*,\\s*\\.oe\\([^()]*\\)\\s*,\\s*\\.pad\\(\\s*(\\\\\\S+|") + plain +
                                           QStringLiteral(")\\s*\\)\\s*\\)\\s*;"),
                                           QRegularExpression::MultilineOption);
    static const QRegularExpression checked(QStringLiteral("\\.TIMING_CHECKS\\(\\s*1\\s*\\)"));
    struct Cell { QString instance; bool clocked; bool checked; };
    QVector<Cell> cells;
    QSet<QString> names;
    for (auto it = storage.globalMatch(netlist); it.hasNext();) {
        const auto match = it.next();
        if (names.contains(match.captured(3))) continue;
        names.insert(match.captured(3));
        cells.append({match.captured(3), match.captured(1) != QStringLiteral("latch"),
                      checked.match(match.captured(2)).hasMatch()});
    }
    QMap<int, QPair<QString, QString>> pins;     // pin: storage instance, port
    for (auto it = buffer.globalMatch(netlist); it.hasNext();) {
        const auto match = it.next();
        const QString data = match.captured(3);
        if (!data.endsWith(QStringLiteral("_o")) || !names.contains(data.chopped(2))) continue;
        bool ok = false;
        const int pin = match.captured(2).toInt(&ok);
        if (ok && pin > 0) pins.insert(pin, {data.chopped(2), nameOf(match.captured(4))});
    }
    const int end = netlist.lastIndexOf(QStringLiteral("endmodule"));
    if (pins.isEmpty() || end < 0) return netlist;
    // While preload vectors last, the state of every register and latch is
    // forced to a value of its own: clocks, gates and the pins the test
    // bench releases change nothing, and no timing check sees the changes.
    const QString hold = QStringLiteral("fusecraft$hold$");
    QStringList lines{QStringLiteral("    // Added by FuseCraft for preload (P) test vectors: the registers and"),
                      QStringLiteral("    // latches that drive pins, whose state a preload sets.")};
    for (auto it = pins.cbegin(); it != pins.cend(); ++it)
        lines << QStringLiteral("    // FUSECRAFT_PRELOAD %1 %2").arg(it.key()).arg(it.value().second)
              << QStringLiteral("    // FUSECRAFT_REGISTER %1 %2").arg(it.value().first, it.value().second);
    for (const Cell &cell : cells) lines << QStringLiteral("    reg %1%2;").arg(hold, cell.instance);
    lines << QStringLiteral("    task fusecraft$preload_begin; begin");
    for (const Cell &cell : cells)
        lines << QStringLiteral("        %1%2 = %2.s; force %2.s = %1%2;").arg(hold, cell.instance);
    lines << QStringLiteral("`ifdef FUSECRAFT_TIMING_CHECKS");
    for (const Cell &cell : cells)
        if (cell.checked) lines << QStringLiteral("        force %1.checked.timing_checks.quiet = 1'b0;").arg(cell.instance);
    lines << QStringLiteral("`endif")
          << QStringLiteral("    end endtask")
          << QStringLiteral("    task fusecraft$preload; input integer pin; input value; begin")
          << QStringLiteral("        case (pin)");
    for (auto it = pins.cbegin(); it != pins.cend(); ++it)
        lines << QStringLiteral("        %1: %2%3 = value;").arg(it.key()).arg(hold, it.value().first);
    lines << QStringLiteral("        default: $display(\"FUSECRAFT_PRELOAD_ERROR invalid pin %0d\", pin);")
          << QStringLiteral("        endcase")
          << QStringLiteral("    end endtask")
          << QStringLiteral("    task fusecraft$preload_end; begin");
    // A register keeps the forced state; the clock level at the end of the
    // preload is not an edge.
    for (const Cell &cell : cells)
        lines << (cell.clocked ? QStringLiteral("        release %1.s; %1.c0 = %1.clk;")
                               : QStringLiteral("        release %1.s;")).arg(cell.instance);
    lines << QStringLiteral("`ifdef FUSECRAFT_TIMING_CHECKS");
    for (const Cell &cell : cells)
        if (cell.checked) lines << QStringLiteral("        release %1.checked.timing_checks.quiet;").arg(cell.instance);
    lines << QStringLiteral("`endif")
          << QStringLiteral("    end endtask");
    return netlist.left(end) + lines.join(QLatin1Char('\n')) + QLatin1Char('\n') + netlist.mid(end);
}

bool makeTimingStimulus(const SimDocument &document, const TimingNetlist &netlist,
                        const TimingStimulusOptions &options, TimingStimulus *result, QString *errorOut) {
    if (!result) return failed(errorOut, QStringLiteral("Missing stimulus destination."));
    if (document.vectors.isEmpty() || document.vectors.size() > 100000)
        return failed(errorOut, QStringLiteral("Timing simulation requires between 1 and 100000 test vectors."));
    if (options.vectorPeriodPs < 4 || options.vectorPeriodPs > 1000000000000ULL || options.vectorPeriodPs % 4)
        return failed(errorOut, QStringLiteral("The vector period must be a multiple of 4 ps, from 4 ps to 1 second."));
    if (options.dumpFileName.isEmpty() || QFileInfo(options.dumpFileName).fileName() != options.dumpFileName ||
        options.dumpFileName.contains(QLatin1Char('"')) || options.dumpFileName.contains(QLatin1Char('\\')) ||
        options.dumpFileName.contains(QLatin1Char('\n')) || options.dumpFileName.contains(QLatin1Char('\r')))
        return failed(errorOut, QStringLiteral("The waveform output needs a plain file name."));
    if (!validName(netlist.module) || netlist.ports.isEmpty() || netlist.ports.size() > 1024)
        return failed(errorOut, QStringLiteral("No supported fitted timing interface is available."));

    QHash<QString, bool> inverted;
    for (const auto &signal : document.signalsList) {
        const auto field = document.fields.constFind(signal.name.toLower());
        for (int bit = 0; bit < signal.members.size(); ++bit) {
            const QString key = signal.members[bit].toLower();
            bool polarity = signal.activeLow;
            if (signal.kind == SignalItem::Kind::FieldBus && field != document.fields.cend() && bit < field->members.size())
                polarity ^= field->members[bit].startsWith(QLatin1Char('!'));
            if (inverted.contains(key))
                return failed(errorOut, QStringLiteral("Signal %1 occurs more than once in ORDER.").arg(signal.members[bit]));
            inverted.insert(key, polarity);
        }
    }
    QSet<QString> names;
    for (const auto &port : netlist.ports) {
        if (!validName(port.name) || names.contains(port.name.toLower()))
            return failed(errorOut, QStringLiteral("Invalid or ambiguous fitted port %1.").arg(port.name));
        names.insert(port.name.toLower());
        if (port.direction == TimingPort::Direction::Input && !inverted.contains(port.name.toLower()))
            return failed(errorOut, QStringLiteral("Input %1 is missing from the test-vector ORDER list.").arg(port.name));
    }
    if (quint64(document.vectors.size()) * quint64(inverted.size()) > 4000000)
        return failed(errorOut, QStringLiteral("Timing stimulus exceeds four million pin states."));
    QHash<QString, int> preloadPins;
    QSet<int> mappedPins;
    for (const auto &mapping : netlist.preload) {
        preloadPins.insert(mapping.name.toLower(), mapping.pin);
        mappedPins.insert(mapping.pin);
    }
    // Source pin aliases are legal only when the fitter recorded storage on
    // that physical pad. NODE numbers must never become programming targets.
    for (auto pin = document.pinMeta.cbegin(); pin != document.pinMeta.cend(); ++pin) {
        bool ok = false;
        const int number = pin->pinNumber.toInt(&ok);
        if (ok && mappedPins.contains(number)) preloadPins.insert(pin.key(), number);
    }

    QString prefix = QStringLiteral("__fusecraft_");
    while (std::any_of(netlist.ports.cbegin(), netlist.ports.cend(), [&](const TimingPort &port) { return port.name.startsWith(prefix); }))
        prefix.prepend(QLatin1Char('_'));
    if (quint64(document.vectors.size()) * quint64(netlist.ports.size()) * quint64(prefix.size() + 80) * 3 > 64 * 1024 * 1024)
        return failed(errorOut, QStringLiteral("The generated timing stimulus would exceed 64 MiB."));
    const QString instance = prefix + QStringLiteral("dut");
    QStringList lines{QStringLiteral("`timescale 1ps/1ps"), QStringLiteral("module fusecraft_tb;")};
    QStringList connections;
    for (int i = 0; i < netlist.ports.size(); ++i) {
        const auto &port = netlist.ports[i];
        const QString wire = identifier(port.name);
        lines.append(QStringLiteral("    wire %1;").arg(wire));
        connections.append(wire);
        if (port.direction != TimingPort::Direction::Output) {
            const QString driver = prefix + QStringLiteral("drive_%1").arg(i);
            lines.append(QStringLiteral("    reg %1 = 1'bz;").arg(driver));
            lines.append(QStringLiteral("    assign %1= %2;").arg(wire, driver));
        }
    }
    lines.append(QStringLiteral("    %1%2 (%3);").arg(identifier(netlist.module), instance, connections.join(QStringLiteral(", "))));
    lines.append(QStringLiteral("    initial begin"));
    lines.append(QStringLiteral("        $dumpfile(\"%1\");").arg(options.dumpFileName));
    lines.append(QStringLiteral("        $dumpvars(0, %1);").arg(instance));
    const quint64 quarter = options.vectorPeriodPs / 4;
    bool preloading = false;
    for (int row = 0; row < document.vectors.size(); ++row) {
        bool preload = false;
        for (const auto &state : document.vectors[row].pinStates)
            preload |= state == QLatin1Char('P');
        if (preload) {
            if (netlist.preload.isEmpty())
                return failed(errorOut, QStringLiteral("Vector %1 requests preload, but the fitted netlist has no register preload mappings.").arg(row + 1));
            if (!preloading) lines.append(QStringLiteral("        %1.fusecraft$preload_begin();").arg(instance));
            preloading = true;
            QMap<int, QChar> loads;
            for (auto signal = inverted.cbegin(); signal != inverted.cend(); ++signal) {
                const QChar state = document.pinState(row, signal.key());
                if (state != QLatin1Char('0') && state != QLatin1Char('1') && state != QLatin1Char('X')) continue;
                const int pin = preloadPins.value(signal.key());
                if (!pin) {
                    const bool input = std::any_of(netlist.ports.cbegin(), netlist.ports.cend(), [&](const TimingPort &port) {
                        return port.direction == TimingPort::Direction::Input && port.name.compare(signal.key(), Qt::CaseInsensitive) == 0;
                    });
                    if (!input) return failed(errorOut, QStringLiteral("Vector %1 cannot preload %2: no bonded register mapping is recorded.").arg(row + 1).arg(signal.key()));
                    continue;
                }
                if (loads.contains(pin) && loads.value(pin) != state)
                    return failed(errorOut, QStringLiteral("Vector %1 gives conflicting preload values for aliases of pin %2.").arg(row + 1).arg(pin));
                loads.insert(pin, state);
            }
            lines.append(QStringLiteral("        // Preload vector %1").arg(row + 1));
            for (auto load = loads.cbegin(); load != loads.cend(); ++load)
                lines.append(QStringLiteral("        %1.fusecraft$preload(%2, 1'b%3);").arg(instance).arg(load.key()).arg(load.value().toLower()));
            for (int i = 0; i < netlist.ports.size(); ++i) {
                const auto &port = netlist.ports[i];
                if (port.direction == TimingPort::Direction::Output) continue;
                QChar state = document.pinState(row, port.name);
                if (preloadPins.contains(port.name.toLower())) state = QLatin1Char('Z');
                else if (state == QLatin1Char('C') || state == QLatin1Char('K')) continue;
                else if (state != QLatin1Char('0') && state != QLatin1Char('1') && state != QLatin1Char('X')) state = QLatin1Char('Z');
                lines.append(QStringLiteral("        %1drive_%2 = 1'b%3;").arg(prefix).arg(i).arg(state.toLower()));
            }
            lines.append(QStringLiteral("        #%1;").arg(options.vectorPeriodPs));
            continue;
        }
        if (preloading) {
            lines.append(QStringLiteral("        %1.fusecraft$preload_end();").arg(instance));
            preloading = false;
        }
        for (auto signal = inverted.cbegin(); signal != inverted.cend(); ++signal) {
            const QChar state = document.pinState(row, signal.key());
            if (!names.contains(signal.key()) && (state == QLatin1Char('0') || state == QLatin1Char('1') ||
                                                 state == QLatin1Char('C') || state == QLatin1Char('K')))
                return failed(errorOut, QStringLiteral("Vector %1 drives %2, which is not an external port in the fitted netlist.").arg(row + 1).arg(signal.key()));
        }
        lines.append(QStringLiteral("        // Vector %1").arg(row + 1));
        for (int phase = 0; phase < 3; ++phase) {
            if (phase) lines.append(QStringLiteral("        #%1;").arg(phase == 1 ? quarter : quarter * 2));
            for (int i = 0; i < netlist.ports.size(); ++i) {
                const auto &port = netlist.ports[i];
                const QChar state = document.pinState(row, port.name);
                if (port.direction == TimingPort::Direction::Output) {
                    if (state == QLatin1Char('0') || state == QLatin1Char('1') || state == QLatin1Char('C') || state == QLatin1Char('K'))
                        return failed(errorOut, QStringLiteral("Vector %1 drives output-only port %2. Use L/H for expected output levels.").arg(row + 1).arg(port.name));
                    continue;
                }
                const bool clock = state == QLatin1Char('C') || state == QLatin1Char('K');
                if (phase && !clock) continue;
                QChar value = QLatin1Char('z');
                if (clock) value = (state == QLatin1Char('C')) == (phase == 1) ? QLatin1Char('1') : QLatin1Char('0');
                else if (state == QLatin1Char('0') || state == QLatin1Char('1')) value = state;
                else if (port.direction == TimingPort::Direction::Input) {
                    if (state == QLatin1Char('X')) value = QLatin1Char('x');
                    else if (state != QLatin1Char('Z'))
                        return failed(errorOut, QStringLiteral("Vector %1 has output expectation %2 on input-only port %3.").arg(row + 1).arg(state).arg(port.name));
                }
                if (inverted.value(port.name.toLower()) && (value == QLatin1Char('0') || value == QLatin1Char('1')))
                    value = value == QLatin1Char('0') ? QLatin1Char('1') : QLatin1Char('0');
                lines.append(QStringLiteral("        %1drive_%2 = 1'b%3;").arg(prefix).arg(i).arg(value));
            }
        }
        lines.append(QStringLiteral("        #%1;").arg(quarter));
        if (lines.size() > 2000000)
            return failed(errorOut, QStringLiteral("The generated timing stimulus exceeds two million statements."));
    }
    lines.append(QStringLiteral("        $display(\"FUSECRAFT_TIMING_COMPLETE\");"));
    lines.append(QStringLiteral("        $finish;"));
    lines.append(QStringLiteral("    end\nendmodule\n"));
    TimingStimulus generated;
    generated.verilog = lines.join(QLatin1Char('\n'));
    generated.durationPs = quint64(document.vectors.size()) * options.vectorPeriodPs;
    generated.notes = {QStringLiteral("SDF propagation delays and modeled data, toggle and clock-enable setup/hold checks are simulated."),
                       QStringLiteral("C/K pulses switch at one quarter and three quarters of the vector period. Output expectations are observed, not driven or checked. P vectors load mapped registers as raw Q without polarity inversion.")};
    if (generated.verilog.size() > 64 * 1024 * 1024)
        return failed(errorOut, QStringLiteral("The generated timing stimulus exceeds 64 MiB."));
    *result = std::move(generated);
    if (errorOut) errorOut->clear();
    return true;
}
