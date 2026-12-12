// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

struct VcdEvent {
    quint64 time = 0; // Integer ticks in the file's timescale, without rounding.
    QString value;   // MSB first, lower-case 0/1/x/z; real variables keep a number.
};

struct VcdTrace {
    int width = 1;
    bool real = false;
    QVector<VcdEvent> events;
};

struct VcdSignal {
    QStringList hierarchy;
    QString scope;
    QString reference;
    QString fullName;
    QString identifier;
    int width = 1;
    int left = 0;
    int right = 0;
    bool hasRange = false;
    bool real = false;
    int traceIndex = -1; // Aliases share the same trace instead of copying events.
};

// A read-only simulation recording. Editable CUPL vectors remain in SimDocument.
class VcdDocument {
public:
    QVector<VcdSignal> signalsList;
    QVector<VcdTrace> traces;
    QString filePath;
    QString date;
    QString version;
    QStringList notes;
    int timescaleMultiplier = 1;
    QString timescaleUnit = QStringLiteral("ticks");
    bool hasTimescale = false;
    quint64 endTime = 0;
    quint64 eventCount = 0;

    void clear();
    bool loadFile(const QString &path, QString *errorOut = nullptr);
    bool loadText(const QString &text, QString *errorOut = nullptr);
    QString valueAt(int signalIndex, quint64 time) const;
    QString formatTime(quint64 time) const;
    QString formatValue(int signalIndex, quint64 time, int radix = 16) const;
    QVector<int> matchingSignals(const QStringList &names) const;

private:
    bool parse(const QByteArray &data, QString *errorOut);
};
