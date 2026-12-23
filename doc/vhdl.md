# VHDL designs

FuseCraft accepts synthesizable VHDL-1993 and VHDL-2008 in `.vhd` and
`.vhdl` files. GHDL analyzes and synthesizes the design; Yosys reduces
the resulting logic to gates and registers for FuseCraft's existing device
mapper. PALs and GALs use the same compiler as CUPL equations. ATF150x
and XC9500XL designs use their existing fitters.

## Start a project

Choose the language **VHDL** in FuseCraft's **File > New Project** to get
an entity with a port for each pin, its pin constraints and its project
settings for the chosen device, or open an existing source and use
**VHDL Project** in FuseCraft or **VHDL settings** in FuseCraft Web. Select the
top entity, device and pin file. The architecture is optional; set it
when an entity has multiple implementations.

The example [vhdl_counter.vhd](help/examples/vhdl_counter.vhd) includes
[pin assignments](help/examples/vhdl_counter.pins),
[project settings](help/examples/vhdl_counter.rtl.json) and
[simulation vectors](help/examples/vhdl_counter.si). Copy all four files
into a writable project folder, compile, then simulate.

Every top-level port bit needs a physical package pin. Pin names are
case-insensitive and use the VHDL array indices in square brackets:

```text
clk : 1
reset : 2
count[0] : 23
count[1] : 22
count[2] : 21
count[3] : 20
```

An array declared `data(7 to 9)` has pins `data[7]`, `data[8]` and
`data[9]`. A one-element array `data(7 downto 7)` still uses `data[7]`;
a scalar `data` uses `data`. Generic-dependent bounds are resolved for
the selected generic values before checking the assignments.

## Project settings

Settings are stored beside the primary source as `<name>.rtl.json`:

```json
{
  "top": "counter",
  "architecture": "rtl",
  "device": "g22v10",
  "sources": ["helpers.vhd", "counter.vhd"],
  "pinFile": "counter.pins",
  "vhdlStandard": "08",
  "workLibrary": "work",
  "generics": {"WIDTH": "4"},
  "librarySources": [{"library": "common", "path": "support/types.vhd"}]
}
```

Paths are relative to the primary source's folder. Dependency library
files are analyzed first, in listed order. Additional source files are
then analyzed into the work library, followed by the primary source.
Put packages before units which use them. The standard and IEEE
libraries are supplied by the synthesis runtime.

Generic values are stored as strings and passed unchanged to GHDL.
Integer and boolean generics can select widths and implementations. VHDL names are
case-insensitive; specifying both `WIDTH` and `width` is an error.
The default language standard is `08`; use `93` for VHDL-1993.

## Command line

Compile and simulate the example using the installed device library:

```sh
cupl -ja --top vhdl_counter --architecture rtl \
    --pins vhdl_counter.pins g22v10 vhdl_counter.vhd
csim -fl g22v10 vhdl_counter
```

The compiler accepts the same settings directly as arguments. It does
not read `.rtl.json`; the desktop and browser interfaces read that file
and supply the arguments.

```sh
cupl -ja --top counter --architecture rtl --vhdl-standard 08 \
    --work-library design --library-source common=support/types.vhd \
    --source helpers.vhd --generic WIDTH=4 \
    --pins counter.pins g22v10 counter.vhd
```

The compiler locates the bundled GHDL synthesis runtime. `--ghdl PATH`
or `FUSECRAFT_GHDL` selects another compatible build. FuseCraft's GHDL build
includes a port-metadata adapter to retain original array bounds;
an unmodified GHDL executable does not implement that interface.
`--yosys PATH` selects a different Yosys installation.

`--edif design.edf` with a VHDL source argument imports an already
synthesized netlist. Generated `.synth` equations and `.rtlmap` signal
maps connect the results to the pin diagram, waveforms and diagnostics.
Edit the VHDL source and pin constraints, then recompile.

## Supported designs

