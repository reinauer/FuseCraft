// SPDX-License-Identifier: BSD-2-Clause
// File > Export Fuse Map As. jedsim --formats tries every source writer on
// the map and says which can write its logic and why the others refuse;
// the dialog offers the ones that can and runs jedsim --equations for the
// one chosen. The output is jedsim's standard output, written to the file
// here, so that a refused export leaves an existing file as it was.

#include "export_fuse_map.h"

#include "../common/project_access.h"
#include "device_library.h"
#include "dialogs.h"
#include "tool_paths.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMessageBox>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QTextBrowser>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <initializer_list>

namespace {

const char kFormatKey[] = "exportFuseMap/format";
const char kOpenKey[] = "exportFuseMap/openInEditor";

QString escaped(const QString &text) { return text.toHtmlEscaped(); }

struct KnownFormat {
    const char *label;
    const char *title;
    const char *extension;
};

// The writers of jedsim --formats, in the order of its list. A writer it
// adds later is offered under its own label, saved as .txt.
const KnownFormat kKnown[] = {
    {"cupl", "CUPL (same device)", "pld"},
    {"cupl --profile=portable", "CUPL (virtual device)", "pld"},
    {"abel", "ABEL-HDL (same device)", "abl"},
    {"abel --profile=portable", "ABEL-HDL, generic netlist (experimental)", "abl"},
    {"palasm", "PALASM (same device)", "pds"},
    {"verilog", "Verilog (simulation model)", "v"},
    {"vhdl", "VHDL (simulation model)", "vhd"},
    {"verilog --profile=native", "Verilog for Xilinx ISE", "v"},
    {"vhdl --profile=native", "VHDL for Xilinx ISE", "vhd"},
    {"ahdl --profile=portable", "AHDL (experimental)", "tdf"},
    {"opal", "OPAL equations", "eqn"},
    {"galette", "GALasm (galette)", "pld"},
    {"plusasm --profile=portable", "PLUSASM for XACT FITEQN", "pld"},
    {"text", "Equations (text)", "txt"},
    {"json", "Equations (JSON)", "json"},
    {"graph-json", "Netlist graph (JSON)", "json"},
};

const KnownFormat *known(const QString &label) {
    for (const KnownFormat &format : kKnown)
        if (label == QLatin1String(format.label)) return &format;
    return nullptr;
}

int rank(const QString &label) {
    for (int i = 0; i < int(sizeof(kKnown) / sizeof(*kKnown)); ++i)
        if (label == QLatin1String(kKnown[i].label)) return i;
    return int(sizeof(kKnown) / sizeof(*kKnown));
}

// Stops jedsim. It starts no programs of its own.
void stopProcess(QProcess *process) {
    if (!process) return;
    process->disconnect();
    if (process->state() != QProcess::NotRunning) {
        process->kill();
        process->waitForFinished(3000);
    }
    process->deleteLater();
}

} // namespace

// ---------------------------------------------------------------------------
// FuseMapFormat
// ---------------------------------------------------------------------------

QStringList FuseMapFormat::arguments() const {
    QStringList words = label.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (words.isEmpty()) return {};
    words[0] = QStringLiteral("--format=") + words[0];
    return words;
}

QString FuseMapFormat::title() const {
    const KnownFormat *format = known(label);
    return format ? QString::fromLatin1(format->title) : label;
}

QString FuseMapFormat::extension() const {
    const KnownFormat *format = known(label);
    return format ? QString::fromLatin1(format->extension) : QStringLiteral("txt");
}

QString FuseMapFormat::fileName(const QString &stem) const {
    if (label.startsWith(QStringLiteral("plusasm"))) return QStringLiteral("RECOVER.PLD");
    return (stem.isEmpty() ? QStringLiteral("recovered") : stem) + QLatin1Char('.') + extension();
}

QList<FuseMapFormat> FuseMapFormat::parse(const QString &output) {
    QList<FuseMapFormat> formats;
    for (QString line : output.split(QLatin1Char('\n'))) {
        line.remove(QLatin1Char('\r'));
        const QStringList fields = line.split(QLatin1Char('\t'));
        if (fields.size() < 2 || fields[0].trimmed().isEmpty()) continue;
        FuseMapFormat format;
        format.label = fields[0].trimmed();
        format.supported = fields[1].trimmed() == QStringLiteral("yes");
        if (!format.supported && fields[1].trimmed() != QStringLiteral("no")) continue;
        format.reason = fields.mid(2).join(QLatin1Char(' ')).trimmed();
        formats.append(format);
    }
    std::stable_sort(formats.begin(), formats.end(), [](const FuseMapFormat &a, const FuseMapFormat &b) {
        return rank(a.label) < rank(b.label);
    });
    return formats;
}

