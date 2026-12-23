# PALASM designs

`cupl` compiles PALASM designs (`.pds`) for PAL and GAL devices. It
translates the design into CUPL source, `<design>.cupl` next to the
`.pds` file, and compiles that with the usual compiler phases, so the
JEDEC file, the `.doc`, `.abs` and `.sim` files and the simulator work as
they do for a `.pld` design. The IDE and FuseCraft Web open and compile `.pds`
files like `.pld` files; the IDE's **File > New Project** also writes a
new `.pds` design for a device and its pins.

```sh
cupl -ja decoder.pds            # the device is the one of the CHIP line
cupl -ja g16v8 decoder.pds      # or the device on the command line
```

The outputs are named after the source file (`decoder.jed`); the name on
the `CHIP` line is not used for file names.

## Why CUPL source

The translation writes CUPL source rather than the compiler's internal
form, as the Verilog, VHDL and EDIF inputs do. The CUPL parser then checks
the design against the device as for any `.pld` file, so every message,
output file and tool (csim, the fitters, jedsim, the timing reports)
behaves the same, and the `.cupl` file shows what was compiled.

## A design

```text
TITLE    Address decoder
PATTERN  DEC01
REVISION A
AUTHOR   J. Smith
COMPANY  Example
DATE     12/14/86

CHIP DECODE PAL16L8

; the pin list: one name per pin, in pin order
A15 A14 A13 A12 /AS RW NC NC NC GND
NC /ROM /RAM /IO NC NC NC NC NC VCC

EQUATIONS

ROM = A15 * A14 * AS
RAM = /A15 * AS
IO  = A15 * /A14 * AS
IO.TRST = RW
```

The header lines become the CUPL header (`PATTERN` is the part number,
`AUTHOR` the designer); `TITLE` is kept as a comment. A colon after a
header keyword (`TITLE:`) is accepted.

## Pins

The pins follow the `CHIP` line either as a pin list, one name for each
pin in pin order (`NC` for an unused pin, `GND` and `VCC` for the supply
pins), or as declarations:

```text
PIN  1 CLK
PIN  2 /RESET
PIN 19 Q0   REGISTERED
PIN 18 /Q1  REGISTERED
PIN 17 Y    COMBINATORIAL
PIN 10 GND
```

An output is registered when its equation uses `:=` or its declaration
says `REGISTERED` (or `REG`), and on pins that are always registered (the
outputs of a PAL16R8) also with `=`. `COMBINATORIAL` (or `COMB`) keeps
`=` combinational where the device can bypass the register, as on the
P32R16 banks; `LATCHED` is informational. A pin list may leave out the
two supply pins. Names after the last pin of the package in a pin list,
and `NODE n name` declarations, name buried nodes of the device. A pin
that no equation names is left out of the CUPL source as a comment, so
that it does not keep the compiler from a device mode without that
input.

A declaration may name several pins at once, as a vector. The pin numbers
and the indices are lists of numbers and ranges, in either direction,
and a slash makes every bit active low:

```text
PIN 2..9      D[7..0]           ; pin 2 is D[7], pin 9 is D[0]
PIN 17,16,14  S[2..0]
PIN 19..12    /Q[0..7]  REGISTERED
PIN 3         A[4]              ; one bit of a vector
```

A bit `D[7]` is `D7` in the CUPL source (`D7_` when another signal is
already called `D7`).

Names are not case sensitive. A name that is a CUPL keyword (`NAME`,
`DATE`, `NODE`, ...) gets a trailing underscore in the CUPL source, with
a warning.

## Polarity

A slash in front of a name in the pin list or a `PIN` declaration says
that the pin is active low: the signal is true when the pin is low. A
slash on the left side of an equation complements the equation. An
output whose two slashes agree is active high:

| Pin | Equation | Pin level |
| --- | --- | --- |
| `Y` | `Y = A * B` | high when `A * B` |
| `/Y` | `Y = A * B` | low when `A * B` |
| `Y` | `/Y = A * B` | low when `A * B` |
| `/Y` | `/Y = A * B` | high when `A * B` |

This is how CUPL reads `PIN 19 = !Y;` and `!Y = A & B;`, so the CUPL
source keeps every slash as a `!`. On a device whose outputs have a fixed
polarity (PAL16L8, PAL16R8) the compiler applies DeMorgan's theorem when
the equation and the output polarity disagree, as it does for CUPL
designs. Signals used in expressions are always the true signals: `AS`
in the example is true when pin 5 is low.

A registered output keeps the slash too: `/Q := A * B` becomes
`!Q.d = A & B;`, and the register holds `A * B`. The registers of a
22V10 or a GAL power up and reset to 0, so such a signal is true after
power-up and reset, whatever the polarity of its pin.

## Equations

