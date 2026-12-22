// SPDX-License-Identifier: BSD-2-Clause
#include "about_dialog.h"

#include <QApplication>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

namespace {

const char *const linkStyle = "color: #8be2de";

QString applicationPath(const QString &relative) {
    return QDir::cleanPath(QDir(QApplication::applicationDirPath()).filePath(relative));
}

// The first of the paths that exists, or an empty string.
QString firstExisting(const QStringList &paths) {
    for (const QString &path : paths)
        if (!path.isEmpty() && QFileInfo::exists(path)) return QDir::cleanPath(path);
    return {};
}

// A notice LinCUPL ships for code or data compiled into its programs
// (CMakeLists.txt, tools/macos-package.py).
QString lincuplNotice(const QString &name) {
    const QString data = AboutDialog::dataDirectory();
    return firstExisting({data.isEmpty() ? QString() : QDir(data).filePath(QStringLiteral("licenses/") + name),
                          applicationPath(QStringLiteral("../Resources/") + name),
                          applicationPath(QStringLiteral("../licenses/") + name)});
}

// source-manifest.json of a bundled tool's sources (tools/*_source.py).
QJsonObject sourceManifest(const QString &sources) {
    QFile file(QDir(sources).filePath(QStringLiteral("source-manifest.json")));
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

// Qt's LGPL text: Contents/Resources/licenses/Qt of the Mac app, or
// licenses/Qt of the Windows package (cmake/qt-notices.py keeps the layout
// of the Qt sources there, so the qtbase copy is looked up).
QString qtLicense() {
    const QString mac = applicationPath(QStringLiteral("../Resources/licenses/Qt/LICENSES/LGPL-3.0-only.txt"));
    if (QFileInfo::exists(mac)) return mac;
    const QString notices = applicationPath(QStringLiteral("../licenses/Qt"));
    if (!QFileInfo(notices).isDir()) return {};
    QString any;
    QDirIterator it(notices, {QStringLiteral("LGPL-3.0-only.txt")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = QDir::cleanPath(it.next());
        if (path.contains(QStringLiteral("/qtbase/"))) return path;
        if (any.isEmpty()) any = path;
    }
    return any;
}

QString linkUrl(const QString &file, const QString &fallback) {
    return file.isEmpty() ? fallback : QUrl::fromLocalFile(file).toString();
}

QString thirdPartyHtml(const QList<AboutDialog::Component> &components) {
    QString html = QStringLiteral("<table cellspacing=\"0\" cellpadding=\"1\">");
    for (const auto &component : components) {
        QString links = QStringLiteral("<a style=\"%1\" href=\"%2\">%3</a>")
            .arg(QLatin1String(linkStyle),
                 linkUrl(component.licenseFile, component.licenseFallback).toHtmlEscaped(),
                 AboutDialog::tr("License"));
        if (!component.sourceFile.isEmpty())
            links += QStringLiteral(" · <a style=\"%1\" href=\"%2\">%3</a>")
                .arg(QLatin1String(linkStyle),
                     QUrl::fromLocalFile(component.sourceFile).toString().toHtmlEscaped(),
                     AboutDialog::tr("Source"));
        const QString title = component.version.isEmpty()
            ? component.name : component.name + QLatin1Char(' ') + component.version;
        html += QStringLiteral("<tr><td>%1&nbsp;&nbsp;&nbsp;</td><td>%2&nbsp;&nbsp;&nbsp;</td>"
                               "<td>%3</td></tr>")
            .arg(title.toHtmlEscaped(), component.license.toHtmlEscaped(), links);
    }
    return html + QStringLiteral("</table>");
}

// Text files open in their viewer; for a source archive the folder that
// holds it opens instead of an unpacking tool.
void openLink(const QString &link) {
    QUrl url(link);
    if (url.isLocalFile()) {
        const QString path = url.toLocalFile();
        if (path.endsWith(QStringLiteral(".tar.gz")) || path.endsWith(QStringLiteral(".zip")))
            url = QUrl::fromLocalFile(QFileInfo(path).absolutePath());
    }
    QDesktopServices::openUrl(url);
}

} // namespace

QString AboutDialog::dataDirectory() {
    for (const QString &relative : {QStringLiteral("../Resources/share/lincupl"),
                                    QStringLiteral("../share/lincupl")}) {
        const QString path = applicationPath(relative);
        if (QFileInfo(path).isDir()) return path;
    }
    return {};
}

QList<AboutDialog::Component> AboutDialog::thirdPartyComponents() {
    QList<Component> components;
    const QString data = AboutDialog::dataDirectory();
    const QDir share(data);

    components.append({QStringLiteral("Qt"), QString::fromLatin1(qVersion()),
                       QStringLiteral("LGPL-3.0-only"), qtLicense(),
                       QStringLiteral("https://www.qt.io/development/open-source-lgpl-obligations"),
                       firstExisting({applicationPath(QStringLiteral("../Resources/licenses/Qt/SOURCE.md"))})});
    // In-app updates of the direct-download Mac app only.
    const QString sparkle = applicationPath(QStringLiteral("../Frameworks/Sparkle.framework"));
    if (QFileInfo(sparkle).isDir()) {
        const QSettings info(QDir(sparkle).filePath(QStringLiteral("Resources/Info.plist")),
                             QSettings::NativeFormat);
        components.append({QStringLiteral("Sparkle"),
                           info.value(QStringLiteral("CFBundleShortVersionString")).toString(),
                           QStringLiteral("MIT"),
                           firstExisting({applicationPath(QStringLiteral("../Resources/licenses/Sparkle/LICENSE.txt"))}),
                           QStringLiteral("https://github.com/sparkle-project/Sparkle"), {}});
    }

    // Code and data compiled into LinCUPL's own programs.
    components.append({QStringLiteral("Berkeley Espresso"), QStringLiteral("2.5.1"),
                       QStringLiteral("BSD-style (UC Berkeley)"), lincuplNotice(QStringLiteral("espresso-COPYRIGHT.txt")),
                       QStringLiteral("https://github.com/chipsalliance/espresso"), {}});
#ifdef Q_OS_WIN
    const QString machfitr = applicationPath(QStringLiteral("machfitr.exe"));
#else
    const QString machfitr = applicationPath(QStringLiteral("machfitr"));
#endif
    const QString openMachXl = lincuplNotice(QStringLiteral("openmachxl-LICENSE.txt"));
    if (QFileInfo::exists(machfitr) || !openMachXl.isEmpty())
        components.append({QStringLiteral("OpenMACHXL"), {}, QStringLiteral("BSD-2-Clause"), openMachXl,
                           QStringLiteral("https://github.com/reinauer/OpenMachXL"), {}});
    components.append({QStringLiteral("Project Combine"), {}, QStringLiteral("0BSD"),
                       lincuplNotice(QStringLiteral("prjcombine-LICENSE.txt")),
                       QStringLiteral("https://codeberg.org/prjunnamed/prjcombine"), {}});
    components.append({QStringLiteral("RE4k"), {}, QStringLiteral("MIT"),
                       lincuplNotice(QStringLiteral("re4k-LICENSE.txt")),
                       QStringLiteral("https://github.com/bcrist/re4k"), {}});

    // The bundled HDL tools: separate programs, each with its sources.
    if (!data.isEmpty() && QFileInfo(share.filePath(QStringLiteral("yosys"))).isDir()) {
        const QDir sources(share.filePath(QStringLiteral("yosys/sources")));
        const QJsonObject manifest = sourceManifest(sources.path());
        const QString license = firstExisting({sources.filePath(QStringLiteral("LICENSES.txt"))});
        const QString archive = manifest.value(QStringLiteral("source")).toString();
        const QString source = archive.isEmpty() ? QString() : firstExisting({sources.filePath(archive)});
        components.append({QStringLiteral("Yosys"), manifest.value(QStringLiteral("release")).toString(),
                           QStringLiteral("ISC"), license, QStringLiteral("https://github.com/YosysHQ/yosys"),
                           source});
        // LICENSES.txt of the Yosys sources holds ABC's notice too.
        components.append({QStringLiteral("ABC (in Yosys)"), {}, QStringLiteral("BSD-style (UC Berkeley)"),
                           license, QStringLiteral("https://github.com/berkeley-abc/abc"), source});
    }
    const QString icarus = firstExisting({applicationPath(QStringLiteral("../Resources/iverilog")),
                                          data.isEmpty() ? QString() : share.filePath(QStringLiteral("iverilog"))});
    if (!icarus.isEmpty()) {
        // The Mac app keeps the sources in Resources/licenses/Icarus.
        const QDir sources(firstExisting({applicationPath(QStringLiteral("../Resources/licenses/Icarus")),
                                          QDir(icarus).filePath(QStringLiteral("share/lincupl/icarus-sources"))}));
        const QJsonObject manifest = sourceManifest(sources.path());
        const QString archive = manifest.value(QStringLiteral("sources")).toString();
        components.append({QStringLiteral("Icarus Verilog"), manifest.value(QStringLiteral("version")).toString(),
                           QStringLiteral("GPL-2.0-or-later"),
                           firstExisting({sources.filePath(QStringLiteral("licenses/COPYING"))}),
                           QStringLiteral("https://github.com/steveicarus/iverilog"),
                           archive.isEmpty() ? QString() : firstExisting({sources.filePath(archive)})});
        // The MinGW-w64 and GCC runtime of the Windows build.
        const QString runtime = firstExisting({sources.filePath(QStringLiteral("licenses/compiler-runtime"))});
        if (!runtime.isEmpty())
            components.append({QStringLiteral("MinGW-w64 runtime (in Icarus Verilog)"), {},
                               QStringLiteral("ZPL-2.1, GCC-exception-3.1"), runtime,
                               QStringLiteral("https://www.mingw-w64.org/"), {}});
    }
    if (!data.isEmpty() && QFileInfo(share.filePath(QStringLiteral("ghdl"))).isDir()) {
        const QDir sources(share.filePath(QStringLiteral("ghdl/sources")));
        const QJsonObject manifest = sourceManifest(sources.path());
        const QString version = manifest.value(QStringLiteral("version")).toString();
        // The complete corresponding source: upstream, patches and build recipe.
        const QString source = firstExisting({
            sources.filePath(QStringLiteral("ghdl-%1-sources.tar.gz").arg(version)),
            sources.filePath(manifest.value(QStringLiteral("source")).toString())});
        components.append({QStringLiteral("GHDL"), version, QStringLiteral("GPL-2.0-or-later"),
                           firstExisting({sources.filePath(QStringLiteral("LICENSES.txt"))}),
                           QStringLiteral("https://github.com/ghdl/ghdl"), source});
        components.append({QStringLiteral("GNAT runtime (in GHDL)"), {},
                           QStringLiteral("GPL-3.0-or-later WITH GCC-exception-3.1"),
                           firstExisting({sources.filePath(QStringLiteral("COPYING.RUNTIME"))}),
                           QStringLiteral("https://gcc.gnu.org/onlinedocs/libstdc++/manual/license.html"), {}});
    }
    return components;
}

AboutDialog::AboutDialog(const QString &name, const QString &icon,
                         const QString &description, const QString &features,
                         const QString &details, QWidget *parent)
    : QDialog(parent), background_(QStringLiteral(":/about/background@2x.png")) {
    setWindowTitle(tr("About %1").arg(name));
    setObjectName(QStringLiteral("aboutDialog"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setFixedWidth(600);
    setStyleSheet(QStringLiteral(
        "QDialog#aboutDialog { color: #eff7ff; }"
        "QLabel { color: #e1edf5; background: transparent; }"
        "QLabel#appName { color: #f1f7ff; font-size: 32px; font-weight: 600; }"
        "QLabel#appVersion, QLabel#license { color: #9cb8cd; font-size: 12px; }"
        "QLabel#description { color: #eff7ff; font-size: 21px; }"
        "QLabel#features { color: #b0c7d8; font-size: 14px; }"
        "QLabel#details, QLabel#thirdParty { color: #b0c7d8; font-size: 12px; }"
        "QToolButton { color: #8be2de; border: none; padding: 5px 0; }"
        "QToolButton:hover { color: #e5ffff; }"
        "QToolButton:focus { outline: 1px solid #7bced6; }"
        "QPushButton { color: #edfaff; background: #214654;"
        " border: 1px solid #568494; border-radius: 6px;"
        " padding: 7px 22px; }"
        "QPushButton:hover { background: #2b5866; }"
        "QPushButton:pressed { background: #163541; }"
        "QPushButton:focus { border: 2px solid #8be2de; padding: 6px 21px; }"));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(36, 32, 36, 24);
    layout->setSpacing(12);

    auto *heading = new QHBoxLayout;
    heading->setSpacing(18);
    auto *image = new QLabel(this);
    QPixmap appIcon(QStringLiteral(":/icons/%1-256.png").arg(icon));
    appIcon = appIcon.scaled(144, 144, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    appIcon.setDevicePixelRatio(2);
    image->setPixmap(appIcon);
    image->setFixedSize(72, 72);
    heading->addWidget(image);
    auto *identity = new QVBoxLayout;
    identity->setSpacing(2);
    auto *title = new QLabel(name, this);
    title->setObjectName(QStringLiteral("appName"));
    identity->addWidget(title);
    auto *version = new QLabel(tr("Version %1").arg(QApplication::applicationVersion()), this);
    version->setObjectName(QStringLiteral("appVersion"));
    version->setTextInteractionFlags(Qt::TextSelectableByMouse);
    identity->addWidget(version);
    heading->addLayout(identity);
    heading->addStretch();
    layout->addLayout(heading);
    layout->addSpacing(20);

    auto addText = [this, layout](const QString &text, const QString &objectName) {
        auto *label = new QLabel(text, this);
        label->setObjectName(objectName);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(label);
    };
    addText(description, QStringLiteral("description"));
    addText(features, QStringLiteral("features"));
    layout->addSpacing(20);

    if (!details.isEmpty())
        addDisclosure(layout, tr("Library details"), details, QStringLiteral("details"));
    const QList<Component> components = thirdPartyComponents();
    auto *thirdParty = addDisclosure(layout, tr("Third-party software"), thirdPartyHtml(components),
                                     QStringLiteral("thirdParty"));
    thirdParty->setTextInteractionFlags(Qt::TextBrowserInteraction);
    connect(thirdParty, &QLabel::linkActivated, this, &openLink);

    auto *footer = new QHBoxLayout;
    const Component &qt = components.first();
    QString licenseText = tr("LinCUPL: BSD-2-Clause<br/>"
        "Uses <a style=\"color: #8be2de\" href=\"%1\">Qt %2 (LGPLv3)</a>")
        .arg(linkUrl(qt.licenseFile, qt.licenseFallback).toHtmlEscaped(), qt.version.toHtmlEscaped());
    if (!qt.sourceFile.isEmpty())
        licenseText += tr(" · <a style=\"color: #8be2de\" href=\"%1\">Source</a>")
            .arg(QUrl::fromLocalFile(qt.sourceFile).toString().toHtmlEscaped());
    auto *license = new QLabel(licenseText, this);
    license->setObjectName(QStringLiteral("license"));
    license->setOpenExternalLinks(true);
    footer->addWidget(license);
    footer->addStretch();
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    buttons->button(QDialogButtonBox::Close)->setDefault(true);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    footer->addWidget(buttons);
    layout->addLayout(footer);
}

// A collapsed rich-text section under a triangle button; opening it grows
// the dialog, and any number of sections may be open at once.
QLabel *AboutDialog::addDisclosure(QVBoxLayout *layout, const QString &title,
                                   const QString &text, const QString &objectName) {
    auto *disclosure = new QToolButton(this);
    disclosure->setObjectName(objectName + QStringLiteral("Disclosure"));
    disclosure->setText(title);
    disclosure->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    disclosure->setArrowType(Qt::RightArrow);
    disclosure->setCheckable(true);
    layout->addWidget(disclosure, 0, Qt::AlignLeft);
    auto *information = new QLabel(text, this);
    information->setObjectName(objectName);
    information->setWordWrap(true);
    information->setTextFormat(Qt::RichText);
    information->setTextInteractionFlags(Qt::TextSelectableByMouse);
    information->setFixedWidth(width() - 72);
    information->setMinimumHeight(information->heightForWidth(information->width()));
    information->hide();
    layout->addWidget(information);
    connect(disclosure, &QToolButton::toggled, this,
            [this, disclosure, information](bool expanded) {
        disclosure->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
        information->setVisible(expanded);
        this->layout()->activate();
        // Not adjustSize(): it keeps a window within 2/3 of the screen, too
        // little for both sections on a small display.
        resize(width(), sizeHint().height());
    });
    return information;
}

void AboutDialog::paintEvent(QPaintEvent *event) {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.fillRect(rect(), QColor(QStringLiteral("#0d1b2c")));
    if (!background_.isNull()) {
        // Keep the trace geometry intact when library details expand the window.
        const auto size = background_.size().scaled(this->size(), Qt::KeepAspectRatioByExpanding);
        const QRect target((width() - size.width()) / 2, 0, size.width(), size.height());
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawPixmap(target, background_);
    }
}
