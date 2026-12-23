#pragma once

// Terminal commands of the direct-download Mac app.  The app carries an
// installer (Contents/Resources/install-command-line-tools.sh) that links
// its programs into ~/.local/bin.  At launch the app reads the PATH of the
// user's login shell and offers the installer when no cupl command is
// found there; the offer can be declined for good.
//
// The sandboxed App Store app has no installer and may neither read files
// nor run programs outside its container. It points to the command-line
// package instead, which installs /usr/local/fusecraft and an empty marker
// file /usr/local/fusecraft/version/<version>; whether a path exists is all
// the sandbox lets the app learn, and all it needs.  Before 3.0 the package
// installed /usr/local/lincupl; such an installation counts as another
// version, so the app offers the update.

#include <QString>
#include <QStringList>

class QWidget;

namespace CommandLineTools {

enum class State {
    Available,       // a cupl command is on the shell's PATH
    NotOnPath,       // linked in the default folder, which is not on PATH
    NotInstalled,
};

// The installer of this app, or an empty string when the app has none
// (builds outside an app bundle, sandboxed editions, other systems).
QString installerPath();

// The default folder of the installer: ~/.local/bin.
QString defaultFolder(const QString &home);

// How the commands stand, from the directories of the shell's PATH and
// the home folder.
State stateFor(const QStringList &shellPath, const QString &home);

// The directories of PATH as printed after the marker line by the shell.
QStringList parseShellPath(const QString &output);

// Checks after launch and offers the installer when the commands are
// missing, unless the user asked never to be asked again.
void offerAtStartup(QWidget *parent);

// Runs the installer and reports the outcome (menu command).
void install(QWidget *parent);

enum class PackageState {
    Current,         // the package of this version is installed
    OtherVersion,    // a package is installed, but not of this version
    NotInstalled,
};

// True in the sandboxed edition, which checks the package instead of
// offering an installer.
bool checksPackage();

// Where the package installs: /usr/local/fusecraft.
QString packageRoot();

// Where the package installed before 3.0: /usr/local/lincupl.
QString legacyPackageRoot();

// The package's state under root compared with version, from file
// existence alone.
PackageState packageState(const QString &root, const QString &version);

// As packageState(root, version), but a package found only under
// legacyRoot, from before 3.0, is of another version.
PackageState packageState(const QString &root, const QString &legacyRoot, const QString &version);

// The release page with the package of this version.
QString packageDownloadUrl(const QString &version);

// Shows the package's state with a link to the download page (menu
// command of the sandboxed edition).
void showPackageStatus(QWidget *parent);

} // namespace CommandLineTools