| PALASM | CUPL | Meaning |
| --- | --- | --- |
| `Y = expr` | `Y = expr;` | combinational output |
| `Q := expr` | `Q.d = expr;` | registered output |
| `Y.TRST = expr` | `Y.oe = expr;` | output enable |
| `Q.CLKF = expr` | `Q.ck = expr;` | clock, for devices with a clock term |
| `Q.RSTF = expr` | `Q.ar = expr;` | reset (`.sr` where the reset is synchronous) |
| `Q.SETF = expr` | `Q.ap = expr;` | preset (`.sp` where the preset is synchronous, as on the 22V10) |
| `GLOBAL.RSTF = expr` | `Q.ar = expr;` for every register | the shared reset (and `.SETF` preset) of a 22V10 |

`GLOBAL` is declared as the name after the last pin of a pin list, or as
a node (`NODE 1 GLOBAL`).

The operators are `/` (NOT), `*` (AND), `+` (OR), `:+:` (XOR) and `:*:`
(XNOR), in this order of precedence: `A + B :+: C` is `(A + B) :+: C`, the
form the PAL20X devices use. `VCC`, `GND`, `#b0` and `#b1` are constants.
An equation may continue over several lines; a `;` starts a comment.
`MINIMIZE_ON` and `MINIMIZE_OFF` are accepted and change nothing: every
equation is minimized. A slash on a functional equation (`/Q.CLKF`)
repeats the polarity of the output and does not complement the clock,
enable, reset or preset.

An output that is always registered (the PAL16R8 outputs) or that has a
`.CLKF` equation is registered also when its equation is written with
`=`.

### Vectors

Wherever an equation names a signal it may name bits of a vector:
`D[3..0]`, `D[7,5,1]`, `D[2]`. Operators work bit by bit; a single signal
or a number goes with a vector of any width. A number's bits are taken
from the right, so `D[3..0] = #b0101` puts 1 on `D[2]` and `D[0]`. An
equation for a vector is one equation per bit:

```text
Q[3..0]      := D[3..0] :+: Q[3..0]
Q[3..0].TRST  = OE
```

### STRING

`STRING name 'text'` declares a text that stands for `name` wherever the
name appears in the equations, before they are read:

```text
STRING SELECT 'A15 * /A14 * AS'
...
ROM = SELECT * RW
```

### IF and CASE

`IF`, `CASE` and `BEGIN ... END` choose equations by conditions. An
output may have an equation in several branches; the branches become one
equation, the OR of each branch condition with its expression. A branch
that does not mention an output leaves it false (for a registered
output: loads 0).

```text
IF (EN) THEN Y = A
ELSE BEGIN
    Y = B
    Z = C
END

CASE (S[1..0])
BEGIN
    0:         W = A
    1, 2:      W = B
    #b11:      W = C
END

IF (CNT[1..0] = 3) THEN DONE = VCC
IF (CNT[1..0] /= 3) THEN BUSY = VCC
```

A condition is a signal, an expression of one bit, or a comparison with
`=` or `/=`. A `CASE` value is a number, a list of numbers or a range
(`4..7`); `OTHERWISE` stands for the values not listed. The selector of
`CASE` may join several signals and vectors: `CASE (A, B[1..0])`. The
equations of one output in different branches use the same operator
(`=` or `:=`) and the same polarity.

A `.CLKF` equation that names the dedicated clock pin of the device and a
`.TRST` equation of a registered output that names its dedicated enable
pin (pin 11 of a PAL16R8 or GAL16V8, pin 13 of a PAL20R8) describe what
the device does anyway and are left out of the CUPL source. A `.TRST`
equation for an output without an enable term is left out with a warning.

## STATE

A `STATE` segment describes a Moore or a Mealy machine. It comes after
the `EQUATIONS` (or in their place), and a `CONDITIONS` section names
the conditions its transitions use:

```text
STATE
MOORE_MACHINE
START_UP := POWER_UP -> IDLE
DEFAULT_BRANCH HOLD_STATE

IDLE = /Q1 * /Q0                ; state assignments
RUN  = /Q1 *  Q0
WAIT =  Q1 * /Q0

IDLE := START -> RUN            ; transitions
RUN  := HALT  -> IDLE
     +->         WAIT
WAIT := START -> RUN

IDLE.OUTF = /BUSY * /DONE       ; outputs
RUN.OUTF  =  BUSY * /DONE
WAIT.OUTF =  BUSY *  DONE

CONDITIONS
START = GO * /STOP
HALT  = STOP
```

- **State assignments** give each state as a product of state bits,
  registered outputs or nodes. Without them, the states are numbered
  in binary on state bits `STATE_BIT0`, `STATE_BIT1`, ... that take the
  first free registered pins of the device; the `START_UP` state is the
  one with every bit false.
- **Transitions** list `condition -> state` branches; `+->` gives the
  state for when no condition is true. Without it, `DEFAULT_BRANCH`
  decides: a state, `HOLD_STATE` (stay) or `NEXT_STATE` (the next state
  in the order of the segment). Without either, no state bit is set: the
  machine goes to the state whose bits are all false. Conditions that are
  true at the same time set the state bits of both states.
