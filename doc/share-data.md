# share/lincupl: what is in it and where it comes from

`cmake --install` and the packages (Linux and Windows archives, the macOS
disk image and command-line package) put LinCUPL's data files in
`<prefix>/share/lincupl` (`LinCUPL.app/Contents/Resources/share/lincupl`
on macOS). Every file there is LinCUPL's own or comes from a third-party
project under that project's licence. None of them comes from WinCUPL.
`tests/package_contents.py` (ctest `package_contents`) installs the build
into a temporary prefix and checks it, and the packaging steps check their
archives the same way with `tools/vendor_data.py`.

Run from the build tree, LinCUPL and LinSim also look in the source tree:
for the self-test designs in `tests/gui_designs/` and for the tools and
data of a `build/` directory there. They read its path from
`lincupl.source-tree` and `linsim.source-tree`, which the build writes
beside them. The path is not compiled into the programs, and the files are
neither installed nor packaged, so an installed or packaged LinCUPL or
LinSim never looks in the source tree of the machine that built it.
The other programs do not hold it either: espresso's `fail()` prints
`__FILE__`, and GCC and Clang builds without debug information (Release,
MinSizeRel) compile with `-ffile-prefix-map`, which records the source and
build trees as `.`. MSVC has no such option, so on Windows `cupl`, `xc95fit`,
`max7fit` and `machfitr` still hold the path of the source tree.
`tests/package_contents.py` (in Release builds) and `tests/macos_package.py`
check that no installed program holds that path.

| Path | Comes from | Used by |
| --- | --- | --- |
| `lincupl.dl` | Compiled at build time from `devices/` by `tools/devcompile.py` | cupl, csim, cbld, backpin and the device tools (default library); LinCUPL and LinSim |
| `lincupl.cat` | Generated at build time from the device library by `tools/devcategories.py` | The device browser of LinCUPL (maker and family groups) |
| `verilog/atf150x_cells.v`, `verilog/xc95xl_cells.v`, `verilog/lincupl_timing_checks.v` | LinCUPL (`src/fit150x/`, `src/xc95fit/`, `src/shared/`) | Simulation of the Verilog netlists the fitters write (`-str Verilog_sim`); the timing tests |
| `verilog/lc4k_cells.v` | OpenMACHXL (`third_party/openmachxl`, BSD 2-Clause) | Simulation of machfitr's ispMACH 4000 netlists |
| `help/` | LinCUPL (`doc/help/`) | Help in LinCUPL and LinSim |
| `help/examples/` | LinCUPL (`doc/help/examples/`) | The designs the help pages quote; LinCUPL's Open dialogs start there |
| `iverilog/`, `yosys/`, `ghdl/` (in the packages that bundle these tools) | Icarus Verilog, Yosys and GHDL, built by `tools/build_*_native.py`; their sources and licences come with them | Verilog and VHDL input, timing simulation |

The error message catalog behind **Help > Error Messages** and the
explanations in the Diagnostics list are part of the LinCUPL program
(`src/gui/lincupl/error_catalog.txt`), not a file in `share/lincupl`.
`tests/error_catalog.py` checks that it explains every message the tools
print.

## WinCUPL files

`wincupl-extract-data` downloads Microchip's WinCUPL 5.0a installer and
extracts files from it into `share/lincupl` of a source checkout. LinCUPL
works without them; the packages do not contain them. They are there for
comparison with WinCUPL, and some can be used by choice:

| File | What LinCUPL does with it |
| --- | --- |
| `Atmel.dl`, `cupl.dl` | WinCUPL's device libraries. The regression tests compare `lincupl.dl` and the compiler's output against them. Use one with `-u` or `LIBCUPL`, or choose it in **Options > Environment & Tool Paths**; the default search no longer finds them. |
| `Atmel.cat` | WinCUPL's device categories. Not used while `lincupl.cat` is there; the device browser falls back to it only if `lincupl.cat` is missing. |
| `CuplErr.txt` | WinCUPL's error message catalog. Not used; LinCUPL has its own. `tests/error_catalog.py --compare` checks that LinCUPL's does not copy it. |
| `Examples/Atmel/` | WinCUPL's example designs. `tests/csim_jed.py` compares csim with them when they are present. The self-tests of LinCUPL and LinSim use LinCUPL's own designs in `tests/gui_designs/`. |
| `Fitters/atmel.std` | The gate library of Atmel's ATF150x fitters. fit150x has its own built-in library and uses this one only where it is present; `tests/fit150x_builtin.py` compares the two. |
| `FIT1500.M`, `TTL.M`, `Macro/` | WinCUPL's macro files, for designs written for WinCUPL that include them: `$INCLUDE` finds them in `share/lincupl` and `share/lincupl/Macro`, and **Insert Macro** lists `Macro/`. |
| `Fitters/FIT1500.MAC` | Not used. |
| `DECLARE.DEF`, `Devices.ref` | Not used. cupl reads a `declare.def` from the design's directory only. |
