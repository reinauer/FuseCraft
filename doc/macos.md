# Native macOS application

The macOS package contains the Qt FuseCraft desktop application with its
waveform editor, the command-line tools, device descriptions and offline help.
It does not require Homebrew, Qt or other development tools on the user's
machine. Drag FuseCraft into Applications and open it from Finder. The
waveform editor opens from **Run > Waveform Editor** (F12), and FuseCraft
opens `.pld`, `.si`, `.so`, `.wo` and the other design files from Finder;
a `.wo` file opens in the waveform editor. (Earlier versions had a separate
`linsim` program.)

## Release baseline

`cmake/macos-qt.json` pins the Qt source release and its SHA-256 digest,
the minimum OS version (macOS 13.0), and the architectures (Apple Silicon
and Intel). Build both Qt and FuseCraft with these settings. Changing only
the application's deployment target cannot make newer Qt binaries run on
an older system.

The package verifier examines every Mach-O architecture in every shipped
executable, framework and plugin. It rejects deployment targets above the
baseline, missing architectures, missing libraries, and runtime dependencies
outside the bundle other than Apple's system libraries. These checks do
not replace runtime testing on the oldest supported OS.

## Build

Use a full Xcode installation, CMake 3.28 or newer, Ninja, Python 3.12
or newer, Autoconf, Bison 3.6 or newer, Flex 2.6 or newer, and gperf.
Install Bison and Flex with Homebrew (`brew install bison flex`) so the
synthesis builder uses a matching lexer generator and C++ header.
Select the desired Xcode without changing the system-wide setting:

```sh
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
python3 tools/macos-build-qt.py
python3 tools/build_icarus_native.py --jobs 3
python3 tools/build_yosys_native.py --jobs 3
python3 tools/build_ghdl_native.py --jobs 3
cmake -S . -B build/macos -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 \
  '-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64' \
  -DQt6_DIR="$PWD/build/macos-qt/install/lib/cmake/Qt6" \
  -DFUSECRAFT_ICARUS_PREFIX="$PWD/build/icarus-native/install" \
  -DFUSECRAFT_YOSYS_PREFIX="$PWD/build/yosys-native/install" \
  -DFUSECRAFT_GHDL_PREFIX="$PWD/build/ghdl-native/install" \
  -DFUSECRAFT_USE_QTHELP=OFF
cmake --build build/macos --parallel 8
python3 tools/macos-package.py
python3 tests/macos_package.py build/package/FuseCraft.app
python3 tools/macos-dmg.py build/package/FuseCraft.app build/FuseCraft.dmg
```

The Qt build uses bundled dependency sources instead of Homebrew libraries.
It includes the ARM intrinsic header required by newer Clang versions.
Qt Help is optional; the package uses the existing offline HTML help viewer
so QtBase is sufficient. The build remains outside the source checkout's
tracked files. Output directories must be new to prevent overwriting an
existing package.

The Icarus, Yosys and GHDL builders also target both architectures and macOS 13.
The package includes their runtimes, source archives and license notices;
users can compile Verilog or VHDL and run timing simulation without installing
additional development tools.

The default `fusecraft.dl` is compiled from the checked-in device descriptions.
The application takes only FuseCraft's own data from the build (`fusecraft.dl`,
the device groups, the Verilog cell libraries and the help pages). Files
that `wincupl-extract-data` put into `share/fusecraft` of the checkout for
the regression tests are never copied into it; `tools/macos-package.py`
and `tests/macos_package.py` refuse an application that holds one.

The DMG step uses Finder to save the window background and icon positions.
macOS may ask for permission to automate Finder. Artwork is committed so
normal packaging needs no SVG renderer. To regenerate it from the editable
SVGs, install librsvg and run `sh packaging/macos/render.sh`.

## Signing and distribution

Without a signing identity, the package is ad-hoc signed for local testing.
For direct distribution, supply a Developer ID Application identity:

```sh
export FUSECRAFT_CODESIGN_IDENTITY='Developer ID Application: Your Name (TEAMID)'
export FUSECRAFT_NOTARY_PROFILE='your-notarytool-keychain-profile'
python3 tools/macos-package.py --output build/signed
python3 tools/macos-dmg.py build/signed/FuseCraft.app build/FuseCraft-signed.dmg
```

