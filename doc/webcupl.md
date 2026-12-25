# FuseCraft Web

FuseCraft Web is a browser workspace for FuseCraft. Edit projects, build designs
and inspect simulated waveforms in one interface. The native launcher
serves the interface over loopback and works on project files on disk.
The static build runs the compiler, fitter and simulator inside browser
workers and keeps project data in the browser.

## Native launcher

Building requires Qt 6 Core, Network and Gui, Node.js 22.12 or newer, npm,
and the normal FuseCraft build dependencies. Qt Gui supplies the color type
used by the desktop waveform editor's shared waveform document; the service uses QCoreApplication
and does not open a Qt window. Frontend dependencies are pinned in the
npm lockfile. Node.js is only used during the build.

```sh
cmake -S . -B build -DFUSECRAFT_BUILD_WEB=ON
cmake --build build --target fusecraft-web -j
build/bin/fusecraft-web /path/to/project
```

On macOS, add `-DCMAKE_PREFIX_PATH=/opt/homebrew/opt/qt` if Qt is not
already discoverable. The default build leaves FuseCraft Web disabled.

`fusecraft-web --demo` creates an editable counter example under the system
temporary directory. It prints the directory and launch URL and opens the
browser. `--no-browser` only prints the URL. `--port` selects a fixed port;
`--tools` and `--library` override the sibling executables and installed
library. A demo directory is not removed on shutdown, but the operating
system may clean temporary files later.

The frontend is embedded in the executable. Installation also needs the
usual Qt shared libraries, `cupl`, `csim`, the device library, and any
external fitter required by a selected device.

## Workspace behavior

- Open CUPL (`.pld`), Verilog (`.v`/`.sv`), VHDL (`.vhd`/`.vhdl`),
  vector (`.si`), include and device source files in Monaco. Generated
  text artifacts are read-only. Each open file keeps its own undo history.