// ---------------------------------------------------------------------------
// ExportFuseMapDialog
// ---------------------------------------------------------------------------

ExportFuseMapDialog::ExportFuseMapDialog(DeviceLibrary *library, const QString &fuseMap, QWidget *parent)
    : QDialog(parent), m_library(library) {
    setWindowTitle(QStringLiteral("Export Fuse Map As"));
    setObjectName(QStringLiteral("ExportFuseMapDialog"));
    setMinimumWidth(600);
    resize(640, 480);
    auto *layout = new QVBoxLayout(this);
    auto *intro = new QLabel(QStringLiteral(
        "Writes the logic of a JEDEC or POF fuse map as source: CUPL, ABEL-HDL, PALASM, "
        "Verilog, VHDL and the other formats jedsim reads it into. Only the formats that "
        "can describe this map are offered."), this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto *form = new QFormLayout;
    m_fuseMap = new QLineEdit(QDir::toNativeSeparators(fuseMap), this);
    m_fuseMap->setObjectName(QStringLiteral("ExportFuseMap"));
    auto *browseMap = new QPushButton(QStringLiteral("&Browse…"), this);
    auto *mapRow = new QHBoxLayout;
    mapRow->addWidget(m_fuseMap);
    mapRow->addWidget(browseMap);
    auto *mapLabel = new QLabel(QStringLiteral("Fuse &map:"), this);
    mapLabel->setBuddy(m_fuseMap);
    form->addRow(mapLabel, mapRow);

    m_device = new QLineEdit(this);
    m_device->setObjectName(QStringLiteral("ExportDevice"));
    m_device->setPlaceholderText(QStringLiteral("From the fuse map"));
    auto *browseDevice = new QPushButton(QStringLiteral("C&hoose…"), this);
    auto *deviceRow = new QHBoxLayout;
    deviceRow->addWidget(m_device);
    deviceRow->addWidget(browseDevice);
    auto *deviceLabel = new QLabel(QStringLiteral("&Device:"), this);
    deviceLabel->setBuddy(m_device);
    form->addRow(deviceLabel, deviceRow);
    auto *deviceHint = new QLabel(QStringLiteral(
        "Only for a map that does not name its device, such as a PAL map without a header."), this);
    deviceHint->setWordWrap(true);
    deviceHint->setProperty("secondary", true);
    form->addRow(QString(), deviceHint);

    m_format = new QComboBox(this);
    m_format->setObjectName(QStringLiteral("ExportFormat"));
    m_format->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    auto *formatLabel = new QLabel(QStringLiteral("F&ormat:"), this);
    formatLabel->setBuddy(m_format);
    form->addRow(formatLabel, m_format);

    m_output = new QLineEdit(this);
    m_output->setObjectName(QStringLiteral("ExportOutput"));
    auto *browseOutput = new QPushButton(QStringLiteral("Bro&wse…"), this);
    auto *outputRow = new QHBoxLayout;
    outputRow->addWidget(m_output);
    outputRow->addWidget(browseOutput);
    auto *outputLabel = new QLabel(QStringLiteral("&Save as:"), this);
    outputLabel->setBuddy(m_output);
    form->addRow(outputLabel, outputRow);
    layout->addLayout(form);

    QSettings settings;
    m_open = new QCheckBox(QStringLiteral("O&pen the file in the editor"), this);
    m_open->setObjectName(QStringLiteral("ExportOpen"));
    m_open->setChecked(settings.value(QLatin1String(kOpenKey), true).toBool());
    layout->addWidget(m_open);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("ExportStatus"));
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_status);
    m_bar = new QProgressBar(this);
    m_bar->setRange(0, 0);
    m_bar->setVisible(false);
    layout->addWidget(m_bar);
    m_report = new QTextBrowser(this);
    m_report->setObjectName(QStringLiteral("ExportReport"));
    m_report->setOpenLinks(false);
    layout->addWidget(m_report, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    m_export = buttons->addButton(QStringLiteral("&Export"), QDialogButtonBox::AcceptRole);
    m_export->setObjectName(QStringLiteral("ExportRun"));
    m_export->setDefault(true);
    layout->addWidget(buttons);
    connect(m_export, &QPushButton::clicked, this, &ExportFuseMapDialog::exportClicked);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    // Closing the window stops jedsim.
    connect(this, &QDialog::finished, this, &ExportFuseMapDialog::stopJedsim);

    m_relist = new QTimer(this);
    m_relist->setSingleShot(true);
    m_relist->setInterval(400);
    connect(m_relist, &QTimer::timeout, this, &ExportFuseMapDialog::listFormats);
    connect(m_fuseMap, &QLineEdit::textChanged, this, &ExportFuseMapDialog::scheduleListing);
    connect(m_device, &QLineEdit::textChanged, this, &ExportFuseMapDialog::scheduleListing);
    connect(m_format, &QComboBox::currentIndexChanged, this, &ExportFuseMapDialog::formatChanged);
    connect(m_open, &QCheckBox::toggled, this, [](bool on) { QSettings().setValue(QLatin1String(kOpenKey), on); });

    connect(browseMap, &QPushButton::clicked, this, [this] {
        const QString current = fuseMapPath();
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Open Fuse Map"),
            ProjectAccess::startFolder(current.isEmpty() ? QString() : QFileInfo(current).absolutePath()),
            QStringLiteral("Fuse Maps (*.jed *.JED *.jedec *.JEDEC *.pof *.POF);;All Files (*)"));
        if (!path.isEmpty()) m_fuseMap->setText(QDir::toNativeSeparators(path));
    });
    connect(browseDevice, &QPushButton::clicked, this, [this] {
        DeviceBrowserDialog dlg(m_library, m_device->text(), false, this);
        if (dlg.exec() == QDialog::Accepted && !dlg.selectedMnemonic().isEmpty())
            m_device->setText(dlg.selectedMnemonic());
    });
    connect(browseOutput, &QPushButton::clicked, this, [this] {
        const int index = m_format->currentIndex();
        const QString ext = index >= 0 ? m_formats.value(m_format->currentData().toInt()).extension() : QString();
        QString filter = QStringLiteral("All Files (*)");
        if (!ext.isEmpty())
            filter = QStringLiteral("%1 (*.%2);;").arg(m_format->currentText(), ext) + filter;
        const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export Fuse Map As"),
                                                          ProjectAccess::startPath(outputPath()), filter);
        if (path.isEmpty()) return;
        ProjectAccess::selectedSaveFile(path);
        ProjectAccess::rememberFolder(path);
        m_confirmed = QFileInfo(path).absoluteFilePath();
        m_output->setText(QDir::toNativeSeparators(path));
    });

    setBusy(false);
    if (!fuseMap.isEmpty()) listFormats();
    else m_status->setText(QStringLiteral("Choose a JEDEC or POF fuse map."));
}

