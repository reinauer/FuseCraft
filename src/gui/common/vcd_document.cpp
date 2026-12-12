// SPDX-License-Identifier: BSD-2-Clause
#include "vcd_document.h"

#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <limits>

namespace {
constexpr qsizetype kMaxFileBytes = 64 * 1024 * 1024;
constexpr qsizetype kMaxSignals = 100000;
constexpr int kMaxWidth = 4096;
constexpr quint64 kMaxEvents = 2000000;
constexpr quint64 kMaxValueCharacters = 64 * 1024 * 1024;

class Reader {
public:
    explicit Reader(const QByteArray &bytes) : bytes_(bytes) {}

    QByteArray next() {
        while (pos_ < bytes_.size() && space(bytes_[pos_])) {
            if (bytes_[pos_] == '\n') ++line;
            ++pos_;
        }
        const qsizetype begin = pos_;
        tokenLine = line;
        while (pos_ < bytes_.size() && !space(bytes_[pos_])) ++pos_;
        return bytes_.mid(begin, pos_ - begin);
    }

    bool block(QVector<QByteArray> &words, qsizetype maxWords = 1024) {
        for (;;) {
            const QByteArray word = next();
            if (word.isEmpty()) return fail(QStringLiteral("Unterminated declaration; expected $end."));
            if (word == "$end") return true;
            if (word.size() > 16384)
                return fail(QStringLiteral("Declaration token is too long."));
            if (words.size() >= maxWords)
                return fail(QStringLiteral("Declaration is too large."));
            words.append(word);
        }
    }

    bool fail(const QString &message) {
        error = QStringLiteral("VCD line %1: %2").arg(tokenLine).arg(message);
        return false;
    }

    QString error;
    int line = 1;
    int tokenLine = 1;

private:
    static bool space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'; }
    const QByteArray &bytes_;
    qsizetype pos_ = 0;
};

QString joined(const QVector<QByteArray> &words) {
    QStringList parts;
    for (const QByteArray &word : words) parts.append(QString::fromUtf8(word));
    return parts.join(QLatin1Char(' '));
}

bool unsignedDecimal(const QByteArray &text, quint64 *value) {
    if (text.isEmpty()) return false;
    quint64 result = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
        const unsigned digit = unsigned(c - '0');
        if (result > (std::numeric_limits<quint64>::max() - digit) / 10) return false;
        result = result * 10 + digit;
    }
    *value = result;
    return true;
}

QString unescaped(QString name) {
    if (name.startsWith(QLatin1Char('\\'))) name.remove(0, 1);
    return name;
}

QString withoutRange(const QString &name) {
    static const QRegularExpression range(QStringLiteral("\\[[+-]?\\d+(?::[+-]?\\d+)?\\]$"));
    QString result = name;
    result.remove(range);
    return result;
}

QString radixValue(const QString &bits, int radix) {
    if (radix == 2) return bits.toUpper();
    if (bits.contains(QLatin1Char('x')) || bits.contains(QLatin1Char('z'))) {
        const QChar first = bits.isEmpty() ? QLatin1Char('x') : bits.front();
        if (bits == QString(bits.size(), first)) return QString(first).toUpper();
        return bits.toUpper(); // Never disguise partially unknown buses as numbers.
    }
    if (radix == 10) {
        // Decimal conversion also works for buses wider than a machine integer.
        QString decimal = QStringLiteral("0");
        for (QChar bit : bits) {
            int carry = bit == QLatin1Char('1') ? 1 : 0;
            for (qsizetype i = decimal.size(); i-- > 0;) {
                const int digit = decimal[i].digitValue() * 2 + carry;
                decimal[i] = QChar(QLatin1Char('0').unicode() + digit % 10);
                carry = digit / 10;
            }
            if (carry) decimal.prepend(QLatin1Char('1'));
        }
        return decimal;
    }
    const int chunk = radix == 8 ? 3 : 4;
    QString result;
    for (qsizetype end = bits.size(); end > 0;) {
        const qsizetype begin = std::max<qsizetype>(0, end - chunk);
        unsigned value = 0;
        for (qsizetype i = begin; i < end; ++i) value = value * 2 + (bits[i] == QLatin1Char('1'));
        result.prepend(QLatin1Char("0123456789ABCDEF"[value]));
        end = begin;
    }
    return result;
}
} // namespace

