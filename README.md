# FuseCraft

[![Coverity](https://img.shields.io/coverity/scan/lincupl.svg)](https://scan.coverity.com/projects/lincupl)

FuseCraft is a logic design toolchain for programmable logic on Linux, macOS
and Windows: write equations or HDL, assign pins, fit, simulate and generate
JEDEC files. It compiles CUPL designs (`.pld`) into fuse maps for PAL, GAL and
other SPLDs, the ATF750 and ATF2500, and the ATF150x, XC9500, MAX 7000, MACH
and ispMACH 4000 CPLDs, and simulates them against test vectors (`.si`). It
comes with an IDE and a waveform editor.

FuseCraft was called LinCUPL up to version 2.1. Version 3.0 renamed the
application, its packages, its install folders and its environment
variables; the command-line tools (`cupl`, `csim`, `jedsim`, ...) and file
formats keep their names. Set `FUSECRAFT_*` instead of `LINCUPL_*` variables.
LinCUPL's settings are taken over, but its data in `share/lincupl` is not
used any more; see [Renamed from LinCUPL](#renamed-from-lincupl).

Verilog, SystemVerilog and VHDL projects use the same device mapper, including
small GAL16V8, GAL20V8 and GAL22V10 designs, ATF150x and XC9500XL CPLDs.
Choose the device and assign the ports to package pins; the same editors,
fitters and simulation tools handle the resulting design. See
[Verilog projects](doc/verilog.md) and [VHDL projects](doc/vhdl.md) for
supported hardware and examples. Yosys synthesizes Verilog; VHDL uses GHDL
followed by Yosys.

ABEL-HDL modules (`.abl`) compile for the GAL16V8, GAL20V8, GAL22V10, the
PALs of fixed polarity, the ATF150x, XC9500 and ispMACH 4000 through the
same compiler; see [ABEL-HDL designs](doc/abel.md).

PALASM designs (`.pds`) for PAL and GAL devices compile the same way: cupl
translates them to CUPL source first. See [PALASM designs](doc/palasm.md).
So do GALasm (galette) designs for the GAL16V8, GAL20V8, GAL22V10 and
GAL20RA10, `.pld` files whose first line names the GAL; see
[GALasm designs](doc/galasm.md).

## Screenshots

`fusecraft` editing a GAL22V10 counter, with its source pin assignments in the
device inspector:

![FuseCraft editing a GAL22V10 counter in dark mode](doc/images/fusecraft.png)

The waveform editor of `fusecraft` (Run > Waveform Editor, F12) showing the
counter's simulated waveforms and test-vector results (the screenshot is
from before the waveform editor became part of `fusecraft`; its window
title and toolbar differ slightly now):

![The waveform editor showing the counter waveforms in dark mode](doc/images/linsim.png)

FuseCraft Web brings source editing, compilation, simulation and waveform
inspection into a browser workspace. Run the native `webcupl` launcher
locally, or build the static WebAssembly application to keep compilation
and project files entirely in the browser. See the [FuseCraft Web guide](doc/webcupl.md)
and [static hosting setup](doc/webcupl-hosting.md).

![FuseCraft Web simulating a GAL22V10 counter](doc/images/webcupl.png)

## Tools

| Program | Purpose |
|---|---|
| `cupl` | Compiles CUPL (`.pld`), GALasm (`.pld`), ABEL-HDL (`.abl`), PALASM (`.pds`), Verilog (`.v`/`.sv`) or VHDL (`.vhd`/`.vhdl`) to `.jed`, `.abs`, `.doc`, `.lst`, `.pla`, … |
| `csim` | The simulator: runs the vectors of a `.si` file against the compiled design, or against the fuse map of a `.jed` file |
| `jedinspect` | Inspects JEDEC fuse maps, prints fuse ranges and compares fuse states; supports JSON output |
| `jededit` | Sets, clears or toggles fuses and rewrites JEDEC files in canonical form with fresh checksums |
| `jedcompare` | Checks combinational or sequential JEDEC pin equivalence, also by matching the registers of two maps, and reports counterexamples |
| `jedsim` | Steps a fuse map or recovers equations, CUPL, PALASM, ABEL-HDL, Verilog and VHDL. Use `--formats FILE` to check available outputs |
| `jed2atf` | Converts EPM7032, EPM7064 and EPM7128 programming files into fuse maps for the pin-compatible ATF1502, ATF1504 and ATF1508, and proves each result equivalent |
| `jed2pld` | Converts JEDEC files to CUPL, OPAL, GALasm and other source formats with pin labels and optional strict validation |
| `jed2svf` | Writes SVF or XSVF files that JTAG players use to program ATF150x, XC9500XL, XC9500 and ispMACH 4000 CPLDs from a fuse map, and the MAX 7000S from its POF, and plays such files back into a fuse map |
| `fit1502`, `fit1504`, `fit1508` | Fitters for ATF150x CPLDs, accepting truth tables, EDIF and Boolean equations |
| `xc95fit` | Fitter for XC9500XL CPLDs: fits designs (cupl PLA or Yosys EDIF) and writes their fuse maps and a fit report with path delays, and a Verilog netlist with SDF delays for timing simulation; also writes fuse maps from device configurations |
| `max7fit` | Fitter for MAX 7000S, AE and B CPLDs (EPM7032S to EPM7256S, EPM7032AE to EPM7512B): fits the cupl PLA, writes the POF and a fit report, and reads the POF back to check it |
| `machfitr` | Fitter for MACH 1, 2, 3 and 4 and ispMACH 4000 CPLDs, from [OpenMACHXL](https://github.com/reinauer/OpenMachXL) |
| `cbld` | Lists the devices of a device library (`.dl`) and builds libraries |
| `backpin` | Writes the pins a fitter chose back into the `.pld` file |
| `cfitr` | Helper that runs an external fitter and records its exit status |
| `fusecraft` | IDE: editor, compile and simulate, device browser, waveform viewer and test-vector editor for `.si`/`.wo`/`.vcd` files, help (Qt 6) |

## Building

For native Windows binaries and MSVC build instructions, see
[Windows](doc/windows.md). The commands below are for Linux and macOS.

You need:

- CMake 3.16 or newer
- a C11 compiler
- a C++17 compiler, for `machfitr`
- Python 3, to compile the device library

For the GUI programs you also need Qt 6 (Widgets and PrintSupport; Qt Help is
optional).

`machfitr` is built from the OpenMACHXL submodule in `third_party/openmachxl`.
Clone with `git clone --recursive`, or run `git submodule update --init` in an
existing checkout. `-DFUSECRAFT_BUILD_MACHFITR=OFF` builds without it.

```sh
cmake -B build
cmake --build build -j
cmake --install build --prefix /usr/local
```

Without Qt, or with `-DFUSECRAFT_BUILD_GUI=OFF`, only the command-line tools
are built.

To install the dependencies:

```sh
brew install cmake qt python3                                  # macOS
sudo apt install build-essential cmake qt6-base-dev python3    # Debian, Ubuntu
sudo dnf install gcc gcc-c++ cmake qt6-qtbase-devel python3    # Fedora
```

### Device libraries

The build compiles the checked-in descriptions into `fusecraft.dl`, the default
library used by the compiler, simulator and device tools. Reusable hardware
families supply 453 native/PROM interfaces, and fitter families supply 334
external-fitter contracts. These cover all 787 selected catalog entries;
the default manifest rejects missing family descriptions. `cmake --install`
installs it under `<prefix>/share/fusecraft`; no library download is required.

FuseCraft's packages contain no WinCUPL files. `wincupl-extract-data` (in the
Linux and Windows archives too) downloads Microchip's WinCUPL 5.0a installer
and extracts its libraries, catalogs, macros and examples into
`share/fusecraft` of a checkout, where the regression tests that compare
against them find them. `cmake --install` and the macOS packaging scripts
take nothing from there. [share/fusecraft](doc/share-data.md) lists what the
packages do contain, where each file comes from, and what FuseCraft does with
the WinCUPL files when they are there.

The complete catalog sources remain in `devices/Atmel/` and `devices/cupl/`,
with hardware models in `devices/families/` and fitter contracts in
`devices/fitters/`. The latter describe the compiler's exchange with a fitter;
they do not supply additional fitting programs or physical fuse decoders.
`devices/eprom/`, `devices/cpld/` and `devices/pld/` add EPROM, CPLD and PLD
entries that the complete catalogs lack.
`devices/manifest.json` selects the default families. See the
[language reference](doc/device-language.md)
and [implementation notes](doc/device-implementation.md) for compilation,
validation and deliberate differences.

Next to `fusecraft.dl` the build writes `fusecraft.cat`, the device groups of the
GUI's device browser (Atmel, GAL, PAL, Altera, Xilinx, ...).
`tools/devcategories.py` works them out from the device names with a table
of naming rules, so a new device that follows its family's naming lands in
its group; the `devcategories` test fails for a name that no rule places.
The GUI reads WinCUPL's `Atmel.cat` only when `fusecraft.cat` is not there.

## Usage

For Verilog synthesis with Yosys and direct ATF150x fitting, see
[EDIF input](doc/edif.md).

For fuse-map inspection and equivalence checking, see
[JEDEC tools](doc/jed-tools.md). `jedcompare` proves that two fuse maps
behave the same, combinationally or with `--sequential` over all reachable
register states, and prints a counterexample trace when they do not.

Compile a design to a JEDEC file (`-j`), an absolute file for the simulator
(`-a`), a documentation file (`-x`) and a listing (`-l`), then simulate it:

```sh
cupl -jaxl counter.pld
csim -lw counter          # reads counter.si, writes counter.so and counter.wo
```

The device is named in the design (`Device g22v10;`) or on the command line
(`cupl -jxa g22v10 counter.pld`). Run `cupl` or `csim` without arguments
for the list of flags. The most common ones:

| Flag | Meaning |
|---|---|
| `-j` / `-a` / `-x` / `-l` | write `.jed` / `.abs` / `.doc` / `.lst` |
| `-m0` … `-m4` | minimization: none, quick (default), Quine-McCluskey, Presto, Espresso |
| `-kb`, `-kd` | choose polarity per output / apply DeMorgan to all outputs |
| `-s`, `-w` | simulate after compiling; also write the waveform file `.wo` |
| `-u lib.dl` | use this device library |
| `csim -j` | append the test vectors to the `.jed` file |
| `csim -f` | simulate the fuse map of the `.jed` file instead of the compiled design |

**Simulating a JEDEC file.** `csim -f` simulates the fuse map in
`name.jed` instead of the compiled design and needs no `.abs` file: for a
file read back from a part or written by another compiler. It decodes the
GAL, PAL, PLS, PEEL, ATF750/ATF2500, ATV5000 and ATF150x families.

```sh
csim -lf u12              # reads u12.jed and u12.si, writes u12.so and u12.wo
csim -lf g20v8lcc u12     # the same as this device (for a file that does not say it is a PLCC part)
```

[Simulating a JEDEC file](doc/help/sim-overview.html#jedec) (in the IDE:
Help > Contents, Simulator overview) lists the devices, how `csim` chooses the
device of a file, and what each decoder covers.

**ATF150x CPLDs.** For `f1502…`, `f1504…` and `f1508…` devices, `cupl`
writes a `.tt2` file and runs the fitter. The fitter writes the `.jed`,
`.fit` (report), `.pin` and `.io` files. A fitter can also be run on its
own:

```sh
fit1508 -i design.tt2 -CUPL -dev P1508C84 -str JTAG OFF
```

For combinational designs, [Boolean equation input](doc/eqn.md) accepts
`INORDER`, `OUTORDER` and equations such as `q = a * b + c`:

```sh
fit1504 -i design.eqn -ifmt EQN -device PLCC44 -tech ATF1504AS
```

The fitters include their default register and buffer mapping primitives.
An external `atmel.std` gate library is optional; an available library is
used in preference to the built-in primitives.

The fitters run in a legacy mode by default. With
`FUSECRAFT_FIT150X_MODE=extended` set in the environment they run in an
extended mode that knows more options and devices and writes a different
report. Let the fitter place pins with `Pin = name;` (no number); then
write its choice back into the design:

```sh
backpin f1508ispplcc84 design.pld
```

**MACH CPLDs.** For the MACH 1, 2, 3 and 4 devices (`mach110` … `mach465`)
and the ispMACH 4000 devices (`lc4032v-tq44` … `lc4512c-tq176`, see
[ispMACH 4000 entries](doc/device-implementation.md#ispmach-4000-entries)),
`cupl -j` writes a `.pla` file and runs `machfitr`, which writes the `.jed`
file and its reports. `machfitr` takes MACHFITR's command line, so it can
also be run on its own:

```sh
machfitr design.pla
```

**Device libraries.** To list the devices, show one device in detail, or
list the extensions a device takes:

```sh
cbld -t                      # devices of the default library
cbld -l g16v8                # architecture of one device
cbld -e g22v10               # valid extensions (.d, .oe, .ar, …)
```

The tools look for the device library in this order:

1. `-u file.dl`
2. the `LIBCUPL` environment variable (a `.dl` file)
3. the directory named by `FUSECRAFT_SHARE`
4. `../share/fusecraft` next to the program
5. the current directory and `share/fusecraft` below it
6. the install prefix's `share/fusecraft`, then `/usr/local/share/fusecraft` and
   `/usr/share/fusecraft`

Steps 3 to 6 look for `fusecraft.dl` only. WinCUPL's `Atmel.dl` and
`cupl.dl` are not part of FuseCraft; to use one, name it with `-u` or
`LIBCUPL` (a directory given there may hold `Atmel.dl` or `cupl.dl`
instead of `fusecraft.dl`).

**New designs.** `cupl --new-design spec` writes the starting source of
a design, as the IDE's File > New Project does, from a spec of `key=value`
lines (header fields, `language=cupl|verilog|vhdl|abel|palasm`, and one
`input=`, `output=` or `pinnode=` line per pin: `number;name;active-low;description`,
where the number `*` takes the dialog's default pin of the device).
`--output-dir dir` writes the files (and the `.pins` constraints of a
Verilog or VHDL design) instead of printing the source;
`cupl --new-simulation spec` writes a `.si` template, and
`cupl --new-simulation --from-pld design.pld` the template File > New
Simulation proposes for a design (`--print spec` lists its signals as
`signal=pin;name;active-low;role;include` lines, which `--new-simulation`
reads back). FuseCraft Web's New Project and New Simulation dialogs run these
generators too. See
[Compiler options](doc/help/compiler-options.html#new-design).

```sh
printf 'name=gates\ndevice=g22v10\nlanguage=vhdl\ninput=*;a;0\ninput=*;b;0\noutput=*;y;0\n' > gates.spec
cupl --new-design gates.spec --output-dir .   # writes gates.vhd and gates.pins
```

**GUI.** Open designs with `fusecraft [file.pld …]`; a `.wo` file given to
`fusecraft` opens in its waveform editor, and **Run > Waveform Editor** (F12)
or **File > Open Waveforms** show the test vectors of a `.si` file as
waveforms. (The waveform editor was the separate program `linsim` before;
its settings are taken over the first time `fusecraft` starts.) The help pages (Help >
Contents) describe the CUPL language, the simulator, the devices and every
option. Their sources are in `doc/help`.

## Renamed from LinCUPL

FuseCraft 3.0 is the release after LinCUPL 2.1. What changed:

- The application is `fusecraft` (`FuseCraft.app` on macOS); there is no
  `lincupl` command any more. The command-line tools keep their names.
- Data is installed in `share/fusecraft` instead of `share/lincupl`.
  The tools and the GUI do not look in `share/lincupl` any more, nor for
  the files under their LinCUPL names (`lincupl.dl`, `lincupl.cat`, the
  help's `lincupl.qch`). A saved library choice that names a `lincupl.dl`
  becomes the `fusecraft.dl` beside it, else the library that comes with
  FuseCraft.
- Environment variables are called `FUSECRAFT_*` (for example
  `FUSECRAFT_SHARE` instead of `LINCUPL_SHARE`); the `LINCUPL_*` names are
  not read any more. CMake options are called `FUSECRAFT_*` now.
- Settings move from `LinCUPL` to `FuseCraft` (for example
  `~/.config/FuseCraft` on Linux, `HKCU\Software\FuseCraft` on Windows,
  `~/Library/Preferences/com.fusecraft.FuseCraft.plist` on macOS).
  The first start copies the LinCUPL settings and leaves the old ones in
  place.
- Release files are called `fusecraft-v<version>-*`. Projects saved in the
  browser by WebCUPL stay where they are in FuseCraft Web.
- The Verilog netlists of the fitters take the macros `FUSECRAFT_SDF_ANNOTATE`
  and `FUSECRAFT_TIMING_CHECKS` (`LINCUPL_*` before); a timing check prints
  `FUSECRAFT_TIMING_VIOLATION`, and the preload tasks are `fusecraft$preload_begin`,
  `fusecraft$preload` and `fusecraft$preload_end`. The shared checks are in
  `share/fusecraft/verilog/fusecraft_timing_checks.v`.
- The property that `cupl` reads itself is `PROPERTY FUSECRAFT { xor_form = ...; }`.
  `PROPERTY LINCUPL` is now an ordinary vendor property, which `cupl` ignores.
- Device catalogs (`manifest.json` beside `.dev` files) name their format
  `fusecraft-device-catalog-1` or `fusecraft-device-catalog-set-<n>`; the
  `lincupl-device-catalog-*` names of LinCUPL are refused.
- A checkout whose WinCUPL files were extracted before 3.0 has them in
  `share/lincupl`; rename that folder to `share/fusecraft`, or run
  `wincupl-extract-data` again.

## Development

```text
src/cupl/      compiler: preprocessor, parser, expansion, minimizer, fuse map and output files
src/sim/       simulator
tests/         csim_jed.py: `csim -f` against the simulation of the compiled design (run by `ctest`)
src/fit150x/   ATF1502/1504/1508 fitters
src/xc95fit/   XC9500XL fitter: device tables, mapping, placement
src/max7fit/   MAX 7000S fitter: cell settings, placement, routing, POF writer
src/lc4k/      ispMACH 4000 device tables and the configuration text of jedinspect and jededit
src/tools/     cbld, backpin, cfitr
src/jed2svf/   jed2svf: SVF and XSVF programming files, and their playback
src/shared/    code used by several programs (library files, paths, checksums)
src/gui/       fusecraft, its waveform editor (src/gui/waveform) and their shared code
doc/help/      help pages and the example designs they show
third_party/espresso/  Berkeley Espresso 2.5.1 (minimization level -m4)
third_party/openmachxl/  OpenMACHXL, for machfitr (git submodule)
third_party/prjcombine/  XC9500, XC9500XL and CoolRunner-II device databases
third_party/prjbureau/   origin and licence of the ATF150x programming documentation jed2svf follows
third_party/re4k/        origin and licence of the ispMACH 4000 fuse maps the device tables are generated from
```

## Trademarks

FuseCraft is an independent project. It is not affiliated with, endorsed by, or
sponsored by Microchip Technology Inc., Atmel Corporation or Logical Devices,
Inc. CUPL, WinCUPL, ATF and Atmel are trademarks or registered trademarks of
their respective owners. They are used here only to say which file formats and
devices FuseCraft works with.

## License

BSD 2-Clause; see [LICENSE](LICENSE). Berkeley Espresso in
`third_party/espresso` has its own license
(`third_party/espresso/COPYRIGHT`). OpenMACHXL in `third_party/openmachxl`
is under its own BSD 2-Clause license (`third_party/openmachxl/LICENSE`).
The XC9500, XC9500XL and CoolRunner-II device tables are generated from
the Project Combine databases in `third_party/prjcombine`, which is under the
0BSD license (`third_party/prjcombine/LICENSE-0BSD.txt`); the XC9500XL and
XC9500 programming of `jed2svf` follows its documentation.
The ATF150x programming of `jed2svf` follows the documentation of Project
Bureau, which is under the 0BSD license
(`third_party/prjbureau/LICENSE-0BSD.txt`).
The ispMACH 4000 device tables in `src/lc4k/lc4k_tables.c` are generated,
for the LC4032, LC4064 and LC4128 dies, from the fuse maps of RE4k, which
is under the MIT license (`third_party/re4k/LICENSE-MIT.txt`).
Installations and packages carry these notices in `share/fusecraft/licenses`
(also in `licenses` at the top of the Linux and Windows archives; the Mac
app in `Contents/Resources`), and the About dialog of FuseCraft lists
every third-party component of the build, with links to its
license and, for the bundled Yosys, Icarus Verilog and GHDL, to its source.
The device libraries and example designs
from the download are not covered by this license. They stay under their
owner's terms.