ExportFuseMapDialog::~ExportFuseMapDialog() { stopJedsim(); }

QString ExportFuseMapDialog::fuseMapPath() const {
    const QString text = QDir::fromNativeSeparators(m_fuseMap->text().trimmed());
    return text.isEmpty() ? QString() : QFileInfo(text).absoluteFilePath();
}

QString ExportFuseMapDialog::outputPath() const {
    const QString text = QDir::fromNativeSeparators(m_output->text().trimmed());
    return text.isEmpty() ? QString() : QFileInfo(text).absoluteFilePath();
}

void ExportFuseMapDialog::setOutputPath(const QString &path) { m_output->setText(QDir::toNativeSeparators(path)); }

bool ExportFuseMapDialog::isBusy() const { return m_process || m_relist->isActive(); }

QStringList ExportFuseMapDialog::offeredFormats() const {
    QStringList labels;
    for (int i = 0; i < m_format->count(); ++i) labels.append(m_formats.value(m_format->itemData(i).toInt()).label);
    return labels;
}

bool ExportFuseMapDialog::selectFormat(const QString &label) {
    for (int i = 0; i < m_format->count(); ++i) {
        if (m_formats.value(m_format->itemData(i).toInt()).label == label) {
            m_format->setCurrentIndex(i);
            return true;
        }
    }
    return false;
}

QString ExportFuseMapDialog::statusText() const { return m_status->text(); }
QString ExportFuseMapDialog::reportText() const { return m_report->toPlainText(); }

