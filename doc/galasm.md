# GALasm designs

`cupl` compiles GALasm designs, the source format of GALasm and galette,
for the GAL16V8, GAL20V8, GAL22V10 and GAL20RA10. It translates the
design into CUPL source, `<design>.cupl` next to the source, and compiles
that with the usual compiler phases, so the JEDEC file, the `.doc`, `.abs`
and `.sim` files and the simulator work as they do for a CUPL design. The
IDE opens and compiles GALasm sources like CUPL sources.

```sh
cupl -ja decoder.pld            # the device is the GAL of the first line
cupl -ja g16v8a decoder.pld     # or the device on the command line
```

The outputs are named after the source file (`decoder.jed`).

## Telling GALasm from CUPL

GALasm sources use the `.pld` extension, as CUPL sources do; there is no
other extension in common use. `cupl` and the IDE read the start of a
`.pld` file: it is a GALasm source when its first line that is neither
blank nor a `;` comment names one of the four GALs and holds nothing
else (a `;` comment may follow):

```text
; a comment may come first
GAL22V10        ; the GAL
```

The name is matched without regard to case. No CUPL source starts this
way: CUPL statements end with `;`, and a GAL name on a line of its own is
not CUPL. The CUPL sources of the repository and of the tests (3,500
sources) are all recognised as CUPL. The IDE highlights a GALasm source
as GALasm and shows the `.cupl` translation of its last build in the
device inspector.

## A design

```text
GAL16V8
Decoder1        ; the signature: the first 8 bytes of this line

A15 A14 A13 /AS RW  NC  NC  NC  NC  GND
NC  /ROM /RAM /IO Y1 NC NC NC NC  VCC

ROM = A15 * A14 * AS            ; active low, as the pin list says
RAM = /A15 * AS
/IO = A15 * /A14 * AS
    + RW                        ; an equation goes on while an operator follows
Y1  = A13 + /RW

DESCRIPTION
Address decoder.
```

The first line names the GAL. The next line is the signature: its first
8 bytes (up to a TAB or the end of the line), all of them, a `;` too.
It becomes the `PartNo` of the CUPL source, which the compiler writes as
the user signature of the JEDEC file. A character that a CUPL header
field cannot hold (`;`, the start or end of a comment, anything but
printable ASCII) is written as a space, with a warning.

Then come the pin names: one for each pin of the GAL, in pin order, over
as many lines as you like. `NC` marks a pin that is not connected, on any
number of pins; the ground and supply pins (10 and 20, or 12 and 24) are
`GND` and `VCC`, and these names are used nowhere else. A name is made of
letters, digits and `_`; GALasm takes up to 8 characters, galette and
`cupl` up to 31. Names are case sensitive, as in CUPL. A name that is a
CUPL keyword (`Name`, `Device`, ...) gets a trailing underscore in the
CUPL source and a name without a letter (`12`) a leading `P`, with a
warning.

The equations follow, and an optional `DESCRIPTION`, after which
everything is text. It is kept as a comment at the end of the CUPL
source. A design without equations is allowed; all its outputs are
undriven.

A `;` starts a comment that runs to the end of the line, anywhere after
the signature line.

## Equations

An equation is a target, `=` and a sum of products:

```text
[/]NAME[.suffix] = [/]A * [/]B ... + [/]C ...
```

| GALasm | Meaning |
| --- | --- |
| `/` or `!` | NOT; only the number of signs counts (`//A` is `A`) |
| `*` or `&` | AND |
| `+` or `#` | OR |
| `VCC`, `GND` | true and false, only as the whole right side |

There are no parentheses. An equation ends where a term is not followed
by an operator, so it may continue over several lines; the next equation
starts with its target. The suffixes:

| GALasm | CUPL | Meaning |
| --- | --- | --- |
| `Y = ...` | `Y = ...;` | output, always enabled |
| `Y.T = ...` | `Y = ...;` | tristate output |
| `Q.R = ...` | `Q.d = ...;` | registered output |
| `Y.E = ...` | `Y.oe = ...;` | output enable of a `.T` or `.R` output |
| `Q.CLK = ...` | `Q.ck = ...;` | clock of a GAL20RA10 register |
| `Q.ARST = ...` | `Q.ar = ...;` | asynchronous reset of a GAL20RA10 register |
| `Q.APRST = ...` | `Q.ap = ...;` | asynchronous preset of a GAL20RA10 register |
| `AR = ...` | `Q.ar = ...;` for every register | GAL22V10 reset, one product term |
| `SP = ...` | `Q.sp = ...;` for every register | GAL22V10 synchronous preset, one product term |

