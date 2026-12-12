// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include "../linsim/SimDocument.h"

#include <QObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QTimer>

#include <memory>

struct TimingSimulationOptions {
    QString sourcePath;
    QString simulationPath;
    // Project context for the snapshot; tools run in the source's directory,
    // matching normal IDE builds even when the source is nested below it.
    QString projectDirectory;
    QString compilerProgram;
    // Complete selected compiler options, excluding the source file, which
    // the runner appends. Empty options use -j and the selected library.
    QStringList compilerArguments;
    QString libraryPath;
    QString cellsPath;
    // Providing both paths skips compilation and uses these fitted artifacts.
    QString netlistPath;
    QString sdfPath;
    QString iverilogProgram;
    QString vvpProgram;
    QString iverilogBase;
    QString outputPath;
    quint64 vectorPeriodPs = 100000;
    int processTimeoutMs = 120000;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
};

class TimingSimulationRunner : public QObject {
    Q_OBJECT
public:
    explicit TimingSimulationRunner(QObject *parent = nullptr);
    ~TimingSimulationRunner() override;
    bool start(const TimingSimulationOptions &options, const SimDocument &stimulus,
               QString *errorOut = nullptr);
    bool start(const TimingSimulationOptions &options, QString *errorOut = nullptr);
    void cancel();
    bool isRunning() const { return running_; }
    QString log() const { return log_; }
    static void discoverIcarus(TimingSimulationOptions *options);

Q_SIGNALS:
    void output(const QString &text);
    void phaseChanged(const QString &phase);
    void finished(bool succeeded, const QString &vcdPath, const QString &error);

private:
    enum class Phase { Compile, Fit, Prepare, Simulate };
    void launch(Phase phase, const QString &program, const QStringList &arguments);
    void consume();
    void processFinished(int code, QProcess::ExitStatus status);
    void stopProcess();
    void finish(bool succeeded, const QString &error = QString());
    bool prepareProject(QString *errorOut);
    bool prepareFitter(QString *errorOut);
    bool prepareSimulation(QString *errorOut);
    bool publishRecording(QString *errorOut);
    void appendLog(const QString &text);

    TimingSimulationOptions options_;
    SimDocument stimulus_;
    std::unique_ptr<QTemporaryDir> workspace_;
    QProcess process_;
    QTimer deadline_;
    QString workingDirectory_;
    QString sourceArgument_;
    QString netlistPath_;
    QString sdfPath_;
    QString dumpName_;
    QString log_;
    QString phaseLog_;
    QString failure_;
    Phase phase_ = Phase::Compile;
    bool running_ = false;
    bool cancelled_ = false;
};