void ExportFuseMapDialog::setBusy(bool busy, const QString &status) {
    m_bar->setVisible(busy);
    if (!status.isEmpty()) m_status->setText(status);
    const bool listedNow = m_listedFor == fuseMapPath() + QLatin1Char('\n') + m_device->text().trimmed();
    m_export->setEnabled(!busy && listedNow && m_format->currentIndex() >= 0);
}

void ExportFuseMapDialog::showReport(const QString &html) { m_report->setHtml(html); }

void ExportFuseMapDialog::stopJedsim() {
    if (m_process) stopProcess(m_process);
    m_process = nullptr;
}

void ExportFuseMapDialog::runJedsim(const QStringList &args,
                                    std::function<void(int, const QByteArray &, const QString &)> next) {
    stopJedsim();
    const QString jedsim = ToolPaths::findExecutable(QStringLiteral("jedsim"));
    if (jedsim.isEmpty()) {
        next(-1, QByteArray(), QStringLiteral("jedsim not found: it comes with FuseCraft; check the tool "
                                              "folder in Options > Environment & Tool Paths."));
        return;
    }
    // The device library goes in LIBCUPL, not -u: with -u jedsim takes the
    // PAL and GAL models from the library and cannot write GALasm.
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    const QString library = m_library && !m_library->libraryPath().isEmpty() ? m_library->libraryPath()
                                                                             : ToolPaths::activeDeviceLibrary();
    if (!library.isEmpty()) env.insert(QStringLiteral("LIBCUPL"), library);
    QString accessError;
    if (!ProjectAccess::prepareChild(env, &accessError)) {
        next(-1, QByteArray(), accessError);
        return;
    }
    auto *process = new QProcess(this);
    m_process = process;
    process->setProcessEnvironment(env);
    process->setWorkingDirectory(QFileInfo(fuseMapPath()).absolutePath());
    process->setProcessChannelMode(QProcess::SeparateChannels);
    connect(process, &QProcess::errorOccurred, this, [this, process, next](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || m_process != process) return;
        const QString message = QStringLiteral("cannot start jedsim: %1").arg(process->errorString());
        m_process = nullptr;
        stopProcess(process);
        next(-1, QByteArray(), message);
    });
    connect(process, &QProcess::finished, this,
            [this, process, next](int exitCode, QProcess::ExitStatus status) {
        if (m_process != process) return;
        const QByteArray out = process->readAllStandardOutput();
        const QString err = QString::fromUtf8(process->readAllStandardError());
        m_process = nullptr;
        process->disconnect();
        process->deleteLater();
        next(status == QProcess::NormalExit ? exitCode : -1, out, err);
    });
    process->start(jedsim, args);
}

void ExportFuseMapDialog::scheduleListing() {
    stopJedsim();
    m_formats.clear();
    m_listedFor.clear();
    {
        const QSignalBlocker block(m_format);
        m_format->clear();
    }
    m_relist->start();
    setBusy(true, QStringLiteral("Checking which formats the map exports to…"));
}

void ExportFuseMapDialog::listFormats() {
    m_relist->stop();
    const QString map = fuseMapPath();
    if (map.isEmpty() || !QFileInfo(map).isFile()) {
        setBusy(false, map.isEmpty() ? QStringLiteral("Choose a JEDEC or POF fuse map.")
                                     : QStringLiteral("The fuse map %1 does not exist.").arg(escaped(QDir::toNativeSeparators(map))));
        showReport(QString());
        return;
    }
    if (!ProjectAccess::ensureFile(map, this)) {
        setBusy(false, QStringLiteral("FuseCraft may not read %1.").arg(escaped(QDir::toNativeSeparators(map))));
        return;
    }
    const QString device = m_device->text().trimmed();
    QStringList args;
    if (!device.isEmpty()) args << QStringLiteral("-d") << device;
    args << QStringLiteral("--formats") << map;
    setBusy(true, QStringLiteral("Checking which formats the map exports to…"));
    showReport(QString());
    const QString key = map + QLatin1Char('\n') + device;
    runJedsim(args, [this, key](int code, const QByteArray &out, const QString &errors) {
        m_listedFor = key;
        listed(code, QString::fromUtf8(out), errors);
    });
}

