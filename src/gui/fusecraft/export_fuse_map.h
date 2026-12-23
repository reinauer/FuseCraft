// SPDX-License-Identifier: BSD-2-Clause
#pragma once

// File > Export Fuse Map As: jedsim --formats lists the source formats a
// JEDEC or POF fuse map exports to; jedsim --equations --format=NAME then
// writes the chosen one. Both run in the background.

#include <QDialog>
#include <QList>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <functional>

class DeviceLibrary;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProcess;
class QProgressBar;
class QPushButton;
class QTextBrowser;
class QTimer;

// One line of jedsim --formats: "verilog\tyes" or "palasm\tno\tREASON".
struct FuseMapFormat {
    QString label;      // as jedsim prints it, e.g. "abel --profile=portable"
    bool supported = false;
    QString reason;     // why jedsim refuses it

    // The arguments that select it: --format=NAME and --profile=P.
    QStringList arguments() const;
    // The name in the list, e.g. "ABEL-HDL, generic netlist (experimental)".
    QString title() const;
    // The file name extension without the dot, e.g. "abl".
    QString extension() const;
    // The file name for a map named stem: stem.ext, or RECOVER.PLD for
    // PLUSASM, which XACT reads under that name.
    QString fileName(const QString &stem) const;

    static QList<FuseMapFormat> parse(const QString &output);
};

class ExportFuseMapDialog : public QDialog {
    Q_OBJECT

public:
    ExportFuseMapDialog(DeviceLibrary *library, const QString &fuseMap, QWidget *parent = nullptr);
    ~ExportFuseMapDialog() override;

    // Asked before the output is written: why it cannot be (an editor holds
    // unsaved changes to it), or an empty string.
    void setOutputCheck(std::function<QString(const QString &)> check) { m_outputCheck = std::move(check); }

    bool isBusy() const;
    // Every format of the last listing, supported or not.
    const QList<FuseMapFormat> &formats() const { return m_formats; }
    // The labels the format list offers.
    QStringList offeredFormats() const;
    bool selectFormat(const QString &label);
    QString outputPath() const;
    void setOutputPath(const QString &path);
    // Writes the map in format label (offered or not) to path.
    void exportAs(const QString &label, const QString &path);
    // The outcome of the last export: the file written, or empty.
    QString writtenFile() const { return m_written; }
    QString statusText() const;
    QString reportText() const;

signals:
    void formatsListed();
    // An export ended: path is the file written, or empty.
    void exportFinished(const QString &path);
    void openRequested(const QString &path);

private:
    void scheduleListing();
    void listFormats();
    void listed(int exitCode, const QString &output, const QString &errors);
    void formatChanged();
    void exportClicked();
    void exported(const QString &label, const QString &path, int exitCode, const QByteArray &output,
                  const QString &errors);
    void runJedsim(const QStringList &args, std::function<void(int, const QByteArray &, const QString &)> next);
    void stopJedsim();
    void setBusy(bool busy, const QString &status = QString());
    void showReport(const QString &html);
    QString unavailableHtml() const;
    QString suggestedOutput(const FuseMapFormat &format) const;
    QString fuseMapPath() const;

    DeviceLibrary *m_library = nullptr;
    QLineEdit *m_fuseMap = nullptr;
    QLineEdit *m_device = nullptr;
    QComboBox *m_format = nullptr;
    QLineEdit *m_output = nullptr;
    QCheckBox *m_open = nullptr;
    QLabel *m_status = nullptr;
    QProgressBar *m_bar = nullptr;
    QTextBrowser *m_report = nullptr;
    QPushButton *m_export = nullptr;
    QTimer *m_relist = nullptr;
    QPointer<QProcess> m_process;
    QList<FuseMapFormat> m_formats;
    QString m_listedFor;       // the map and device of m_formats
    QString m_suggested;       // the output path the dialog proposed
    QString m_confirmed;       // the output path the save dialog confirmed
    QString m_written;
    std::function<QString(const QString &)> m_outputCheck;
};
