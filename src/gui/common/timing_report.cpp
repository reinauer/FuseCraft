// SPDX-License-Identifier: BSD-2-Clause
#include "timing_report.h"

#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <cmath>

namespace {

QString endpoint(const QString &value) {
    return value == QStringLiteral("-") || value == QStringLiteral("..") ? QString() : value;
}

QStringList words(const QString &line) {
    return line.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
}

void appendNote(QStringList &notes, const QString &line) {
    if (!line.isEmpty() && (notes.isEmpty() || notes.last() != line)) notes << line;
}

void parsePaths(TimingReport &report, const QStringList &lines) {
    enum class Section { None, Metadata, Outputs, Registers, Clocks, Notes };
    Section section = Section::None;
    static const QRegularExpression model(QStringLiteral(
        "^Timing model\\s*:\\s*([^,]+),\\s*speed grade\\s+(-[0-9]+)(.*)$"));
    static const QRegularExpression unavailable(QStringLiteral(
        "^Timing data for (\\S+) is not available.*$"));
    static const QRegularExpression clock(QStringLiteral(
        "^(.*?) \\((.*?)\\): (?:register to register (\\S+) ns(?: \\((\\S+) to (\\S+)\\))?, )?minimum clock period "
        "(\\S+) ns, fMAX (\\S+) MHz(.*)$"));
    bool continuingCondition = false;
    // machfitr's ispMACH 4000 reports have a Path column after Slew.
    bool pathColumn = false;
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line == QStringLiteral("** Path Delays **")) {
            section = Section::Metadata;
            continue;
        }
        if (section == Section::None) continue;
        // The timing section ends before the fitter resumes writing outputs.
        if (line.startsWith(QStringLiteral("Creating ")) ||
            (line.startsWith(QStringLiteral("** ")) && line.endsWith(QStringLiteral(" **")))) break;
        if (line.isEmpty()) {
            continuingCondition = false;
            continue;
        }
        const auto modelMatch = model.match(line);
        if (modelMatch.hasMatch()) {
            report.device = modelMatch.captured(1).trimmed();
            report.speedGrade = modelMatch.captured(2);
            appendNote(report.notes, modelMatch.captured(3).trimmed());
            continue;
        }
        const auto unavailableMatch = unavailable.match(line);
        if (unavailableMatch.hasMatch()) {
            report.device = unavailableMatch.captured(1);
            report.unavailable = true;
            appendNote(report.notes, line);
            continue;
        }
        if (line == QStringLiteral("Outputs")) { section = Section::Outputs; continue; }
        if (line == QStringLiteral("Registers")) { section = Section::Registers; continue; }
        if (line == QStringLiteral("Clock frequency") || line == QStringLiteral("Derived clocks")) { section = Section::Clocks; continue; }
        if (line.startsWith(QStringLiteral("+ :")) || line.startsWith(QStringLiteral("~ :")) ||
            line.startsWith(QStringLiteral("tPD:"))) section = Section::Notes;
        if (section == Section::Metadata) {
            const bool condition = line.startsWith(QStringLiteral("Technology")) ||
                line.startsWith(QStringLiteral("Input buffer")) ||
                line.startsWith(QStringLiteral("Output buffer"));
            if (condition || (continuingCondition && raw.startsWith(QLatin1Char(' ')))) {
                report.conditions << line;
                continuingCondition = true;
            } else {
                appendNote(report.notes, line);
                continuingCondition = false;
            }
            continue;
        }
        QStringList fields = words(line);
        if (section == Section::Outputs) {
            if (line.startsWith(QStringLiteral("Pin "))) {
                pathColumn = fields.size() > 4 && fields[4] == QStringLiteral("Path");
                continue;
            }
            const QString route = pathColumn && fields.size() > 4 ? fields.takeAt(4) : QString();
            if (fields.size() < 13) {
                appendNote(report.notes, QStringLiteral("Unrecognized output row: %1").arg(line));
                continue;
            }
            QString detail = QStringLiteral("%1, %2 slew").arg(fields[2], fields[3]);
            if (!route.isEmpty()) detail += QStringLiteral(", %1").arg(route);
            detail += QStringLiteral("; OE %1").arg(fields[12]);
            const struct { const char *kind; int value; int source; } columns[] = {
                {"tPD", 4, 5}, {"tCO", 6, 7}, {"tAO", 8, 9},
                {"tOE", 10, 13}, {"tOD", 11, 13}
            };
            for (const auto &column : columns) {
                TimingPath path;
                path.kind = QString::fromLatin1(column.kind);
                if (column.source < fields.size()) path.from = endpoint(fields[column.source]);
                path.to = fields[1];
                path.pin = endpoint(fields[0]);
                path.detail = detail;
                path.maximum = TimingValue::parse(fields[column.value]);
                report.paths << path;
            }
        } else if (section == Section::Registers) {
            if (line.startsWith(QStringLiteral("MC "))) continue;
            if (fields.size() != 8 && fields.size() != 10) {
                appendNote(report.notes, QStringLiteral("Unrecognized register row: %1").arg(line));
                continue;
            }
            TimingRegister reg;
            reg.macrocell = fields[0]; reg.name = fields[1]; reg.type = fields[2];
            reg.clock = endpoint(fields[3]); reg.kind = endpoint(fields[4]);
            reg.setup = TimingValue::parse(fields[5]); reg.hold = TimingValue::parse(fields[6]);
            reg.data = endpoint(fields[7]);
            if (fields.size() == 10) {
                reg.ceSetup = TimingValue::parse(fields[8]);
                reg.ceHold = TimingValue::parse(fields[9]);
            }
            report.registers << reg;
        } else if (section == Section::Clocks) {
            const auto match = clock.match(line);
            if (match.hasMatch()) {
                TimingClock entry;
                entry.name = match.captured(1); entry.kind = match.captured(2);
                entry.pathDelay = TimingValue::parse(match.captured(3));
                entry.from = endpoint(match.captured(4));
                entry.to = endpoint(match.captured(5));
                entry.minPeriod = TimingValue::parse(match.captured(6));
                entry.frequency = TimingValue::parse(match.captured(7));
                entry.detail = match.captured(8).trimmed();
                if (!entry.from.isEmpty()) entry.detail.prepend(entry.from + QStringLiteral(" → ") + entry.to);
                report.clocks << entry;
            } else appendNote(report.notes, line);
        } else appendNote(report.notes, line);
    }
}