void ExportFuseMapDialog::listed(int exitCode, const QString &output, const QString &errors) {
    m_formats = FuseMapFormat::parse(output);
    bool any = false;
    for (const FuseMapFormat &format : m_formats) any = any || format.supported;
    {
        const QSignalBlocker block(m_format);
        m_format->clear();
        for (int i = 0; i < m_formats.size(); ++i)
            if (m_formats[i].supported) m_format->addItem(m_formats[i].title(), i);
    }
    if (!any) {
        m_listedFor.clear();
        // The reason most writers give is why the map cannot be read.
        QMap<QString, int> reasons;
        for (const FuseMapFormat &format : m_formats) reasons[format.reason]++;
        QString reason = errors.trimmed();
        int best = 0;
        for (auto it = reasons.cbegin(); it != reasons.cend(); ++it)
            if (it.value() > best && !it.key().isEmpty()) { best = it.value(); reason = it.key(); }
        if (reason.isEmpty()) reason = QStringLiteral("jedsim failed with exit status %1.").arg(exitCode);
        QString html = QStringLiteral("<p>jedsim cannot export this map:</p><pre>%1</pre>").arg(escaped(reason));
        if (m_device->text().trimmed().isEmpty())
            html += QStringLiteral("<p>If the fuse map does not name its device (a PAL map without a header), "
                                   "choose the device.</p>");
        setBusy(false, QStringLiteral("No format can be written for this map."));
        showReport(html);
        emit formatsListed();
        return;
    }
    const QString preferred = QSettings().value(QLatin1String(kFormatKey)).toString();
    if (!selectFormat(preferred)) selectFormat(QStringLiteral("cupl"));
    if (m_format->currentIndex() < 0) m_format->setCurrentIndex(0);
    formatChanged();
    setBusy(false, QStringLiteral("%1 of %2 formats available for this map.")
                       .arg(m_format->count()).arg(m_formats.size()));
    showReport(unavailableHtml());
    emit formatsListed();
}

QString ExportFuseMapDialog::unavailableHtml() const {
    QString rows;
    for (const FuseMapFormat &format : m_formats)
        if (!format.supported)
            rows += QStringLiteral("<tr><td><b>%1</b></td><td>%2</td></tr>")
                        .arg(escaped(format.title()), escaped(format.reason));
    if (rows.isEmpty()) return QStringLiteral("<p>Every format jedsim writes can describe this map.</p>");
    return QStringLiteral("<p>Not available for this map:</p><table cellspacing=4>%1</table>").arg(rows);
}

QString ExportFuseMapDialog::suggestedOutput(const FuseMapFormat &format) const {
    const QString map = fuseMapPath();
    const QString current = outputPath();
    const QDir dir = QFileInfo(map).absoluteDir();
    const QString stem = QFileInfo(map).completeBaseName();
    QString candidate = dir.filePath(format.fileName(stem));
    // Keep the design the map was compiled from: board.pld stays.
    if (QFileInfo::exists(candidate) && candidate != current && !format.label.startsWith(QStringLiteral("plusasm"))) {
        candidate = dir.filePath(format.fileName(stem + QStringLiteral("-recovered")));
        for (int n = 2; n < 100 && QFileInfo::exists(candidate) && candidate != current; ++n)
            candidate = dir.filePath(format.fileName(QStringLiteral("%1-recovered-%2").arg(stem).arg(n)));
    }
    return QDir::cleanPath(candidate);
}

void ExportFuseMapDialog::formatChanged() {
    const int index = m_format->currentIndex();
    if (index < 0) return;
    const FuseMapFormat format = m_formats.value(m_format->currentData().toInt());
    const QString current = outputPath();
    // A path the user typed or chose stays; a proposed one follows the format.
    if (current.isEmpty() || current == m_suggested) {
        m_suggested = suggestedOutput(format);
        setOutputPath(m_suggested);
    }
    setBusy(isBusy());
}

