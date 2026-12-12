// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

class SimDocument;

struct TimingPort {
    enum class Direction { Input, Output, InOut };
    QString name;
    Direction direction = Direction::Input;
};

struct TimingNetlist {
    QString module;
    QVector<TimingPort> ports;
};

struct TimingStimulusOptions {
    quint64 vectorPeriodPs = 100000;
    QString dumpFileName;
};

struct TimingStimulus {
    QString verilog;
    QStringList notes;
    quint64 durationPs = 0;
};

// Reads the scalar-port netlists emitted by the ATF150x fitter. This is not a
// general Verilog parser: unsupported interfaces have an explicit diagnostic.
bool parseTimingNetlist(const QString &text, TimingNetlist *result, QString *errorOut = nullptr);
bool makeTimingStimulus(const SimDocument &document, const TimingNetlist &netlist,
                        const TimingStimulusOptions &options, TimingStimulus *result,
                        QString *errorOut = nullptr);