The [device and register constraints](verilog.md#device-support) are the
same as for Verilog. This includes small combinational PALs, GAL16V8,
GAL20V8, GAL22V10, ATF150x and XC9500XL. Other architectures report an
unsupported RTL mapping. Synthesis cannot add registers, product terms
or control signals which the selected device does not have.

Top-level ports may be logic or bit scalars, or one-dimensional arrays
of those values, including `unsigned` and `signed`. Record ports,
multidimensional ports and identifiers outside the ASCII basic-identifier
syntax are rejected. Initial
register values, inferred latches, unresolved logic and unsupported
register controls are also rejected. Use explicit reset logic and
simulation vectors to establish and check state.

`jedsim --project DIR --format=vhdl design.jed` turns a GAL16V8,
GAL20V8, GAL22V10, PAL22V10 or small combinational PAL fuse map back
into a VHDL project for these devices, with its `.pins` file and test
vectors; `--validate` compiles it with `cupl --top` and proves the new
map equivalent to the original. Maps of other devices, and maps with a
combinational loop such as a latch of gates, are refused with the
reason ([jed-tools.md](jed-tools.md#verilog-and-vhdl)).

VHDL and Verilog sources cannot share a project hierarchy. Simulation
uses FuseCraft's vectors or the fitted netlist's timing simulation; the
compile workflow does not run VHDL testbenches itself.

## Run VHDL testbenches

The bundled GHDL also simulates, so a VHDL testbench runs without
installing anything else. It is in `share/fusecraft/ghdl/bin` of the Linux
and Windows packages and in `FuseCraft.app/Contents/Resources/share/fusecraft/ghdl/bin`
on macOS:

```sh
ghdl -a --std=08 counter.vhd counter_tb.vhd
ghdl --elab-run --std=08 counter_tb --stop-time=1us --assert-level=error
```

`-e` and `-r` elaborate and run separately, and `-gNAME=VALUE` overrides
a top-level generic. Reports, assertions and `std.textio` output work as
usual; with `--assert-level=error` a failed check ends the run with a
nonzero exit status. The simulator interprets the design instead of
compiling it, on every platform, so it needs no compiler, linker or
executable memory; it is slower than a GHDL built with the LLVM or GCC
back end. It does not load VPI plug-ins.

### Waveforms

`--vcd=FILE` after the top-level unit records every signal and port of
the design and of its packages in a value change dump:

```sh
ghdl --elab-run --std=08 counter_tb --stop-time=1us --vcd=counter_tb.vcd
```

FuseCraft's waveform editor (**File > Import VCD Recording**), its timing view
(**Open VCD…**) and GTKWave open the file. Its scopes are the entity,
instance and block labels, `label(i)` for each `for ... generate`
iteration, and one scope per package. The time unit is the simulation's
time resolution, femtoseconds by default. The file uses the four states
of IEEE 1364 VCD:

| VHDL type | VCD variable |
| --- | --- |
| `bit`, `boolean` | `reg 1`: `0`, `1` |
| `std_ulogic` | `reg 1`: `0`, `1`, `z`, and `x` for `U`, `X`, `W` and `-`; `L` is `0`, `H` is `1` |
| `bit_vector`, `std_ulogic_vector`, `unsigned`, `signed` | `reg N` named `name [left:right]` |
| other enumeration | `reg N`: the literal's position in binary |
| integer, physical | `integer 32` or `integer 64`, in two's complement; `time` in femtoseconds |
| `real` | `real 64` |

Records and arrays of other element types are recorded element by
element, as `name.element` and `name(index)`. An `out` port shows its
driving value. A port that is the same signal as its actual shares the
actual's identifier code. GHW and FST files are not written; see
`packaging/ghdl/README.md` for why.

## Build the synthesis runtime

For a source build, prepare the runtime and configure its prefix:

```sh
python3 tools/build_ghdl_native.py --jobs 4
cmake -S . -B build -DFUSECRAFT_GHDL_PREFIX="$PWD/build/ghdl-native/install" \
    -DFUSECRAFT_YOSYS_PREFIX="$PWD/build/yosys-native/install"
```

Yosys must also be built or installed; see [Verilog designs](verilog.md).
On Linux, install GNAT, GCC, Make and Patch first. On macOS the script
downloads pinned GNAT toolchains and builds a universal helper targeting
macOS 13. Use `--macos-architectures arm64` for an Apple Silicon-only
development build. Python must support `tarfile.data_filter`.

The runtime is relocated and tested before installation. The CMake install
step carries it under `share/fusecraft/ghdl`, together with its license texts,
source archive, adapters and build recipes. GHDL remains a separate program;
FuseCraft does not link its GUI or compiler against a GHDL library.