void VcdDocument::clear() { *this = VcdDocument{}; }

bool VcdDocument::loadFile(const QString &path, QString *errorOut) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorOut) *errorOut = file.errorString();
        return false;
    }
    if (file.size() > kMaxFileBytes) {
        if (errorOut) *errorOut = QStringLiteral("VCD recordings larger than 64 MiB are not supported.");
        return false;
    }
    const QByteArray data = file.read(kMaxFileBytes + 1);
    if (file.error() != QFileDevice::NoError) {
        if (errorOut) *errorOut = file.errorString();
        return false;
    }
    VcdDocument parsed;
    if (!parsed.parse(data, errorOut)) return false;
    parsed.filePath = QFileInfo(path).absoluteFilePath();
    *this = std::move(parsed);
    return true;
}

bool VcdDocument::loadText(const QString &text, QString *errorOut) {
    if (text.size() > kMaxFileBytes) {
        if (errorOut) *errorOut = QStringLiteral("VCD recordings larger than 64 MiB are not supported.");
        return false;
    }
    VcdDocument parsed;
    if (!parsed.parse(text.toUtf8(), errorOut)) return false;
    *this = std::move(parsed);
    return true;
}

bool VcdDocument::parse(const QByteArray &data, QString *errorOut) {
    Reader r(data);
    const auto fail = [&](const QString &message) {
        r.fail(message);
        if (errorOut) *errorOut = r.error;
        return false;
    };
    if (data.size() > kMaxFileBytes) return fail(QStringLiteral("Recording exceeds 64 MiB."));
    if (data.contains('\0')) return fail(QStringLiteral("Unexpected NUL byte."));
    QStringList scope;
    QHash<QByteArray, int> codes;
    QSet<QString> names;
    bool definitions = true;
    bool dumpBlock = false;
    quint64 now = 0;
    quint64 storedCharacters = 0;
    quint64 nameCharacters = 0;
    const QSet<QByteArray> types = {"event", "integer", "parameter", "real", "realtime", "reg",
        "supply0", "supply1", "time", "tri", "triand", "trior", "trireg", "tri0", "tri1", "wand", "wire", "wor"};
    for (QByteArray token = r.next(); !token.isEmpty(); token = r.next()) {
        if (token.startsWith('$')) {
            if (token == "$end" && !definitions) {
                if (!dumpBlock) return fail(QStringLiteral("Unexpected $end."));
                dumpBlock = false;
                continue;
            }
            if (!definitions && (token == "$dumpvars" || token == "$dumpall" ||
                                  token == "$dumpon" || token == "$dumpoff")) {
                if (dumpBlock) return fail(QStringLiteral("Nested dump command."));
                dumpBlock = true;
                continue;
            }
            QVector<QByteArray> words;
            if (!r.block(words)) {
                if (errorOut) *errorOut = r.error;
                return false;
            }
            if (token == "$comment") continue;
            if (!definitions) return fail(QStringLiteral("Unexpected command %1 in value changes.").arg(QString::fromUtf8(token)));
            if (token == "$date") date = joined(words);
            else if (token == "$version") version = joined(words);
            else if (token == "$timescale") {
                if (hasTimescale) return fail(QStringLiteral("More than one timescale declaration."));
                static const QRegularExpression pattern(QStringLiteral("^(1|10|100)\\s*(s|ms|us|ns|ps|fs)$"));
                const auto match = pattern.match(joined(words));
                if (!match.hasMatch()) return fail(QStringLiteral("Invalid timescale; expected 1, 10 or 100 followed by s, ms, us, ns, ps or fs."));
                timescaleMultiplier = match.captured(1).toInt();
                timescaleUnit = match.captured(2);
                hasTimescale = true;
            } else if (token == "$scope") {
                if (words.size() != 2 || scope.size() >= 256) return fail(QStringLiteral("Invalid or excessively nested scope."));
                scope.append(unescaped(QString::fromUtf8(words[1])));
            } else if (token == "$upscope") {
                if (!words.isEmpty() || scope.isEmpty()) return fail(QStringLiteral("Unmatched $upscope."));
                scope.removeLast();
            } else if (token == "$var") {
                if (words.size() < 4 || !types.contains(words[0])) return fail(QStringLiteral("Invalid or unsupported variable declaration."));
                if (signalsList.size() >= kMaxSignals) return fail(QStringLiteral("Recording has more than 100000 signals."));
                quint64 width = 0;
                if (!unsignedDecimal(words[1], &width) || width == 0 || width > kMaxWidth)
                    return fail(QStringLiteral("Signal width must be between 1 and 4096 bits."));
                VcdSignal signal;
                signal.width = int(width);
                signal.real = words[0] == "real" || words[0] == "realtime";
                signal.hierarchy = scope;
                signal.scope = scope.join(QLatin1Char('.'));
                signal.reference = unescaped(QString::fromUtf8(words[3]));
                signal.identifier = QString::fromLatin1(words[2]);
                signal.left = signal.width - 1;
                if (words.size() > 4) {
                    QByteArray range;
                    for (qsizetype i = 4; i < words.size(); ++i) range += words[i];
                    static const QRegularExpression rangePattern(QStringLiteral("^\\[([+-]?\\d+)(?::([+-]?\\d+))?\\]$"));
                    const auto match = rangePattern.match(QString::fromLatin1(range));
                    bool leftOk = false, rightOk = true;
                    signal.left = match.captured(1).toInt(&leftOk);
                    signal.right = match.captured(2).isEmpty() ? signal.left : match.captured(2).toInt(&rightOk);
                    if (!match.hasMatch() || !leftOk || !rightOk ||
                        std::abs(qint64(signal.left) - signal.right) + 1 != signal.width)
                        return fail(QStringLiteral("Signal range does not match its width."));
                    signal.hasRange = true;
                    signal.reference += QString::fromLatin1(range);
                }
                signal.fullName = signal.scope.isEmpty() ? signal.reference : signal.scope + QLatin1Char('.') + signal.reference;
                nameCharacters += quint64(signal.fullName.size());
                if (signal.fullName.size() > 16384 || nameCharacters > 16 * 1024 * 1024)
                    return fail(QStringLiteral("Signal names exceed the metadata storage limit."));
                const QString key = scope.join(QChar(0x1f)) + QChar(0x1f) + signal.reference;
                if (names.contains(key)) return fail(QStringLiteral("Duplicate signal %1.").arg(signal.fullName));
                names.insert(key);
                const auto existing = codes.constFind(words[2]);
                if (existing != codes.cend()) {
                    signal.traceIndex = existing.value();
                    if (traces[signal.traceIndex].width != signal.width || traces[signal.traceIndex].real != signal.real)
                        return fail(QStringLiteral("Aliases have incompatible widths or types."));
                } else {
                    signal.traceIndex = int(traces.size());
                    codes.insert(words[2], signal.traceIndex);
                    VcdTrace trace;
                    trace.width = signal.width;
                    trace.real = signal.real;
                    traces.append(trace);
                }
                signalsList.append(signal);
            } else if (token == "$enddefinitions") {
                if (!words.isEmpty() || !scope.isEmpty()) return fail(QStringLiteral("Unclosed scope or invalid end of definitions."));
                definitions = false;
            } else return fail(QStringLiteral("Unsupported declaration %1.").arg(QString::fromUtf8(token)));
            continue;
        }
        if (definitions) return fail(QStringLiteral("Value change before $enddefinitions."));
        if (token.startsWith('#')) {
            quint64 time = 0;
            if (!unsignedDecimal(token.mid(1), &time) || time < now)
                return fail(QStringLiteral("Invalid, overflowing or decreasing timestamp."));
            now = endTime = time;
            continue;
        }
        const char kind = char(std::tolower(static_cast<unsigned char>(token[0])));
        QByteArray code;
        QByteArray value;
        const bool real = kind == 'r';
        if (kind == 'b' || real) {
            value = token.mid(1).toLower();
            code = r.next();
            if (value.isEmpty() || code.isEmpty()) return fail(QStringLiteral("Truncated value change."));
        } else if (kind == '0' || kind == '1' || kind == 'x' || kind == 'z') {
            value = QByteArray(1, kind);
            code = token.mid(1);
        } else return fail(QStringLiteral("Unsupported value change %1.").arg(QString::fromUtf8(token.left(40))));
        const auto found = codes.constFind(code);
        if (found == codes.cend()) return fail(QStringLiteral("Value change refers to an undeclared identifier."));
        VcdTrace &trace = traces[found.value()];
        if (trace.real != real) return fail(QStringLiteral("Value type differs from its declaration."));
        if (real) {
            bool ok = false;
            const double number = value.toDouble(&ok);
            if (value.size() > 128 || !ok || !std::isfinite(number)) return fail(QStringLiteral("Invalid real value."));
        } else {
            if (value.size() > trace.width) return fail(QStringLiteral("Value is wider than its declared signal."));
            for (char bit : value)
                if (bit != '0' && bit != '1' && bit != 'x' && bit != 'z') return fail(QStringLiteral("Invalid binary value."));
            if (value.size() < trace.width) {
                const char fill = value[0] == 'x' || value[0] == 'z' ? value[0] : '0';
                value.prepend(QByteArray(trace.width - value.size(), fill));
            }
        }
        const QString normalized = QString::fromLatin1(value);
        if (!trace.events.isEmpty() && trace.events.back().value == normalized) continue;
        if (++eventCount > kMaxEvents || storedCharacters + quint64(normalized.size()) > kMaxValueCharacters)
            return fail(QStringLiteral("Recording exceeds the event or value storage limit."));
        storedCharacters += quint64(normalized.size());
        trace.events.append(VcdEvent{now, normalized});
    }
    if (definitions) return fail(QStringLiteral("Missing $enddefinitions."));
    if (dumpBlock) return fail(QStringLiteral("Unterminated dump command; expected $end."));
    if (signalsList.isEmpty()) return fail(QStringLiteral("Recording contains no signals."));
    if (!hasTimescale) notes.append(QStringLiteral("No timescale was declared; positions are shown in raw simulation ticks."));
    if (errorOut) errorOut->clear();
    return true;
}