void parseMach(TimingReport &report, const QStringList &lines) {
    bool rows = false, key = false;
    report.units = QStringLiteral("switch-matrix passes");
    static const QRegularExpression title(QStringLiteral("^\\* Design Name = (.*?) \\*$"));
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        const auto titleMatch = title.match(line);
        if (titleMatch.hasMatch()) report.design = titleMatch.captured(1);
        if (line.contains(QStringLiteral("#levels"))) report.units = QStringLiteral("interconnect levels");
        if (line == QStringLiteral("Timing Analysis KEY:")) { key = true; continue; }
        if (line.startsWith(QStringLiteral("SIGNAL NAME"))) {
            rows = line.contains(QStringLiteral("min"));
            key = false;
            continue;
        }
        if (line.startsWith(QStringLiteral("TSU")) && line.contains(QStringLiteral("TCO"))) {
            key = false;
            continue;
        }
        if (line.contains(QStringLiteral("recursive combinatorial"))) {
            report.unavailable = true;
            appendNote(report.notes, line);
        }
        if (line.contains(QStringLiteral("NO DELAYS"))) {
            appendNote(report.notes, QStringLiteral("The report contains no timing paths."));
            continue;
        }
        if (key && !line.isEmpty()) appendNote(report.notes, line);
        if (!rows || line.isEmpty()) continue;
        const QStringList fields = words(line);
        if (fields.size() != 9) {
            if (!line.contains(QStringLiteral("***")))
                appendNote(report.notes, QStringLiteral("Unrecognized timing row: %1").arg(line));
            continue;
        }
        const char *const kinds[] = {"TSU", "TCO", "TPD", "TCR"};
        for (int i = 0; i < 4; ++i) {
            TimingPath path;
            path.kind = QString::fromLatin1(kinds[i]);
            if (i == 0 || i == 2) path.to = fields[0];
            else path.from = fields[0];
            path.minimum = TimingValue::parse(fields[1 + 2 * i]);
            path.maximum = TimingValue::parse(fields[2 + 2 * i]);
            path.detail = QStringLiteral("The report does not identify the opposite endpoint.");
            report.paths << path;
        }
    }
    report.conditions.prepend(QStringLiteral("Structural path counts; not elapsed time in nanoseconds."));
    appendNote(report.notes, QStringLiteral("Device, speed grade, hold times and clock frequency are not recorded in this report."));
}

} // namespace

TimingValue TimingValue::parse(const QString &source) {
    TimingValue value;
    value.text = source.trimmed();
    static const QRegularExpression number(QStringLiteral("^([+-]?(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+))([+~]*)$"));
    const auto match = number.match(value.text);
    if (!match.hasMatch()) return value;
    bool ok = false;
    value.number = match.captured(1).toDouble(&ok);
    value.known = ok && std::isfinite(value.number);
    return value;
}

QString TimingValue::display() const {
    return known ? text : QString::fromUtf8("—");
}

TimingReport TimingReport::parse(const QString &text, const QString &path) {
    TimingReport report;
    report.sourcePath = path;
    const QStringList lines = text.split(QRegularExpression(QStringLiteral("\\r\\n|\\n|\\r")));
    if (text.contains(QStringLiteral("** Path Delays **"))) {
        report.format = text.startsWith(QStringLiteral("xc95fit fit report")) ? Format::Xc9500xl : Format::Atf150x;
        report.units = QStringLiteral("ns");
        parsePaths(report, lines);
    } else if (text.contains(QStringLiteral("TIMING ANALYSIS")) &&
               text.contains(QStringLiteral("Timing Analysis KEY:"))) {
        report.format = Format::Mach;
        parseMach(report, lines);
    } else {
        report.notes << QStringLiteral("No supported timing section was found. Enable timing reports in the fitter and build the design.");
    }
    return report;
}

TimingReport TimingReport::load(const QString &path, QString *error) {
    if (error) error->clear();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = file.errorString();
        return {};
    }
    constexpr qint64 limit = 16 * 1024 * 1024;
    if (file.size() > limit) {
        if (error) *error = QStringLiteral("The timing report is larger than 16 MiB.");
        return {};
    }
    // Fitter reports use the same single-byte source character set as CUPL.
    return parse(QString::fromLatin1(file.readAll()), QFileInfo(path).absoluteFilePath());
}
