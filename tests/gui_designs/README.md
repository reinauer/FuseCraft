# Designs for the GUI self-tests

FuseCraft's own designs and test vectors, written for the self-test of the
GUI and its waveform editor (`fusecraft --self-test`). Each `.PLD`
compiles with FuseCraft's `cupl`, and each `.SI` simulates with `csim` with
no errors.

The self-tests look for this directory in `$FUSECRAFT_SELFTEST_DESIGNS`, and
otherwise in `tests/gui_designs` of the source tree the GUI was built from.

| Design   | Device      | What the self-tests use it for |
|----------|-------------|--------------------------------|
| COUNT10  | g16v8a      | Decade up/down counter: `%n` spacing, an active-low column, a range bus, `C` clocks, `Z` outputs, vector comments; editing, re-simulation, the decoded `.abs`, projects |
| BARREL22 | g22v10      | Barrel rotator: fields from the `.PLD`, quoted hex inputs and outputs |
| LOOKUP   | g16v8a      | `TABLE` lookups |
| ADDER    | g16v8a      | `FUNCTION` with an out-parameter; `*` outputs filled in by the simulator |
| GATES    | g16v8a      | `$MSG`, "Order:" and "Vectors:" inside comments |
| XORCOM   | g16v8a      | An `ORDER:` over several lines with comments |
| ROULETTE | f1504plcc44 | An active-low range `!L0..L19` |
| CNT10    | f1502plcc44 | 985 vectors, CR LF line ends |
| Join2500 | v2500c      | Two `ORDER:`/`VECTORS:` sections, Ctrl-Z at the end of the file |
| JKTEST   | f1504plcc44 | Four numbered pins for Float All Pins and Assign Pins |

`CNT10.SI` keeps CR LF line ends and `Join2500.si` keeps its Ctrl-Z
(see `.gitattributes`). The self-tests check names, vector counts and
the vectors of these files. If you change a file, run both self-tests.