Nested executables and frameworks are signed individually before the app.
The DMG is signed, submitted to Apple's notary service and stapled only when
the corresponding settings are supplied. Credentials stay in the keychain;
the scripts do not store them. Verification failures stop packaging.

Instead of a keychain profile, notarization can use an App Store Connect API
key: set `FUSECRAFT_NOTARY_KEY` (the `.p8` file), `FUSECRAFT_NOTARY_KEY_ID` and
`FUSECRAFT_NOTARY_ISSUER`, or pass `--notary-key`, `--notary-key-id` and
`--notary-issuer`. A rejected submission prints Apple's log.

### Signing in CI

The native application job signs with Developer ID and notarizes when the
repository has these Actions secrets, and never for pull requests:

| Secret | Content |
|---|---|
| `MACOS_CERTIFICATE_P12_BASE64` | `base64 -i` of the exported Developer ID Application certificate and key (`.p12`) |
| `MACOS_CERTIFICATE_PASSWORD` | the export password of that `.p12` |
| `MACOS_NOTARY_KEY_P8_BASE64` | `base64 -i` of the App Store Connect API key (`.p8`) |
| `MACOS_NOTARY_KEY_ID` | the key's ID |
| `MACOS_NOTARY_ISSUER_ID` | the issuer ID shown with the key |
| `MACOS_INSTALLER_P12_BASE64` | `base64 -i` of the exported Developer ID Installer certificate and key (`.p12`) |
| `MACOS_INSTALLER_PASSWORD` | the export password of that `.p12` |
| `SPARKLE_ED_PRIVATE_KEY` | the EdDSA private key for update signing (base64, as written by Sparkle's `generate_keys -x`) |

The job imports the identity into a temporary keychain, which it deletes at
the end. The app, the DMG and the programs of the command-line package are
then signed with hardened runtime, and the DMG is notarized and stapled. With
the installer secrets the command-line package is signed with the Developer ID
Installer identity, notarized and stapled as well; without them it stays
unsigned. Without the signing secrets everything is ad-hoc signed, as in pull
requests.

The app includes Qt license texts, third-party notices, the compatibility
patch and a build recipe under `Contents/Resources/licenses/Qt`. `SOURCE.md`
there identifies the exact upstream source archive and its SHA-256 checksum.
The archive stays outside the app and DMG. Qt is dynamically linked; modified
builds can be packaged with ad-hoc signatures for local use.

## Updates

The direct-download app updates itself with [Sparkle](https://sparkle-project.org).
On its second launch Sparkle asks whether to check for updates automatically;
**Options > Check for Updates Automatically** changes that later, and
**FuseCraft > Check for Updates...** checks once. Updates are offered with
**Install Update**, **Remind Me Later** and **Skip This Version**.

The app reads its feed from
`https://github.com/reinauer/FuseCraft/releases/latest/download/appcast.xml`,
so it always sees the newest published release; pre-releases are not offered.
For each `v*` tag the DMG job signs the notarized DMG with the EdDSA key in
`SPARKLE_ED_PRIVATE_KEY` and writes `appcast.xml`
(`tools/macos-appcast.py`), which the release publishes next to the DMG. The
script checks the signature against `packaging/macos/sparkle-public-key.txt`,
the key built into the app as `SUPublicEDKey`, and the release fails if they
do not match. Sparkle refuses an update without a valid signature, and the
replaced app must also carry the same Developer ID signature. Keep the private
key safe: without it, released apps cannot accept further updates.

Builds link Sparkle when CMake gets
`-DFUSECRAFT_SPARKLE_FRAMEWORK=/path/to/Sparkle.framework`; CI fetches the
pinned release by checksum. `tools/macos-package.py` embeds the framework
(`--sparkle`, or `FUSECRAFT_SPARKLE_FRAMEWORK`) without headers or XPC services
and signs it with the app. The sandboxed and App Store builds never contain
Sparkle; App Store updates come from the App Store.

To try a release before publishing it, point an installed app at another feed;
the update must still be signed:

```sh
defaults write ~/Library/Preferences/org.lincupl.LinCUPL.plist \
    FuseCraftUpdateFeedURL https://example.org/appcast.xml
defaults delete ~/Library/Preferences/org.lincupl.LinCUPL.plist FuseCraftUpdateFeedURL
```

Use the file path: if a sandbox container for `org.lincupl.LinCUPL` exists,
`defaults write org.lincupl.LinCUPL` writes into the container instead.

## Command-line tools

The direct-download app includes an optional installer for Terminal commands.
At launch the app asks your login shell for its PATH, as a new Terminal
window would have it. When no `cupl` command is found there, it offers to
install the commands, with the choices *Install*, *Not Now* and *Don't Ask
Again*. If the commands are already linked in `~/.local/bin` but that folder
is not on PATH, it shows the line to add to the shell configuration instead.
*Install Command-Line Tools...* in the FuseCraft menu runs the installer at any
time. If the shell does not answer within ten seconds, the app does not ask.

Move the app to its permanent location first. To install from Terminal, run:

```sh
/Applications/FuseCraft.app/Contents/Resources/install-command-line-tools.sh
```

This creates links in `~/.local/bin` for `cupl`, `csim`, the fitters, JEDEC tools,
and the `fusecraft` application. Pass another directory as the sole
argument to install there. The installer checks all destinations first, leaves
existing files and unrelated links untouched, and accepts links that already
point to this app. A `linsim` link an earlier version made to this app is
removed. It does not use `sudo` or change shell configuration.

If the directory is not on PATH, add it in your shell configuration; for the
default directory, use:

```sh
export PATH="$HOME/.local/bin:$PATH"
```

App Store and other sandboxed packages do not include this installer. Their
helpers run inside the application sandbox and cannot be used as independent
Terminal commands. Use the command-line package below, or the direct-download
edition, for command-line work.

## Command-line package

Releases also include `fusecraft-<version>-macos-cli.pkg`, an installer package
with the command-line programs only: `cupl`, `csim`, `cbld`, `backpin`, `cfitr`,
the fitters and the JEDEC tools, for Apple Silicon and Intel, macOS 13 or
later. They need no Qt. The package installs them with the device library and
the documentation under `/usr/local/fusecraft`, and adds `/usr/local/fusecraft/bin`
to the PATH of new Terminal sessions through `/etc/paths.d/fusecraft`.
Packages before 3.0 (LinCUPL) used `/usr/local/lincupl` and
`/etc/paths.d/lincupl`; since the macOS Installer does not delete the files of
an earlier version, the preinstall script removes them when they are laid out
as that package left them (with its `version` folder and `bin/cupl`, and a
PATH entry naming `/usr/local/lincupl/bin`).

The package also installs an empty file `/usr/local/fusecraft/version/<version>`,
and its preinstall script removes the marker of an earlier version. The App
Store edition cannot install the commands itself, and its sandbox lets it
neither read files there nor run the programs, but it may test whether a path
exists. At launch it checks for `/usr/local/fusecraft/bin/cupl` and the marker
of its own version; a package found only in `/usr/local/lincupl` is from
before 3.0 and counts as another version. When the package is missing, or is
of another version, it
offers **Open Download Page** (the GitHub release of its version), **Not Now**
and **Don't Ask Again**; for another version that choice lasts until the app
version changes. **FuseCraft > Command-Line Tools...** shows the state at any
time.

Build it from the universal build of the application:

```sh
python3 tools/macos-cli-pkg.py --build build/macos --output build/FuseCraft-command-line-tools.pkg
```

The script checks every program for both architectures, the 13.0 baseline and
system-only libraries, and that each one starts. `--verify PACKAGE` repeats
the checks on an existing package. Without identities the programs are
ad-hoc signed and the package is unsigned. For distribution, set
`FUSECRAFT_CODESIGN_IDENTITY` (Developer ID Application, for the programs),
`FUSECRAFT_INSTALLER_IDENTITY` (Developer ID Installer, for the package) and
`FUSECRAFT_NOTARY_PROFILE`; the package is then signed, notarized and stapled.

To remove an installed package (the last two paths are those of packages
before 3.0):

```sh
sudo rm -rf /usr/local/fusecraft /etc/paths.d/fusecraft /usr/local/lincupl /etc/paths.d/lincupl
sudo pkgutil --forget org.lincupl.cli
```

## App Store builds

The same sources support a separate sandboxed configuration. The pinned Qt
build enables App Store compliance. Configure the application with
`-DFUSECRAFT_APP_STORE=ON` in a separate build directory, retaining the Qt path,
architectures and deployment target from the build command above:

```sh
cmake -S . -B build/macos-store -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 \
  '-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64' \
  -DQt6_DIR="$PWD/build/macos-qt/install/lib/cmake/Qt6" \
  -DFUSECRAFT_ICARUS_PREFIX="$PWD/build/icarus-native/install" \
  -DFUSECRAFT_YOSYS_PREFIX="$PWD/build/yosys-native/install" \
  -DFUSECRAFT_USE_QTHELP=OFF -DFUSECRAFT_APP_STORE=ON
cmake --build build/macos-store --parallel 8
python3 tools/macos-package.py --build build/macos-store \
  --distribution sandbox --output build/sandbox
```

This creates an ad-hoc signed sandbox build for local testing. An Apple
Development identity may also be supplied with `--identity`; a matching
development profile can be embedded with `--profile` and `--team-id`.
Keep this local test build separate from the distribution-signed build.

The app can read and write user-selected files and preserve access with
security-scoped bookmarks. Select the project folder to authorize its source
files, includes and generated outputs. Compiler, fitter and simulator helpers
inherit the app sandbox. Helpers have only the sandbox and inheritance
entitlements; frameworks and plugins have no entitlements. The package verifier
checks these distinctions, the signing identifiers and the signing team.

For an upload, register the explicit bundle identifier in the Apple Developer
account and App Store Connect. The default is `org.lincupl.LinCUPL`; use
`--bundle-id` to match another registered identifier. Create an Apple
Distribution certificate, a Mac Installer Distribution certificate, and a
macOS App Store provisioning profile that includes the application certificate.
Install both certificates with their private keys in the keychain and download
the profile. The script requires a profile for App Store builds so the same
package can be used with TestFlight.

```sh
python3 tools/macos-package.py --build build/macos-store \
  --distribution app-store --output build/store \
  --build-number 1 \
  --team-id TEAMID --profile /path/to/FuseCraft.provisionprofile \
  --identity 'Apple Distribution: Your Name (TEAMID)' \
  --installer-identity '3rd Party Mac Developer Installer: Your Name (TEAMID)' \
  --pkg build/FuseCraft-AppStore.pkg
```

The script rejects expired profiles, mismatched identifiers, teams and signing
certificates, development profiles for store distribution, and builds without
the sandbox configuration or compliant Qt. It embeds the profile and signs
nested code before signing the app, then creates a single-app installer with
Apple's `productbuild`. `--pkg` is optional if only the signed app is needed.
Installer output paths must be new. No credentials are written into the source
tree and no upload occurs automatically.

Use a new `--build-number` for each upload. `--previous-build-number` can enforce
that the new number exceeds the last uploaded value. The build number is
separate from the release version, which comes from the configured CMake build
so the bundle and About dialogs agree. An explicit `--version` must match it.
Upload the `.pkg` with Apple's Transporter,
test it through TestFlight, then select the build for App Review in App Store
Connect. Direct-download releases continue to use the DMG workflow above.

The **App Store package** workflow (`.github/workflows/appstore.yml`) does
the same in CI, with the Qt, Icarus, Yosys and GHDL builds that the release
workflow caches. Run it by hand from the Actions tab on `main` or a tag and
give it the new build number; the signed `.pkg` is the run's artifact. It
needs five repository secrets:

| Secret | Contents |
| --- | --- |
| `MACOS_APPSTORE_CERTIFICATE_P12_BASE64` | Apple Distribution certificate and private key, exported from Keychain Access as `.p12`, base64-encoded |
| `MACOS_APPSTORE_CERTIFICATE_PASSWORD` | the password of that `.p12` |
| `MACOS_APPSTORE_INSTALLER_P12_BASE64` | Mac Installer Distribution certificate and private key, as `.p12`, base64-encoded |
| `MACOS_APPSTORE_INSTALLER_PASSWORD` | the password of that `.p12` |
| `MACOS_APPSTORE_PROFILE_BASE64` | the Mac App Store provisioning profile, base64-encoded |

For example `base64 -i distribution.p12 | gh secret set MACOS_APPSTORE_CERTIFICATE_P12_BASE64`.
The team identifier is read from the Apple Distribution identity. The
workflow uploads nothing to Apple.

Both distribution channels include the same Qt notices, source-download
instructions and build recipe. Store packaging does not change the licenses
of FuseCraft or its dependencies. The direct-download app also carries
Sparkle's license in `Contents/Resources/licenses/Sparkle`; `--sparkle`
expects it as `LICENSE` beside `Sparkle.framework`, as in Sparkle's release
archive.

### Building with modified Qt

The About dialog links to the Qt license and source instructions. The patch
and runnable build recipe are in `Contents/Resources/licenses/Qt/source`;
`SOURCE.md` in the parent directory links to the exact upstream archive.
The release downloads also include these instructions as `Qt-source.md` and
the recipe as `Qt-rebuild.zip`. FuseCraft's application source is available
under BSD-2-Clause from the project repository.

To build with your own Qt changes, first run `tools/macos-build-qt.py` with a
separate `--work` directory and `--prefix`. Edit the unpacked Qt source under
that work directory and rerun the command; it retains source edits and rebuilds
the modified library. Configure FuseCraft with `Qt6_DIR` pointing at the modified
prefix and `FUSECRAFT_APP_STORE=OFF`, then package with `--distribution direct`
and `--identity -`. You can install and run that local build without an Apple
developer account or the application's distribution certificate.

When distributing your own Qt changes, include them with the rebuild recipe
and retain the license texts and notices. The build script records its
compatibility patch; additional edits must also be made available. Keep a copy
of the pinned upstream archive so source access can be restored if its download
URL changes.

## Validation

```sh
python3 tools/macos-package.py --verify build/package/FuseCraft.app
python3 tests/macos_package.py build/package/FuseCraft.app --architecture arm64
python3 tests/macos_package.py build/package/FuseCraft.app --architecture x86_64
```

The package test copies and renames the app into a temporary path containing
spaces, removes development-library environment overrides and restricts PATH
to system tools. It launches both GUI executables, compiles and simulates a
design, checks JEDEC decoding and runs all three ATF150x fitters. Testing the
Intel slice on Apple Silicon requires Rosetta. Release testing should also
exercise Finder document opening, Help and the waveform editor on macOS 13
and the current OS, using a clean user account without development tools.

Run `python3 tests/macos_signing.py` to check build-number, identity and profile
validation. The command-line relocation test above is for direct-download
packages: inherited-sandbox helper tools must be tested through the sandboxed
GUI, not launched independently from an unsandboxed shell. For a sandbox build,
test opening a project folder, includes, all three fitters, generated outputs,
simulation, closing and reopening a recent project, and permission denial.

### File and project access

Opening a file through Open or Finder authorizes that file. FuseCraft keeps a
file bookmark for recent files and saves changes through native coordinated
atomic writing; it does not ask for the containing folder just to view or edit
one file. Save As authorizes its selected destination. A file bookmark never
counts as permission for neighboring sources or outputs.

Compile and Simulate need access to the project folder for includes and generated
files. File > Open Project Folder grants that access through the standard folder
picker. File > Allow Include Folder adds a separate include directory when one
is needed. The app remembers the most recent 32 file or folder grants and keeps
at most 64 distinct grants active in one process. Missing or revoked file access
is restored with a file picker; project builds request their containing folder.
External tools remain available in the direct-download edition.

The signed sandbox regression can be run with:

```sh
python3 tests/macos_sandbox.py build/sandbox-package/FuseCraft.app
```

The first run uses a native folder picker; choose the exact test folder requested
by the script. It then checks compilation with includes, simulation, nested
ATF1502 fitting, waveform export and a fresh launch using the saved bookmark.
The script then opens another test document through the normal macOS file-open
event, without a folder picker. The IDE and its waveform editor must atomically
save that file while neighboring files remain inaccessible. A fresh IDE launch checks
that its file bookmark persists. Use `--file-only` to run just these document
checks. They run separately because child processes inherit the parent's existing
folder grants; passing a narrower bookmark cannot remove access already inherited.
The workflows reject unsandboxed executables and have a 120-second watchdog.
