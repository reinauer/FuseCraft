# Verilog designs

FuseCraft accepts `.v` and `.sv` sources alongside CUPL designs. Yosys
synthesizes the source into gates and registers; FuseCraft then maps those
functions through its device library and existing compiler and fitters.
Small PALs and GALs use the same compilation path as their CUPL equations.
Language support follows the synthesizable subset accepted by Yosys's
built-in Verilog frontend.

[VHDL projects](vhdl.md) use the same device mapper and pin constraints,
with GHDL handling VHDL analysis and synthesis.

## Start a project

In FuseCraft, **File > New Project** with the language **Verilog** writes
a module with a port for each pin of the dialog, its pin constraints and
its project settings for the chosen device. For an existing source, use
**Verilog Project** in FuseCraft, or **Verilog settings** in FuseCraft Web, to
choose the top module, target device, source files and pin constraints.
The settings are saved beside the primary source as `<name>.rtl.json`.
Include directories and preprocessor definitions are optional. Paths in
these settings are relative to the primary source's folder.

Every top-level port bit needs a physical package pin. A `.pins` file
contains one assignment per line; bus names use their Verilog indices:

```text
clk : 1
reset : 2
count[0] : 23
count[1] : 22
count[2] : 21
count[3] : 20
```

Use the device mnemonic for the actual package. For example, `g22v10`
uses DIP24 pin numbering, while `g22v10lcc` uses PLCC28 pin numbering.
Power, ground and unconnected package pins cannot be assigned to signals.

The example [verilog_counter.v](help/examples/verilog_counter.v) includes
matching [pin constraints](help/examples/verilog_counter.pins),
[project settings](help/examples/verilog_counter.rtl.json) and
[simulation vectors](help/examples/verilog_counter.si). Copy these four
files to a writable project folder before compiling.

## Command line

The desktop compiler uses Icarus to preprocess sources and Yosys to
synthesize them. It finds the bundled tools or searches `PATH`.
Use `--yosys /path/to/yosys` to select another synthesis installation;
`FUSECRAFT_IVERILOG` selects a different Icarus installation by its executable;
`FUSECRAFT_IVLPP` can select its preprocessor directly for a custom layout. Compile the
example with the installed device library:

```sh
cupl -ja --top counter --pins verilog_counter.pins g22v10 verilog_counter.v
csim -fl g22v10 verilog_counter
```

`-j` generates JEDEC and `-a` generates the compiler's simulation data.
The second command independently simulates the JEDEC fuse map. Its `.si`
vectors name physical pins such as `P23`; this also works without the
original source or `.abs` file.

Additional inputs use repeatable options:

```sh
cupl -j --top counter --source helpers.v --include include \
    --define WIDTH=4 --pins counter.pins g22v10 counter.v
```

The command-line options select project settings directly; the desktop
and browser interfaces read `.rtl.json` and supply those options. Use
`--edif design.edf` with a `.v` or `.sv` source argument to import an
already synthesized gate netlist instead of invoking Yosys.

Compilation also produces `<name>.synth`, the generated CUPL equations,
and `<name>.rtlmap`, the original signal names, generated identifiers and
pin assignments. These files help explain fitting errors and connect the
editor's pin and waveform views. Edit the Verilog and constraints, then
recompile, rather than editing the generated equations.

## Device support

| Devices | Register and pin behavior |
| --- | --- |
| GAL22V10 and PAL22V10, DIP24 and PLCC28 | Rising-edge package clock; per-output enable; shared asynchronous clear. |
| GAL16V8 and GAL20V8, including supported mode and package variants | Rising-edge package clock; registered outputs share the active-low package output enable. Asynchronous reset is unavailable; synchronous reset and enable become data logic. |
| PAL10L8/H8, PAL12L6/H6, PAL14L4/H4, PAL16L2/H2 and the corresponding selectable-polarity PAL interfaces | Combinational equations only. |
| ATF1502, ATF1504 and ATF1508 package interfaces | Existing ATF fitter, local clock/reset/preset controls and buried registers. |
| XC9536XL, XC9572XL, XC95144XL and XC95288XL package interfaces | Existing XC9500XL fitter, local clock/reset/preset controls and buried registers. |
| ispMACH 4000 (LC4032 to LC4512 and LA4032 to LA4128) package interfaces | machfitr, local clock/reset/preset controls and buried registers. |

Other architectures, including ATF750C and ATF2500, currently report that
they have no supported RTL mapping.

A GAL16V8, GAL20V8, GAL22V10, PAL22V10 or small combinational PAL fuse
map can be turned back into a Verilog or VHDL project for these
devices: `jedsim --project DIR --format=verilog design.jed` (or
`--format=vhdl`) writes the source, its `.pins` file and test vectors,
and `--validate` compiles them with `cupl --top` and proves the new map
equivalent to the original. jedsim refuses maps of other devices, and
maps with a combinational loop such as a latch of gates, with the
reason; see "Recovering an editable project" in
[jed-tools.md](jed-tools.md#verilog-and-vhdl). A matching JEDEC decoder or CUPL
device description alone does not establish a Verilog register mapping.

The native mapper checks its generated device capabilities against the
active library. It rejects a changed clock, pin or control layout rather
than applying the shipped model to different hardware.

## Fitting constraints

Combinational intermediates expand into Boolean equations; each wire in
the Verilog does not consume another output pin. Registers require real
storage resources. On GAL22V10 an internal register uses an otherwise
free output macrocell with that pin disabled. An output that is the
complement of a register (`assign q_n = ~q;`) gets that register in its
own macrocell with an active-low pin, so it takes no second macrocell;
the register keeps its reset and power-up level. On V8 devices the mapper
reports internal registers as reserved, driven output pins because the
global enable cannot disable them individually. CPLD fitters allocate
buried registers without assigning them package pins.

For V8 registered designs whose outputs are always enabled, tie the
package output-enable pin low. This is pin 11 on GAL16V8 DIP20, pin 13 on
GAL20V8 DIP24 and pin 16 on GAL20V8 PLCC28. If Verilog controls the
registered outputs' enable, it must use this same active-low pin for all
of them. The clock must similarly resolve to the device's fixed clock
pin. The fitter reports product-term or register exhaustion when the
selected device cannot hold the design.

GAL22V10's asynchronous clear affects every register. All registers must
therefore share that clear; mixing resettable and non-resettable registers
would change the design and is rejected. Synchronous reset and clock
enable are implemented in the D-input equations, with the priority
specified by the Verilog.

The supported input is synthesizable logic with concrete binary values.
Initial-state declarations, unresolved `X` or `Z`, inferred latches,
multiple drivers and combinational cycles are rejected. Output tristates
are supported through the device's enable controls. Reading a
bidirectional combinational port reads the package pad; registered
bidirectional pad feedback is not yet supported. An ordinary register's
Q feedback remains available when its output driver is disabled.

Simulation and timing analysis remain separate from fitting: producing a
JEDEC file establishes that the logic fits, not that it meets a board's
timing requirements. Use the existing Waveforms and Timing views to
inspect the compiled design and the fitter's available timing data.
