// SPDX-License-Identifier: BSD-2-Clause
#pragma once

// File > New Project from JED/POF: jedsim --project writes an editable
// project for a fuse map, then the IDE rebuilds it and compares the result
// with the original, as the project's validate.py does, without Python.

#include <QDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QString>
#include <QStringList>

#include <functional>

class DeviceLibrary;
class QCheckBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QTextBrowser;

struct RecoverRequest {
    QString fuseMap;    // the .jed or .pof to read
    QString folder;     // the project folder: new, or empty
    QString device;     // jedsim -d: the device of a map that does not name it
    QString library;    // jedsim -u
    bool validate = true;
};

struct RecoverResult {
    enum class Outcome { Running, Project, Refused, Hdl, Failed, Cancelled };
    Outcome outcome = Outcome::Running;
    QString error;          // why there is no project: jedsim's message
    QJsonObject manifest;   // project.json
    QString source;         // the main source of the project, or the HDL file
    QString vectors;        // the test vectors (recovered.si), if any
    // The validation: PASS, FAIL, INCONCLUSIVE or NOT RUN with the reason,
    // as validate.py prints it; empty if it did not run.
    QString validation;
    int validationStatus = -1;  // 0 PASS, 1 FAIL, 2 INCONCLUSIVE, 3 NOT RUN, -1 none
};

// Runs jedsim --project and the validation in the background. A map whose
// family has no project target (jedsim refuses it, but its logic exports as
// HDL) ends as Refused; exportHdl() then writes Verilog or VHDL instead.
class RecoverJob : public QObject {
    Q_OBJECT

public:
    enum ValidationStatus { Pass = 0, Fail = 1, Inconclusive = 2, NotRun = 3 };

    explicit RecoverJob(const RecoverRequest &request, QObject *parent = nullptr);
    ~RecoverJob() override;

    void start();
    void exportHdl(bool vhdl);
    void cancel();
    bool isRunning() const { return m_running; }
    const RecoverRequest &request() const { return m_request; }
    const RecoverResult &result() const { return m_result; }

    // The default project folder for a fuse map: <name>-recovered beside it,
    // or <name>-recovered-2, ... if that exists and is not empty.
    static QString defaultFolder(const QString &fuseMap);
    // Why folder cannot take a project (it exists and is not an empty
    // folder); empty if it can.
    static QString folderProblem(const QString &folder);

signals:
    void progress(const QString &text);
    void finished();

private:
    using Next = std::function<void(int exitCode, const QString &output, const QString &errors)>;
    void run(const QString &tool, const QStringList &args, const QString &workingDir,
             bool merged, Next next);
    void projectWritten(int exitCode, const QString &errors);
    void probeHdl(const QString &jedsimError);
    void finish(RecoverResult::Outcome outcome);
    QStringList decoderArgs() const;
    QStringList libraryArgs() const;

    // The validation, step by step as in validate.py.
    void validateProject();
    void buildStep(int index);
    void compare(int mode, const QStringList &tried, const QString &reason);
    void sample(const QStringList &tried, const QString &reason);
    void compareOptions(int status, const QString &detail);
    void validated(int status, const QString &detail);
    QStringList expandStep(const QJsonArray &step) const;
    QString toolPath(const QString &tool) const;
    // The program and leading arguments that start tool: a Quartus II
    // program may run through $FUSECRAFT_QUARTUS, a MAX+PLUS II program
    // through $FUSECRAFT_MAXPLUS, an ispLEVER Classic step through
    // $FUSECRAFT_ISPLEVER and XEMAKE6 through $FUSECRAFT_XEPLD, as in
    // validate.py.
    QStringList toolCommand(const QString &tool) const;
    void logLine(const QString &text);

    RecoverRequest m_request;
    RecoverResult m_result;
    QString m_folder;
    QProcess *m_process = nullptr;
    QProcessEnvironment m_stepEnvironment;
    QString m_log;
    QString m_optionsBefore;
    bool m_running = false;
    bool m_cancelled = false;
};

// Asks for the fuse map, the project folder, an optional device and whether
// to validate.
class RecoverProjectDialog : public QDialog {
    Q_OBJECT

public:
    RecoverProjectDialog(DeviceLibrary *library, const RecoverRequest &initial,
                         QWidget *parent = nullptr);
    RecoverRequest request() const;

public slots:
    void accept() override;

private:
    void fuseMapChanged();

    DeviceLibrary *m_library = nullptr;
    QLineEdit *m_fuseMap = nullptr;
    QLineEdit *m_folder = nullptr;
    QLineEdit *m_device = nullptr;
    QCheckBox *m_validate = nullptr;
    QString m_suggestedFolder;
};

// Shows the progress of a RecoverJob without blocking the window, then its
// report: the device, what was carried over and what was not, and the
// validation. For a refused map it offers the HDL export.
class RecoverReportDialog : public QDialog {
    Q_OBJECT

public:
    explicit RecoverReportDialog(RecoverJob *job, QWidget *parent = nullptr);
    RecoverJob *job() const { return m_job; }
    QString reportText() const;
    static QString reportHtml(const RecoverJob &job);

signals:
    // The user asked for another device (jedsim failed on a map without one).
    void retryRequested(const RecoverRequest &request);

private:
    void refresh();

    QPointer<RecoverJob> m_job;
    QLabel *m_status = nullptr;
    QProgressBar *m_bar = nullptr;
    QTextBrowser *m_report = nullptr;
    QPushButton *m_cancel = nullptr;
    QPushButton *m_verilog = nullptr;
    QPushButton *m_vhdl = nullptr;
    QPushButton *m_retry = nullptr;
    QPushButton *m_close = nullptr;
};
