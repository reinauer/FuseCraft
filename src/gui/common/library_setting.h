#pragma once

#include <QString>

// The device library setting of FuseCraft (paths/deviceLibrary) and of its
// waveform editor (waveformEditor/Simulator/libraryPath).
//
// The library that comes with FuseCraft is stored as the word "default", not
// as a path: a path into the application would break when the disk image it
// was started from is ejected (/Volumes/LinCUPL/...) or the application is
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
// of the program), and the fusecraft.dl (or lincupl.dl, its LinCUPL
// name) of any share/fusecraft or share/lincupl directory
// (installation prefixes and build trees).
bool isInInstallation(const QString &path, const QString &applicationDir);

// The value to store for a library the user chose: empty for none, the
// default marker for a library of a FuseCraft installation, else the
// absolute path.
QString forStorage(const QString &chosen, const QString &applicationDir);

// A stored value as it should now read: earlier versions stored the
// absolute path of the bundled library, which becomes the default marker,
// and a lincupl.dl that no longer exists becomes the fusecraft.dl beside
// it, if there is one (FuseCraft 3.0 renamed the library).
QString migrate(const QString &stored, const QString &applicationDir);

} // namespace LibrarySetting