As in GALasm, only the first letter of `.T`, `.R` and `.E` is checked,
and suffixes are written in capitals. A `.T` output without `.E` is
always enabled. The controls (`.E`, `.CLK`, ...) may come before or after
the equation of their output, as galette allows. A negation on the target
of a control is ignored. `AR` and `SP` are those of the GAL22V10 unless a
pin has that name.

## Polarity

A slash in front of a name in the pin list makes the pin active low: the
name is true when the pin is low. A slash on the left side of an equation
complements it, and a term is inverted by its own slash and by the slash
of its pin. An output whose two slashes agree is active high. This is how
CUPL reads `PIN 13 = !RAM;` and `!IO = ...;`, so the CUPL source keeps
every slash as a `!`.

Outputs read back as terms keep the meaning GALasm gives them. On the
GAL22V10 the feedback of a registered output is the register, in front
of the output's polarity: for an active-low register (`/Q.R = ...` with
`Q` in the pin list) the term `Q` is the value the register loaded, the
complement of the pin. The CUPL source writes such a term with a `!`:

```text
/Q2.R = Q0 * Q1 + Q2 * /B       →    !Q2.d = Q0 & Q1 # !Q2 & !B;
Z     = /A * B + Q2             →    Z = !A & B # !Q2;
```

The GAL16V8, GAL20V8 and GAL20RA10 read their outputs at the pin level,
as CUPL does.

## Devices

| First line | CUPL device | Outputs | Pins that cannot be terms |
| --- | --- | --- | --- |
| `GAL16V8` | `g16v8` | 12 to 19 | complex mode: 12, 19; registered mode: 1 (clock), 11 (/OE) |
| `GAL20V8` | `g20v8` | 15 to 22 | complex mode: 15, 22; registered mode: 1 (clock), 13 (/OE) |
| `GAL22V10` | `g22v10` | 14 to 23 | none |
| `GAL20RA10` | `g20ra10` | 14 to 23 | 1 (/PL), 13 (/OE) |

The mode of a GAL16V8 or GAL20V8 follows GALasm: registered with a `.R`
output, else complex with a `.T` output or a term on pin 15 or 16 (18 or
19 of the GAL20V8), else simple. It decides which pins can be read and
is named in the first line of the CUPL source; the compiler then picks
the mode of the `g16v8` or `g20v8` itself, as it does for CUPL designs.
A registered GAL20RA10 output needs a `.CLK` equation. The clock and
enable pins of the registered mode and of the GAL20RA10 stay out of the
CUPL source as comments, as do outputs that no equation names.

A device on the command line replaces the one of the first line; the
pins and equations are those of the source.

## Diagnostics

Errors and warnings name the line and column of the GALasm source
(`decoder.pld:12:5: error: 'X' is not the name of a pin`), and FuseCraft
moves to them. The checks are those of GALasm: undeclared names, `NC`,
`GND` or `VCC` in the wrong place, a pin list that is too short, a
second equation for an output, an equation for an input, `.E` without a
`.T` or `.R` output (or on a registered GAL16V8 output, which pin 11
enables), `.CLK`, `.ARST` and `.APRST` outside the GAL20RA10 or on an
output that is not registered, a sum in `AR` or `SP`, parentheses, and
pins that the mode cannot read. Product terms are counted by the
compiler, after minimization.

## Tests

`tests/galasm_input.py` compiles hand-written GALasm designs of every
GAL, mode and suffix next to the same designs in CUPL and proves the fuse
maps equal with `jedcompare`. It also takes CUPL designs (the repository's
and seeded random ones), writes them as GALasm with
`jed2pld --format=galette`, compiles that GALasm and proves the result
equal to the original, and checks the diagnostics and that no CUPL source
of the repository is taken for GALasm.