void ExportFuseMapDialog::exportClicked() {
    if (isBusy() || m_format->currentIndex() < 0) return;
    const FuseMapFormat format = m_formats.value(m_format->currentData().toInt());
    const QString typed = QDir::fromNativeSeparators(m_output->text().trimmed());
    if (typed.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), QStringLiteral("Choose the file to write."));
        return;
    }
    // A typed name, or in the App Sandbox a file outside the folders the
    // app may write, is confirmed in the Save panel.
    QString filter = QStringLiteral("All Files (*)");
    if (!format.extension().isEmpty())
        filter = QStringLiteral("%1 (*.%2);;").arg(m_format->currentText(), format.extension()) + filter;
    const QString path = ProjectAccess::saveLocation(this, QStringLiteral("Export Fuse Map As"), typed,
                                                     m_confirmed,
                                                     fuseMapPath().isEmpty() ? QString() : QFileInfo(fuseMapPath()).absolutePath(),
                                                     filter);
    if (path.isEmpty()) return;
    if (QDir::cleanPath(path) != QDir::cleanPath(QFileInfo(typed).absoluteFilePath())) {
        m_confirmed = QFileInfo(path).absoluteFilePath();
        setOutputPath(path);
    }
    if (QFileInfo(path) == QFileInfo(fuseMapPath())) {
        QMessageBox::warning(this, windowTitle(), QStringLiteral("Choose another file: this is the fuse map."));
        return;
    }
    if (QFileInfo::exists(path) && path != m_confirmed &&
        QMessageBox::question(this, windowTitle(),
                              QStringLiteral("%1 exists. Replace it?").arg(QDir::toNativeSeparators(path)),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;
    QSettings().setValue(QLatin1String(kFormatKey), format.label);
    exportAs(format.label, path);
}

void ExportFuseMapDialog::exportAs(const QString &label, const QString &path) {
    m_written.clear();
    FuseMapFormat format;
    format.label = label;
    for (const FuseMapFormat &listedFormat : m_formats)
        if (listedFormat.label == label) format = listedFormat;
    if (m_outputCheck) {
        const QString problem = m_outputCheck(path);
        if (!problem.isEmpty()) {
            m_status->setText(QStringLiteral("Not exported."));
            showReport(QStringLiteral("<p>%1</p>").arg(escaped(problem)) + unavailableHtml());
            emit exportFinished(QString());
            return;
        }
    }
    const QString device = m_device->text().trimmed();
    QStringList args;
    if (!device.isEmpty()) args << QStringLiteral("-d") << device;
    args << QStringLiteral("--equations") << format.arguments() << fuseMapPath();
    for (QWidget *input : std::initializer_list<QWidget *>{m_fuseMap, m_device, m_format, m_output})
        input->setEnabled(false);
    setBusy(true, QStringLiteral("Exporting %1…").arg(escaped(format.title())));
    runJedsim(args, [this, label, path](int code, const QByteArray &out, const QString &errors) {
        exported(label, path, code, out, errors);
    });
}

void ExportFuseMapDialog::exported(const QString &label, const QString &path, int exitCode,
                                   const QByteArray &output, const QString &errors) {
    for (QWidget *input : std::initializer_list<QWidget *>{m_fuseMap, m_device, m_format, m_output})
        input->setEnabled(true);
    FuseMapFormat format;
    format.label = label;
    const QString title = format.title();
    const QString messages = errors.trimmed();
    if (exitCode != 0 || output.trimmed().isEmpty()) {
        const QString reason = messages.isEmpty()
            ? QStringLiteral("jedsim wrote nothing (exit status %1).").arg(exitCode) : messages;
        setBusy(false, QStringLiteral("Not exported: jedsim refused %1.").arg(escaped(title)));
        showReport(QStringLiteral("<p>jedsim cannot write this map as %1; %2 was not written:</p><pre>%3</pre>")
                       .arg(escaped(title), escaped(QDir::toNativeSeparators(path)), escaped(reason)) +
                   unavailableHtml());
        emit exportFinished(QString());
        return;
    }
    QString error;
    if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !ProjectAccess::writeFile(path, output, &error)) {
        setBusy(false, QStringLiteral("Not exported."));
        showReport(QStringLiteral("<pre>%1</pre>").arg(escaped(
            error.isEmpty() ? QStringLiteral("Cannot write %1.").arg(QDir::toNativeSeparators(path)) : error)));
        emit exportFinished(QString());
        return;
    }
    m_written = path;
    m_confirmed.clear();
    setBusy(false, QStringLiteral("Exported %1 to %2.").arg(escaped(title), escaped(QDir::toNativeSeparators(path))));
    QString html;
    if (!messages.isEmpty())
        html += QStringLiteral("<p>jedsim warnings:</p><pre>%1</pre>").arg(escaped(messages));
    if (label == QStringLiteral("verilog") || label == QStringLiteral("vhdl"))
        html += QStringLiteral("<p>The HDL models the device for simulation; termination, power, timing and "
                               "programming options are not in it.</p>");
    showReport(html + unavailableHtml());
    if (m_open->isChecked()) emit openRequested(path);
    emit exportFinished(path);
}
