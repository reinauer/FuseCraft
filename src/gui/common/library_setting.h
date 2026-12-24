#pragma once

#include <QString>

// The device library setting of FuseCraft (paths/deviceLibrary) and of its
// waveform editor (waveformEditor/Simulator/libraryPath).
//
// The library that comes with FuseCraft is stored as the word "default", not
// as a path: a path into the application would break when the disk image it
// was started from is ejected (/Volumes/FuseCraft/...) or the application is
// moved, renamed or updated.  A library outside the installation, such as a
// WinCUPL Atmel.dl, is stored as an absolute path.
namespace LibrarySetting {

// The stored value that stands for the library that comes with FuseCraft.
QString defaultValue();

// True for an empty value or the default marker.
bool isDefault(const QString &stored);

// True when `path` is a file of a FuseCraft installation: anything in a disk
// image volume named FuseCraft..., anything in a FuseCraft application bundle or
// in the bundle of the running application (`applicationDir`, the directory
// of the program), and the fusecraft.dl of any share/fusecraft directory
// (installation prefixes and build trees).  So that settings of LinCUPL
// (before 3.0) become the default marker, LinCUPL disk images and bundles
// and the lincupl.dl of a share/lincupl directory count too.
bool isInInstallation(const QString &path, const QString &applicationDir);

// The value to store for a library the user chose: empty for none, the
// default marker for a library of a FuseCraft installation, else the
// absolute path.  A lincupl.dl is never stored: it becomes the fusecraft.dl
// beside it, else the default marker.
QString forStorage(const QString &chosen, const QString &applicationDir);

// A stored value as it should now read: earlier versions stored the
// absolute path of the bundled library, which becomes the default marker,
// and any lincupl.dl, there or not, becomes the fusecraft.dl beside it, else
// the default marker (FuseCraft 3.0 renamed the library and uses no
// lincupl.dl).
QString migrate(const QString &stored, const QString &applicationDir);

} // namespace LibrarySetting
