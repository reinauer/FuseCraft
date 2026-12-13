// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

// A missing value is distinct from zero. Keep the fitter's estimate markers
// alongside the number so sorting never discards qualifications such as +/~.
struct TimingValue {
    double number = 0;
    bool known = false;
    QString text;

    static TimingValue parse(const QString &text);
    QString display() const;
};

struct TimingPath {
    QString kind;
    QString from;
    QString to;
    QString pin;
    QString location;
    QString detail;
    TimingValue minimum;
    TimingValue maximum;
};

struct TimingRegister {
    QString name;
    QString macrocell;
    QString type;
    QString clock;
    QString kind;
    QString data;
    TimingValue setup;
    TimingValue hold;
    TimingValue ceSetup;
    TimingValue ceHold;
};

struct TimingClock {
    QString name;
    QString from;
    QString to;
    QString kind;
    TimingValue pathDelay;
    TimingValue minPeriod;
    TimingValue frequency;
    QString detail;
};

struct TimingReport {
    enum class Format { None, Atf150x, Xc9500xl, Mach };
    Format format = Format::None;
    QString sourcePath;
    QString design;
    QString device;
    QString speedGrade;
    QString units;
    QStringList conditions;
    QStringList notes;
    QVector<TimingPath> paths;
    QVector<TimingRegister> registers;
    QVector<TimingClock> clocks;
    bool unavailable = false;

    bool recognized() const { return format != Format::None; }
    bool hasRows() const { return !paths.isEmpty() || !registers.isEmpty() || !clocks.isEmpty(); }
    static TimingReport parse(const QString &text, const QString &sourcePath = {});
    static TimingReport load(const QString &path, QString *error = nullptr);
};