QString VcdDocument::valueAt(int signalIndex, quint64 time) const {
    if (signalIndex < 0 || signalIndex >= signalsList.size()) return QString();
    const VcdSignal &signal = signalsList[signalIndex];
    const auto &events = traces[signal.traceIndex].events;
    const auto after = std::upper_bound(events.cbegin(), events.cend(), time,
                                       [](quint64 t, const VcdEvent &event) { return t < event.time; });
    if (after == events.cbegin()) return signal.real ? QStringLiteral("?") : QString(signal.width, QLatin1Char('x'));
    return (after - 1)->value;
}

QString VcdDocument::formatTime(quint64 time) const {
    if (!hasTimescale) return QString::number(time) + QStringLiteral(" ticks");
    const QStringList units = {QStringLiteral("fs"), QStringLiteral("ps"), QStringLiteral("ns"),
                               QStringLiteral("us"), QStringLiteral("ms"), QStringLiteral("s")};
    int unit = int(units.indexOf(timescaleUnit));
    QString digits = QString::number(time);
    if (time == 0) return digits + QLatin1Char(' ') + timescaleUnit;
    if (timescaleMultiplier == 10) digits += QLatin1Char('0');
    if (timescaleMultiplier == 100) digits += QStringLiteral("00");
    int decimals = 0;
    while (unit < units.size() - 1 && digits.size() - decimals > 3) {
        ++unit;
        decimals += 3;
    }
    if (decimals) {
        while (digits.size() <= decimals) digits.prepend(QLatin1Char('0'));
        digits.insert(digits.size() - decimals, QLatin1Char('.'));
        while (digits.endsWith(QLatin1Char('0'))) digits.chop(1);
        if (digits.endsWith(QLatin1Char('.'))) digits.chop(1);
    }
    return digits + QLatin1Char(' ') + units[unit];
}

QString VcdDocument::formatValue(int signalIndex, quint64 time, int radix) const {
    if (signalIndex < 0 || signalIndex >= signalsList.size()) return QString();
    const QString value = valueAt(signalIndex, time);
    return signalsList[signalIndex].real ? value : radixValue(value, radix);
}

QVector<int> VcdDocument::matchingSignals(const QStringList &names) const {
    QVector<int> matches;
    for (int i = 0; i < signalsList.size(); ++i) {
        const VcdSignal &signal = signalsList[i];
        for (QString name : names) {
            name = unescaped(name);
            if (name.startsWith(QLatin1Char('!'))) name.remove(0, 1);
            if (signal.fullName == name || signal.reference == name ||
                withoutRange(signal.reference) == name || signal.fullName.endsWith(QLatin1Char('.') + name)) {
                matches.append(i);
                break;
            }
        }
    }
    return matches;
}