- **Outputs**: in a Moore machine `S.OUTF` gives the outputs of state
  `S` as a product (an output it does not name is false). In a Mealy
  machine they depend on conditions as the transitions do:
  `S.OUTF = A -> X * /Y +-> /X * Y`. A combinational output follows the
  state; a registered output (declared `REGISTERED`, or `:=`) takes its
  value at the clock, one clock after the state.
- `START_UP := POWER_UP -> S` names the state after power-up, and
  `START_UP.OUTF := POWER_UP -> X * /Y` the registered outputs. The
  registers of a 22V10 or a GAL power up false; a state bit or output
  that is true then holds its complement (`!Q.d = ...` in the CUPL
  source), which needs an output with programmable polarity.

In the SIMULATION section, `CHECK S` with a state name checks the state
bits of the state.

`DEFAULT_OUTPUTS`, `OUTPUT_HOLD` and more than one `STATE` segment are not
supported.

## Devices

The `CHIP` line names the device by its CUPL mnemonic (`g22v10`) or by a
part number: `PAL16R4`, `PAL16L8A-2`, `AmPAL22V10`, `PALCE16V8`,
`GAL22V10D`, `ATF16V8B`, or just `22V10`. Speed and power grades are
dropped. A device given on the command line replaces the one of the
`CHIP` line, for example for a PLCC package (`g22v10lcc`).

A GAL16V8 or GAL20V8 design without registers and enables normally gets
the simple mode, which has no inputs on two of its outputs. A design that
reads one of these pins as an input is compiled in the mode with output
enables instead.

## SIMULATION

The `SIMULATION` section becomes test vectors in `<design>.si`, which
csim reads (`cupl -jas design.pds`, or the simulator in the IDE):

| PALASM | Test vectors |
| --- | --- |
| `SETF A /B` | drives `A` true and `B` false in the vectors that follow |
| `CLOCKF CLK` | a vector with a clock pulse (`C`) on `CLK`; `CLOCKF` alone pulses the clock pin of the device |
| `CHECK Q /Y` | expects `Q` true and `Y` false (`H`, `L`) after the vector before |
| `CHECKQ` | as `CHECK` |
| `TRACE_ON`, `TRACE_OFF` | ignored: the listing shows every signal |

The values are those of the signals, as in CUPL test vectors: for a pin
declared `/X`, `SETF X` drives the pin low. Inputs that the section has
not set yet are unknown (`X`). A signal set twice before the next vector
gets a vector in between, so that no level change is lost. In a design
without registers a clock pulse leaves only its final level.

The `.si` file starts with a comment that says cupl wrote it, and cupl
writes it again at each compilation. A `.si` file without that comment
is the user's own and is never overwritten; the `SIMULATION` section is
then not translated, with a warning. To keep changes made to the
generated vectors, delete that first comment. A section with `FOR`, `WHILE`, `IF`
or `PRELOAD`, or that names a signal that is not a pin, is not
translated either (warning), and a `.si` that cupl wrote before is
removed.

## PALASM and MachXL designs

`.pds` is also the extension of MachXL designs. `cupl` compiles PALASM
designs for PAL and GAL devices. A `.pds` file whose `CHIP` line names a
MACH device is a MachXL design; `machxl` from
[OpenMACHXL](https://github.com/reinauer/OpenMachXL) compiles those, and
`cupl` says so instead of compiling it. The MACH flows of OpenMACHXL are
unchanged.

## Not supported

`GROUP`, pins without a number (`PIN ?`) and functional equations other
than the ones above stop the translation with an error. A `SIGNATURE`
is not written to the JEDEC file (warning).

Designs in the older format without keywords (a device line, a pattern
line and the pin list, no `CHIP` and `EQUATIONS`) are not read.

## Other differences

- `cupl -c` writes `<design>.pds`, which is the source here; the option
  is ignored for PALASM designs, with a message.
- The minimization is the compiler's: the fuse map has the function of the
  design, but its product terms can differ from another compiler's.
- `jedsim --equations --format=palasm map.jed` writes PALASM source for
  the logic of a PAL or GAL fuse map, which compiles back to the same
  logic (see [the JEDEC tools](jed-tools.md)).

## Outputs that need too many product terms

When a combinational output needs more product terms than the device
gives it (after the retry with Espresso, `-m4`, unless `-m` is given),
cupl translates the design again with the equation of that output
complemented on both sides: `Y = /A + /B + ... + /I` becomes
`!Y = A & B & ... & I` in the CUPL source, with a comment, and the
design is compiled once more. The function is the same; on an output
with programmable polarity (22V10, GAL16V8) the complement is minimized
instead, here a single product term. The message

```text
Product terms exceed device capacity; retrying with the complement of Y.
```

says which outputs were complemented. If the outputs still do not fit,
the errors name them. Registered outputs are not complemented: the
register would hold the complement, and reset, preset and power-up would
give the other level at the pin.