- **New file** offers the desktop IDE's New actions: **New design** (the
  New Project wizard: header fields, language, device, pins with a live
  preview of the source and, for Verilog and VHDL, the `.pins`
  constraints and `.rtl.json` settings), **New simulation** (the .si
  wizard for the current design: its signals with pins, active-low marks
  and roles, and a preview of the vectors; build an RTL, ABEL-HDL or
  PALASM design first) and **Other file** by name (a `.pld` starts as the
  IDE's empty design). Both wizards run `cupl --new-design` and
  `cupl --new-simulation`, so they write what the desktop dialogs write.
  New files never overwrite an existing path; renaming checks the saved
  revision and preserves the original bytes. Update includes and companion
  file names when renaming a design.
- Build saves edited buffers and defaults to `cupl -jalxn -m4`. Simulate builds
  first, then invokes `csim -lnw` on success. The active design tab selects
  the build target; opening its vectors or artifacts keeps that target.
- **Verilog settings** and **VHDL settings** select the top module or
  entity, device, source files and pin constraints. VHDL also supports
  architecture selection, libraries and generics. See [Verilog](verilog.md)
  and [VHDL](vhdl.md) for the supported designs and project format.
- **Compiler and JEDEC tools** controls minimization, state encoding,
  polarity, product-term sharing, security fuses and optional EDIF, PLA
  and fuse-plot output. Compiler settings are remembered in this browser.
- **JEDEC simulation** runs `csim -flnw` on the selected fuse map and its
  matching `.si` file, without compiling the source or requiring `.abs`.
  **Equivalence** runs `jedcompare` on two maps, with combinational or
  sequential checking and explicit input/state/transition limits. The
  output distinguishes equivalent, different and inconclusive results.
- The `.si` tab offers **Source** and **Vector grid** views. The grid edits
  pin states and bus values, adds, removes and reorders rows,
  and preserves untouched text. Named fields use companion `.pld` metadata.
  Unsupported syntax stays available in the source editor with an explanation.
  The grid supports ORDER lists/ranges, fields, binary/octal/decimal/hex
  values, `$MSG` and `$REPEAT`. Macro/control-flow constructs, multiple
  ORDER sections, mixed quoted state masks and numeric literals wider than
  32 bits remain source edits; opening them never rewrites the file.
- Diagnostics use the desktop application's parser. Clicking a diagnostic
  opens its source location. Compiler output remains available separately.
- Waveforms use the desktop waveform editor's `SimDocument`, including bus values and mismatch
  records. The viewer supports zoom, scrolling and a vector cursor. The
  horizontal scale is vector steps, not propagation timing. **Open VCD**
  opens a separate recording with timestamps, two measurement cursors and
  signal filtering. Switching back to vector results preserves vector editing.
- The adjacent **Timing** tab shows sortable propagation, register and clock
  limits from fitter reports. XC9500XL reports also include clock-enable
  setup/hold requirements and derived clocks. Selecting a path highlights
  its pins and corresponding waveform signals. Missing timing values remain
  visibly unavailable; structural switch-matrix counts are not times.
- **Run Timing Simulation** rebuilds ATF150x, XC9500XL and ispMACH 4000
  designs with their fitted netlist and SDF, then opens a VCD recording. An
  ispMACH 4000 design keeps the timing options of its `PROPERTY lattice`
  statement, such as the speed grade `tPD`. The vector period defaults
  to 100 ns; C/K pulses switch at one quarter and three quarters of the period.
  Modeled data, toggle and clock-enable setup/hold violations appear under
  **Problems**, with the time, cell instance, required and observed interval.
  Clicking a violation opens the corresponding `.si` row. Completed runs
  retain their waveform even when violations occur. Other timing checks
  (such as recovery/removal and pulse width) and expected L/H output values
  are not checked by this mode.
- A vector containing **P** enters register preload. For registers with a
  mapping in the fitted netlist, 0/1/X load raw Q without ORDER, FIELD or output
  polarity inversion; other states preserve Q. Register pads are released,
  clocks do not pulse, and preload is held until the next ordinary vector.
  Other input pins receive raw 0/1/X during preload, C/K retain their level,
  and other tokens release the input. A raw load into an
  unmapped register or node is reported rather than guessed. machfitr's
  ispMACH 4000 netlists have no preload; FuseCraft Web adds it for the registers
  and latches that drive pins (an active asynchronous reset or preset still
  shows at their outputs).
- Device attributes come from the installed library. Pin assignments come
  from the compiled design. The diagram is a logical pin map, not a
  physical package drawing.
- Save checks the file's content revision before an atomic replacement.
  An external edit produces a conflict without discarding the browser's
  changes. Reload is explicit and asks before discarding unsaved edits.
  Existing Latin-1 encoding and LF/CRLF line endings are preserved.
- Unsaved buffers, open tabs and layout are stored in the browser. Draft
  recovery is best effort: browser storage can be disabled, cleared or
  exhausted. Save writes the actual project files.

The server binds only to IPv4 loopback. API requests require the random
launch token and a matching Host/Origin. Open the full printed URL in each
new browser tab. Source files are limited to 4 MiB; hidden files, symlinks
and paths outside the project are not offered. The selected project is
trusted compiler input, not an execution sandbox. Jobs have a three-minute
limit. Stop terminates the tool process and its fitter descendants.
On POSIX systems, terminal interruption and shutdown also stop that process
group. The Windows launcher uses the system process-tree termination tool.

The command-line tools expose additional options beyond the browser controls.
Device decoder support for JEDEC simulation and comparison is the same as
the corresponding native tools; fitting a device does not imply that its
fuse map can be decoded for simulation.

## Development and validation

The interface uses separate `ProjectStorage` and `ToolRunner` contracts.
The native adapter uses the loopback service; HTTP requests and launch
tokens are confined to that adapter. The static build uses IndexedDB
project storage and WebAssembly workers through the same contracts. A
mounted workspace keeps the same backend; switching backends must recreate
the workspace so its buffers and jobs stay together.

FuseCraft Web uses the overall FuseCraft version from the top-level CMake project.
The frontend build reads that same value and reports a mismatch if it
connects to a local service from a different FuseCraft version. There is no
separate frontend product version.

The native service is in `src/webcupl/server.cpp`; the React/TypeScript
frontend is in `src/webcupl/frontend`. CMake runs `npm ci`, type-checks and
bundles the frontend, and embeds it with Qt's resource compiler. React,
Monaco, icons and fonts are bundled locally, with third-party notices at
`/licenses.txt`. Our source files use the repository's BSD-2-Clause license.

```sh
ctest --test-dir build -R '^webcupl_' --output-on-failure
```

The integration test uses a temporary workspace and real compiler and
simulator processes. It checks API access boundaries, save conflicts,
encoding, generated files, waveform bus values and diagnostic locations.
The frontend adapter test also uses real project files and native tools,
checking reconnects, version mismatches, save conflicts and result data.
Browser validation should additionally exercise editing and undo across
tabs, save and recovery, error navigation, panel resizing, both themes,
waveform scrolling and zoom, and keyboard access. The static workspace has
been exercised on macOS in Chromium, Firefox and Playwright's WebKit engine.
WebKit testing does not replace testing the shipping Safari application;
other operating systems also need separate validation.

`tests/webcupl_browser.js` exercises the editor, tab undo, real diagnostics,
waveform controls, themes and quick-open through Playwright CLI. Run it
only against a dedicated `fusecraft-web --demo` workspace: it deliberately
introduces and then removes a compiler error. Open the printed URL in a
named Playwright session, create `output/playwright`, and run:

```sh
playwright-cli -s=webcupl run-code --filename tests/webcupl_browser.js
```

## WebAssembly tools

The `webcupl_wasm` target builds the existing `cupl`, `csim`, `jedcompare`,
OpenMACHXL and ATF150x fitter sources with Emscripten. It compiles the same
C and C++ code, compiler phases and generated device library as the native
build. Qt and the local HTTP service are not needed for these modules.

Install and activate Emscripten **7.0.4** using
[emsdk](https://emscripten.org/docs/getting_started/downloads.html), then
source its `emsdk_env.sh`. Python, CMake and a build tool are also needed;
Node.js runs the parity test. The GHDL browser runtime has a separate Ada
toolchain; the command below builds it in Docker. Start Docker first.
From the repository root:

```sh
cmake -S . -B build/native -DFUSECRAFT_BUILD_GUI=OFF
cmake --build build/native --target cupl csim jedcompare machfitr fit1502 fit1504 fit1508 -j

python3 tools/build_ghdl_wasm.py --docker --work build/ghdl-wasm \
  --output build/ghdl-wasm/dist --jobs 4
emcmake cmake -S . -B build/wasm -DCMAKE_BUILD_TYPE=Release \
  -DFUSECRAFT_NATIVE_BIN_DIR="$PWD/build/native/bin" \
  -DFUSECRAFT_GHDL_WASM_DIR="$PWD/build/ghdl-wasm/dist"
cmake --build build/wasm --target webcupl_wasm -j
ctest --test-dir build/wasm --output-on-failure
```

`build/wasm/bin` contains `cupl.mjs`, `cupl.wasm`, `csim.mjs`, `csim.wasm`,
`fit150x.mjs`, `fit150x.wasm`, `fusecraft.dl`, `run.mjs`, `worker.mjs`
plus `jedcompare` and `machfitr` module/wasm pairs, the `yosys` and `ghdl`
runtime directories, `fitters.mjs` and license notices. Initialize submodules
with `git submodule update --init --recursive`
before configuring. Keep these files together. The
Emscripten modules are factories; importing them does not run the tools.
`cmake --install build/wasm --prefix /path/to/install` installs the bundle
under `share/fusecraft/wasm`.

`runTool()` in `run.mjs` accepts a tool name, CLI arguments, project files
as `{path, data}` pairs, and the library bytes. Paths are relative to the
project and data is a `Uint8Array`. An optional `epoch` sets
`SOURCE_DATE_EPOCH` for reproducible output. It returns the exit status,
stdout/stderr lines and the resulting project files. `cwd` selects a
relative project subdirectory; `fitterMode` selects `legacy` (default)
or `extended`. Each call creates a
fresh module with its own globals and memory. Files live only in its
virtual filesystem: `/project` for the project and `/library/fusecraft.dl`
for device data. No host filesystem is mounted, including under Node.js.

In a browser, start `worker.mjs` as a module worker and post the same
request with an `id`. It streams `{id, stream, line}` output messages, then replies with
`{id, result}` or `{id, error}` and closes. Use a new worker for each invocation; cancel with `terminate()`.
Pass compilation outputs into the subsequent simulation request. The UI
thread stays available while the C code runs synchronously in the worker.
This uses ordinary workers and does not require shared memory or
cross-origin isolation headers. The HTTP host only serves static files;
it must serve `.mjs` as JavaScript and `.wasm` as `application/wasm`.
The `webcupl_static` website target stages these modules as `.js` and
updates their imports, avoiding the extra `.mjs` MIME mapping on hosts.
Its browser entry point is `wasm/worker.js`.

The native/WebAssembly regression compares `.abs`, `.doc`, `.jed`, `.lst`,
`.sim`, `.so` and `.wo` bytes with a fixed output timestamp. It covers the
GAL22V10 counter and GAL16V8 gates examples, JEDEC simulation without an
ABS file, compiler errors, simulation mismatches and successful runs after
errors. ATF1502/1504/1508 tests cover combinational and registered designs,
both fitter modes, JEDEC simulation, nested project paths and fitter
failure propagation. Fitter artifacts are compared as well; only the
explicit elapsed-seconds footer in `.fit` reports is normalized. It also checks the shared product version and library bytes.

To repeat the comparisons in a real browser worker, generate the native
reference fixture and serve the build directory:

```sh
node tests/wasm_parity.mjs build/native/bin build/wasm/bin build/wasm/parity.json
python3 -m http.server 8766 --bind 127.0.0.1 --directory build/wasm
```

In another terminal, using Playwright CLI:

```sh
playwright-cli -s=fusecraft-wasm open http://127.0.0.1:8766/
playwright-cli -s=fusecraft-wasm run-code --filename tests/wasm_browser.js
playwright-cli -s=fusecraft-wasm close
```

The browser test compares the same native artifacts and checks that the
page remains responsive and requests only static files from its own host.
Generated fixtures stay in the build directory and are not distributed.

The compiler finds virtual `fit1502`, `fit1504`, `fit1508` and `machfitr`
executables when their engines are included in the build.
A small Emscripten-specific `runfit_spawn` hook passes the original fitter
arguments to a separate, initialized fitter module. The existing `-dev`
argument selects its device. Virtual files are copied into the fitter and
its results back into the compiler. Native process launching is unchanged.
Catalog targets that require other vendor fitter programs remain unavailable.
The parity cases do not establish coverage of every supported device or
compiler option. Chromium, Firefox and Playwright WebKit on macOS pass the
native artifact comparisons, editor and waveform interactions, ZIP round
trips, IndexedDB restoration, offline reload and simulation, and the ATF1502
fitting workflow. Firefox and WebKit also exercise the folder-import
explanation and cancellation. The expanded MACH and equivalence cases have
also been checked in Chromium. Actual Safari remains untested and is
outside the required validation checklist.

## Static browser workspace

After configuring the Emscripten build above, enable the frontend:

```sh
cmake -S . -B build/wasm -DFUSECRAFT_BUILD_WEB_STATIC=ON
cmake --build build/wasm --target webcupl_static -j
python3 -m http.server 8766 --bind 127.0.0.1 --directory build/wasm/site
```

Open `http://127.0.0.1:8766/`. The complete site is in `build/wasm/site`;
any ordinary static HTTP host can serve it. No compiler service, account,
project upload or server-side execution is used. Serve the directory as a
unit, including `assets`, `wasm`, `devices.json`, `examples` and notices.
The frontend needs Node.js/npm only at build time. Its version still comes
from the root FuseCraft project. The native `fusecraft-web /path/to/project`
launcher remains available and continues to use native tool processes.

The first visit opens the counter example. **New project** opens the New
Project wizard and makes its design a new project in browser storage;
download the current browser project before replacing it. Header buttons open a folder,
selected files or a ZIP, and download the complete project as a ZIP.
Picking files reads local bytes; nothing is uploaded. Some browsers label
the folder-import confirmation “Upload”; that gives the page local access,
not permission to send files to a server. FuseCraft Web explains this before
opening the picker. Importing another project replaces the saved browser
copy after confirmation. Download it first to keep a separate copy.

With File System Access support, **Open project folder** connects a folder
directly. Save and build results write to that folder after browser
permission. The sidebar says **Saved to local folder**. A remembered folder
reopens without prompting if permission is still granted; otherwise use
**Reconnect folder**. Opening a folder preserves the separate browser copy.

Other browsers, including the tested Firefox and WebKit, import a browser
copy. Save writes to IndexedDB on the current origin, not the original
folder or ZIP. The sidebar says **Saved in this browser**. Download project
ZIPs for durable copies; browser storage can be cleared or restricted.
Encoding and line endings are preserved in both modes.

Each import gets a new identity so earlier drafts cannot attach to
unrelated files with the same names. Changed inputs prevent stale job
results from being published. Folder saves compare fresh content hashes;
build publication stages writes and rechecks the folder before each file
commit. The browser API cannot make a multi-file filesystem transaction
or an atomic compare-and-swap against an external editor. If a later file
commit fails, the error lists files already updated. A narrow external
edit race remains between the final check and each filesystem operation.

Failed builds remove this session's unchanged generated artifacts.
Preexisting folder artifacts are only replaced if unchanged since the
build snapshot; they are not deleted automatically. Files edited outside
FuseCraft Web are preserved when cleaning stale artifacts. Jobs run in workers,
stream output and can be stopped; a three-minute deadline terminates a job.

Device metadata is generated from the same compiled device library and
field definitions as the tools. The browser reads existing `.sim` and
`.wo` formats for pins and waveforms. Parser tests compare those results
and diagnostic locations against the native FuseCraft Web service.

For a dedicated counter workspace, run `tests/webcupl_browser.js` through
Playwright CLI to exercise the interface and `tests/webcupl_static_browser.js`
to check ZIP round trips, persisted files and static-only network traffic.
The latter replaces its browser project. `tests/webcupl_offline_browser.js`
disconnects the test browser, reloads the workspace, verifies the cached
assets and simulates the counter. Storage tests cover save conflicts,
encoding, permission handling and partially completed folder writes.
`tests/webcupl_directory_browser.js` exercises actual writable streams and
persisted handles through a dedicated browser-private directory, with only
the picker selection substituted; it does not automate the OS folder picker.
`tests/webcupl_reload_browser.js` checks that saving flushes recovery drafts
before a reload, even when the usual draft debounce cannot run.
`tests/webcupl_update_browser.js` keeps an older page open while a new build
is deployed, then checks that **Update and reload** saves its pending edits
and runs simulation successfully after activation.

## Offline use and updates

The first visit downloads and verifies a complete application cache,
including the compiler, simulator, comparison tool, ATF150x and MACH
fitters, and device library.
Wait for **Offline ready** before disconnecting. The next reload can then
open the saved workspace and build or simulate without contacting the host.
HTTPS is required outside localhost. Browser eviction can remove a cache,
so offline readiness is checked rather than assumed.

An update downloads into a separate cache identified by its content hash.
It does not interrupt the current workspace. **Update and reload** saves
buffers first and activates only when other FuseCraft Web tabs are closed. Failed
or incomplete downloads leave the current build in place. The product
version remains the overall FuseCraft version; the cache hash is only an
internal build identifier.

To combine the project website and FuseCraft Web at `fusecraft.dev/playground/`, see
[the static hosting setup](webcupl-hosting.md). The same application can be
served at another directory without rebuilding it.
