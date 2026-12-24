#include "command_line_tools.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QUrl>
#include <QWidget>

#include <functional>
#include <memory>
#include <utility>

#ifdef Q_OS_UNIX
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace CommandLineTools {
namespace {

const char *const kMarker = "__FUSECRAFT_PATH__";
const char *const kNeverAsk = "commandLineTools/neverAsk";
const char *const kShownFolder = "~/.local/bin";
const char *const kSkippedPackage = "commandLineTools/skippedPackageVersion";

// stat() only: the App Sandbox allows it outside the container, while
// opening, listing or running is denied there.
bool pathExists(const QString &path) {
#ifdef Q_OS_UNIX
    struct stat info;
    return ::stat(QFile::encodeName(path).constData(), &info) == 0;
#else
    return QFileInfo::exists(path);
#endif
}

QString homeFolder() { return QDir::homePath(); }

// The user's login shell: $SHELL, else the account's shell, else zsh.
QString loginShell() {
    QString shell = qEnvironmentVariable("SHELL");
#ifdef Q_OS_UNIX
    if (shell.isEmpty() || !QFileInfo(shell).isExecutable()) {
        const struct passwd *account = getpwuid(getuid());
        shell = account && account->pw_shell ? QString::fromLocal8Bit(account->pw_shell) : QString();
    }
#endif
    if (shell.isEmpty() || !QFileInfo(shell).isExecutable()) shell = QStringLiteral("/bin/zsh");
    return shell;
}

// An app started from the Finder does not see the PATH of Terminal, so
// ask an interactive login shell for it, as a new Terminal window would
// have it.  Calls done(false, {}) when the shell fails or takes too long.
void queryShellPath(QObject *context, std::function<void(bool, QStringList)> done) {
    auto *process = new QProcess(context);
    auto finished = std::make_shared<bool>(false);
    auto finish = [process, finished = std::move(finished), done = std::move(done)](
                      bool ok, const QStringList &path) {
        if (*finished) return;
        *finished = true;
        process->deleteLater();
        done(ok, path);
    };
    process->setProgram(loginShell());
    process->setArguments({QStringLiteral("-i"), QStringLiteral("-l"), QStringLiteral("-c"),
                           QStringLiteral("echo %1; /usr/bin/printenv PATH").arg(QLatin1String(kMarker))});
    process->setStandardInputFile(QProcess::nullDevice());
    process->setWorkingDirectory(homeFolder());
    QObject::connect(process, &QProcess::finished, process, [process, finish](int, QProcess::ExitStatus status) {
        const QStringList path = parseShellPath(QString::fromLocal8Bit(process->readAllStandardOutput()));
        finish(status == QProcess::NormalExit && !path.isEmpty(), path);
    });
    QObject::connect(process, &QProcess::errorOccurred, process, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finish(false, {});
    });
    QTimer::singleShot(10000, process, [process, finish = std::move(finish)]() {
        process->kill();
        finish(false, {});
    });
    process->start();
}

QMessageBox *newBox(QWidget *parent, const QString &text, const QString &details) {
    auto *box = new QMessageBox(parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setIcon(QMessageBox::Information);
    box->setWindowTitle(QStringLiteral("Command-Line Tools"));
    box->setText(text);
    box->setInformativeText(details);
    box->setTextInteractionFlags(Qt::TextSelectableByMouse);
    box->setWindowModality(Qt::WindowModal);
    return box;
}

QString pathAdvice() {
    return QStringLiteral(
        "To use them in Terminal, add this line to your shell configuration (~/.zshrc for zsh) "
        "and open a new Terminal window:\n\nexport PATH=\"$HOME/.local/bin:$PATH\"");
}

// The installed commands are not on PATH: say how to add the folder.
void showPathAdvice(QWidget *parent, bool offerNeverAsk) {
    QMessageBox *box = newBox(parent,
        QStringLiteral("The FuseCraft command-line tools are installed in %1, but your shell does not search that folder.")
            .arg(QLatin1String(kShownFolder)),
        pathAdvice());
    box->addButton(QMessageBox::Ok);
    QPushButton *never = offerNeverAsk ? box->addButton(QStringLiteral("Don't Show Again"), QMessageBox::RejectRole)
                                       : nullptr;
    QObject::connect(box, &QMessageBox::finished, box, [box, never]() {
        if (never && box->clickedButton() == never) QSettings().setValue(QLatin1String(kNeverAsk), true);
    });
    box->open();
}

void offerInstall(QWidget *parent) {
    QMessageBox *box = newBox(parent, QStringLiteral("Install the FuseCraft command-line tools?"),
        QStringLiteral("This links cupl, csim, the fitters and the JEDEC tools into %1 so that you can use them "
                       "in Terminal. Nothing else on your Mac changes. You can also install them later with "
                       "Install Command-Line Tools... in the FuseCraft menu.").arg(QLatin1String(kShownFolder)));
    QPushButton *installButton = box->addButton(QStringLiteral("Install"), QMessageBox::AcceptRole);
    QPushButton *notNow = box->addButton(QStringLiteral("Not Now"), QMessageBox::RejectRole);
    QPushButton *never = box->addButton(QStringLiteral("Don't Ask Again"), QMessageBox::DestructiveRole);
    box->setDefaultButton(installButton);
    box->setEscapeButton(notNow);
    QObject::connect(box, &QMessageBox::finished, box,
                     [box, installButton, never, owner = QPointer<QWidget>(parent)]() {
        if (box->clickedButton() == never) {
            QSettings().setValue(QLatin1String(kNeverAsk), true);
        } else if (box->clickedButton() == installButton && owner) {
            QTimer::singleShot(0, owner, [owner]() { install(owner); });
        }
    });
    box->open();
}

QString appVersion() { return QCoreApplication::applicationVersion(); }

// Startup offer and menu report of the sandboxed edition.  At startup a
// matching package says nothing, and each kind of offer can be declined:
// a missing package for good, another version until the app changes.
void showPackageBox(QWidget *parent, PackageState state, bool atStartup) {
    const QString version = appVersion();
    QString text, details;
    switch (state) {
    case PackageState::Current:
        text = QStringLiteral("The FuseCraft command-line tools %1 are installed.").arg(version);
        details = QStringLiteral("cupl, csim, the fitters and the JEDEC tools in %1/bin match this app.")
                      .arg(packageRoot());
        break;
    case PackageState::OtherVersion:
        text = QStringLiteral("The installed FuseCraft command-line tools are not version %1.").arg(version);
        details = QStringLiteral("Install the FuseCraft Command-Line Tools package of version %1 to bring the "
                                 "commands in Terminal in line with this app.").arg(version);
        break;
    case PackageState::NotInstalled:
        text = QStringLiteral("The FuseCraft command-line tools are not installed.");
        details = QStringLiteral("To use cupl, csim, the fitters and the JEDEC tools in Terminal, install the "
                                 "FuseCraft Command-Line Tools package from the FuseCraft release page. It puts "
                                 "the commands in %1.").arg(packageRoot());
        break;
    }
    QMessageBox *box = newBox(parent, text, details);
    if (state == PackageState::Current) {
        box->addButton(QMessageBox::Ok);
        box->open();
        return;
    }
    QPushButton *download = box->addButton(QStringLiteral("Open Download Page"), QMessageBox::AcceptRole);
    QPushButton *notNow = box->addButton(atStartup ? QStringLiteral("Not Now") : QStringLiteral("Close"),
                                         QMessageBox::RejectRole);
    QPushButton *never = atStartup ? box->addButton(QStringLiteral("Don't Ask Again"), QMessageBox::DestructiveRole)
                                   : nullptr;
    box->setDefaultButton(download);
    box->setEscapeButton(notNow);
    QObject::connect(box, &QMessageBox::finished, box, [box, download, never, state, version]() {
        if (box->clickedButton() == download) {
            QDesktopServices::openUrl(QUrl(packageDownloadUrl(version)));
        } else if (never && box->clickedButton() == never) {
            if (state == PackageState::NotInstalled)
                QSettings().setValue(QLatin1String(kNeverAsk), true);
            else
                QSettings().setValue(QLatin1String(kSkippedPackage), version);
        }
    });
    box->open();
}

} // namespace

bool checksPackage() {
#if defined(Q_OS_MACOS) && defined(FUSECRAFT_APP_STORE)
    return true;
#else
    return false;
#endif
}

QString packageRoot() { return QStringLiteral("/usr/local/fusecraft"); }

QString legacyPackageRoot() { return QStringLiteral("/usr/local/lincupl"); }

PackageState packageState(const QString &root, const QString &version) {
    if (!pathExists(QDir(root).filePath(QStringLiteral("bin/cupl")))) return PackageState::NotInstalled;
    if (!version.isEmpty() && pathExists(QDir(root).filePath(QStringLiteral("version/") + version)))
        return PackageState::Current;
    return PackageState::OtherVersion;
}

PackageState packageState(const QString &root, const QString &legacyRoot, const QString &version) {
    const PackageState state = packageState(root, version);
    if (state == PackageState::NotInstalled && pathExists(QDir(legacyRoot).filePath(QStringLiteral("bin/cupl"))))
        return PackageState::OtherVersion;
    return state;
}

QString packageDownloadUrl(const QString &version) {
    return QStringLiteral("https://github.com/reinauer/FuseCraft/releases/tag/v%1").arg(version);
}

void showPackageStatus(QWidget *parent) {
    showPackageBox(parent, packageState(packageRoot(), legacyPackageRoot(), appVersion()), false);
}

QString installerPath() {
#if defined(Q_OS_MACOS) && !defined(FUSECRAFT_APP_STORE)
    const QString path = QDir::cleanPath(QDir(QCoreApplication::applicationDirPath())
                                             .filePath(QStringLiteral("../Resources/install-command-line-tools.sh")));
    const QFileInfo info(path);
    if (info.isFile() && info.isExecutable()) return path;
#endif
    return QString();
}

QString defaultFolder(const QString &home) {
    return QDir(home).filePath(QStringLiteral(".local/bin"));
}

State stateFor(const QStringList &shellPath, const QString &home) {
    for (const QString &dir : shellPath) {
        if (!QDir::isAbsolutePath(dir)) continue;
        const QFileInfo cupl(QDir(dir).filePath(QStringLiteral("cupl")));
        if (cupl.isFile() && cupl.isExecutable()) return State::Available;
    }
    const QFileInfo linked(QDir(defaultFolder(home)).filePath(QStringLiteral("cupl")));
    if (linked.isFile() && linked.isExecutable()) return State::NotOnPath;
    return State::NotInstalled;
}

QStringList parseShellPath(const QString &output) {
    const QStringList lines = output.split(QLatin1Char('\n'));
    const int marker = lines.lastIndexOf(QLatin1String(kMarker));
    if (marker < 0 || marker + 1 >= lines.size()) return {};
    QStringList path;
    for (const QString &dir : lines.at(marker + 1).trimmed().split(QLatin1Char(':'), Qt::SkipEmptyParts))
        path << dir;
    return path;
}

void offerAtStartup(QWidget *parent) {
    if (checksPackage()) {
        const PackageState state = packageState(packageRoot(), legacyPackageRoot(), appVersion());
        const QSettings settings;
        if (state == PackageState::Current
            || (state == PackageState::NotInstalled && settings.value(QLatin1String(kNeverAsk), false).toBool())
            || (state == PackageState::OtherVersion
                && settings.value(QLatin1String(kSkippedPackage)).toString() == appVersion()))
            return;
        showPackageBox(parent, state, true);
        return;
    }
    if (installerPath().isEmpty() || QSettings().value(QLatin1String(kNeverAsk), false).toBool()) return;
    queryShellPath(parent, [owner = QPointer<QWidget>(parent)](bool ok, const QStringList &path) {
        // Without the shell's PATH there is no telling; do not ask.
        if (!ok || !owner) return;
        switch (stateFor(path, homeFolder())) {
        case State::Available: break;
        case State::NotOnPath: showPathAdvice(owner, true); break;
        case State::NotInstalled: offerInstall(owner); break;
        }
    });
}

void install(QWidget *parent) {
    const QString installer = installerPath();
    if (installer.isEmpty()) return;
    QProcess process;
    process.setStandardInputFile(QProcess::nullDevice());
    process.start(installer, {defaultFolder(homeFolder())});
    const bool ran = process.waitForFinished(30000);
    if (!ran || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        QString reason = QString::fromLocal8Bit(process.readAllStandardError()).trimmed();
        if (reason.isEmpty()) reason = process.errorString();
        QMessageBox *box = newBox(parent, QStringLiteral("The command-line tools could not be installed."), reason);
        box->setIcon(QMessageBox::Warning);
        box->open();
        return;
    }
    queryShellPath(parent, [owner = QPointer<QWidget>(parent)](bool ok, const QStringList &path) {
        if (!owner) return;
        if (ok && stateFor(path, homeFolder()) == State::NotOnPath) {
            showPathAdvice(owner, false);
            return;
        }
        // On PATH, or the shell could not tell: then add the advice as a hint.
        QString details = QStringLiteral("Open a new Terminal window to use them. They run the programs inside "
                                         "this app, so keep FuseCraft where it is now.");
        if (!ok) details += QStringLiteral("\n\nIf Terminal does not find them: ") + pathAdvice();
        QMessageBox *box = newBox(owner,
            QStringLiteral("The FuseCraft command-line tools are installed in %1.").arg(QLatin1String(kShownFolder)),
            details);
        box->addButton(QMessageBox::Ok);
        box->open();
    });
}

} // namespace CommandLineTools
