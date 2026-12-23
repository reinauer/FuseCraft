# ABEL-HDL designs

FuseCraft compiles ABEL-HDL modules (`.abl`) for the same devices and
outputs as CUPL designs. The front end reads the module, evaluates its
sets, constants and operators, and writes the equations as CUPL source
(`<name>.synth`). The CUPL compiler phases then minimize the design and
write the fuse map, the documentation file and, for CPLDs, run the
fitter. Simulation, the timing outputs and the JEDEC tools work on the
result exactly as they do for a `.pld`. The IDE and FuseCraft Web open and
compile `.abl` files like `.pld` files (the IDE's **File > New Project**
also writes a new module for a device and its pins); they list `<name>.synth` among
the generated files and take the device and pins of the design from it.

```sh
cupl -j -u fusecraft.dl g22v10 counter.abl
```

The device on the command line wins. Without one, the module's `device`
statement selects it (see [Devices](#devices)).

Messages about the ABEL-HDL source name its file and line:

```text
counter.abl:12: error: cnt2 is not declared
```

Messages of the later phases name CUPL signals; their line numbers refer
to `counter.synth`.

## Supported language

This release covers the core of the language:

| Element | Support |
|---|---|
| `module` ... `end`, `title`, `declarations` | yes; the first module of a file is compiled |
| `device 'P22V10';` and `chip device 'P22V10';` | yes |
| `pin`, `node` with numbers, ranges (`a0..a7 pin 2..9`) and `!` (active low) | yes |
| `istype` | `'com'`, `'reg'`, `'reg_d'`, `'reg_t'`, `'reg_jk'`, `'reg_sr'`, `'buffer'`, `'invert'`, `'latch'` (an input read through its input latch); others are accepted and do not change the logic. ABEL 3 also writes the attributes after the pin numbers: `y pin 12 = 'com';` |
| constants (`X = .X.;`, `cnt = [q3..q0];`, `K = ^b1010;`) | yes; constants hold expressions, not text |
| sets, ranges, indexing (`A[3..2]`, element 0 is the rightmost) | yes |
| numbers `^b ^o ^d ^h`, strings as numbers, `@radix` | yes |
| operators `! & # $ !$ == != < <= > >= + - * / % << >>` and unary `-` | yes; `* / % << >>` on numbers only |
| `@alternate` / `@standard` (`/ * + :+: :*:`) | yes |
| `=`, `:=`, `?=`, `?:=` | yes (see [Don't cares](#dont-cares)) |
| `when` ... `then` ... `else`, blocks `{ }`, `enable` | yes |
| dot extensions | see [Dot extensions](#dot-extensions) |
| `test_vectors` | yes; written as simulation input (see [Test vectors](#test-vectors)) |
| `trace` | ignored |
| `truth_table` with `->` and `:>` | yes (see [Truth tables](#truth-tables)) |
| `state_diagram` with `state`, `goto`, `if`-`then`-`else`, `case`-`endcase`, `with`, state outputs and `-> state_out` | yes (see [State diagrams](#state-diagrams)) |
| `macro`, `@const`, `@if`, `@ifdef`, `@ifndef`, `@ifb`, `@ifnb`, `@ifiden`, `@ifniden`, `@include`, `@repeat`, `@irp`, `@irpc`, `@expr` | yes (see [Macros and directives](#macros-and-directives)) |
| `interface`, `functional_block` | yes (see [Functional blocks](#functional-blocks)) |
| symbolic states: `state_register`, `state`, `async_reset`, `sync_reset` | yes (see [Symbolic states](#symbolic-states)) |
| `@setsize` | yes |
| `@carry` | yes (see [Carry nodes](#carry-nodes)) |
| `fuses` | yes, on devices without a fitter (see [Fuses](#fuses)) |
| `xor_factors` | read and not used, with a warning: the factors do not change the logic |
| `library`, `property`, `options` | ignored with a warning |

## Macros and directives

Macros and the text directives work on the text of the source before it
is read, as in the language reference:

```text
@const WIDTH = 4;
both macro (x, y) { (?x & ?y) };
@if WIDTH == 4 { y = both(a, b); }
@irp s (y1, y2) { ?s = a $ c; }
@repeat 2 { @const K = K + 1; }
@include 'defs.inc'
```

* A macro is expanded where its name appears; `?x` in its body stands
  for the argument written for the dummy argument `x`.
* `@const` names a number that later text reads as that number, also in
  equations; it may be defined again.
* `@expr {text} expression;` writes the text and then the value of the
  expression in the current radix: `@expr {digit} i;` reads as `digit3`
  when `i` is 3.
* The expressions of directives take numbers, `@const` names and the
  numeric constants the module has declared before (`k = 24;`).
* `@if` takes such an expression; `@ifdef` and
  `@ifndef` test whether a macro or a `@const` name is defined; `@ifb`,
  `@ifnb`, `@ifiden` and `@ifniden` compare argument texts.
* `@include` reads a file relative to the file that names it.
* `@repeat n { }` reads its block n times, `@irp x (a, b) { }` once for
  each argument and `@irpc x (abc) { }` once for each character.

Messages about text from a macro or block give the line where it was
expanded.

## Carry nodes

`@carry n;` cuts the carry chains of the adders (`+`, `-`, unary `-`)
and comparators (`<`, `<=`, `>`, `>=`) that follow it into pieces of n
bits: the carry out of every n-th bit becomes a combinational node of
its own, `_carry1`, `_carry2` ... in the CUPL source. The same carry
used again is the same node. `@carry 0;` turns it off again, which is
the default; n may be up to 128.

```text
@carry 1;
equations
Fib := Fib + Prev;     " an 8-bit adder: 7 carry nodes
```

On the devices with a fitter (ATF150x, XC9500, ispMACH 4000, MACH) the
carry nodes are buried nodes (`PINNODE`): the high sum bits read the
carry in place of the low bits, and the fitter places the nodes or
substitutes them where that fits. On the other devices they are
intermediate variables, which the compiler substitutes into their
users, as without `@carry`.

## Functional blocks

A module can use other modules as functional blocks:

```text
cnt4 interface (clk, rst, en=1 -> q3..q0);
c1 functional_block cnt4;
equations
c1.[clk, rst] = [clk, rst];
[q3..q0] = c1.[q3..q0];
```

* The module comes from the same file, from `cnt4.abl` beside it (in
  any case), or from another `.abl` file beside it that declares it.
  Blocks may use further blocks.
* `instance.name` is any pin or node of the block; `instance.[a, b]`
  and `[instance.a7..instance.a0]` name several. Inside
  `instance.[...]` a name that is not the block's is the module's own.
* An input that nothing drives takes the default value of the block's
  own `interface` statement, or of the `interface` declaration of the
  module that uses it, which wins. A pin of a block that is used but
  that nothing drives is an error.
* The design is flattened: the signals of a block are named
  `instance/name` (`instance_name` in the CUPL source). An input port
  wired to a signal becomes that signal. An output port that drives a
  pin of the top module (`q = c1.q;`) becomes that pin, with the
  block's equations, dot extensions and attributes, so a register of a
  block is the register at the pin. Other registered signals of a block
  are buried registers (`PINNODE`), which only the devices with a fitter
  have; combinational ones are intermediate variables.
* The pin and node numbers, the `device` statement and the test vectors
  of a block are not used.

## Symbolic states

```text
sreg state_register;
idle, run, done state;
equations
sreg.clk = clk;
state_diagram sreg
  async_reset idle: ar;
  state idle: if go then run;
  ...
```

The states take the values given in their declaration, the others the
lowest free values in the order they are declared: the first state is 0,
which is where the registers start. The state register becomes buried
registers named after it (`sreg_1`, `sreg_0`), so it needs a device with
a fitter. `async_reset state: condition;` resets or presets each of its
registers to the state's value while the condition holds;
`sync_reset state: condition;` makes the state the next state. Both may
stand inside the state diagram or after it. In test vectors, the state
register is a set of nodes, which are skipped; a state named in the
header is a constant and its column is not checked.

## Fuses

```text
fuses
  [2056..2071] = 'V1';  " the user signature of a GAL16V8
  3552 = 1;
```

A `fuses` section sets fuses of the JEDEC fuse map after the equations:
a value for several fuses gives the last one its least significant bit,
and 1 is a blown fuse. The front end writes them as CUPL `FUSE()`
statements, at most 299. The devices with a fitter (ATF150x, XC9500,
ispMACH 4000) get their fuse map from the fitter and do not take them.

## Devices

| Family | CUPL devices | ABEL-HDL device names |
|---|---|---|
| GAL16V8 | `g16v8` and its mode variants | `P16V8`, `P16V8R/C/S/AS/MA/MS`, `GAL16V8`, `ATF16V8B` |
| GAL20V8 | `g20v8`, `g20v8lcc` and the mode variants | `P20V8`, `P20V8R/C/S/AS/MA/MS`, `GAL20V8`, `ATF20V8B` |
| GAL22V10 | `g22v10`, `g22v10lcc`, `p22v10`, `p22v10lcc` | `P22V10`, `P22V10G`, `GAL22V10`, `ATF22V10C`; `P22V10GC` and `P22V10LCC` for PLCC |
| ATF1502/1504/1508 | `f1502...`, `f1504...`, `f1508...` | name the CUPL device, for example `device 'f1504plcc44';` |
| PALs of fixed polarity | `p16l8`, `p16h8`, `p16r4`, `p16r6`, `p16r8`, `p20l8`, `p20l10`, `p20r4` ... (DIP) | `P16L8`, `P16R4`, `P20R8` ... |
| XC9500, XC9500XL | `xc9536pc44` ... `xc95288xlpq208` | the CUPL device or the part number, for example `XC9572-7-PC84` |
| ispMACH 4000 | `lc4032v-tq44` ... `lc4512c-tq176` | the CUPL device or the part number, for example `LC4256V-75T100I` |
| ATV750, ATV2500 | `v750`, `v750b` ..., `v2500`, `v2500b` ... | `P750`, `P750B`, `P2500`, `P2500B` ... |
| MACH 1xx-4xx | `mach110` ... `mach465` (fitted by `machfitr`) | the CUPL device; `MACH215A` and the like for `mach215` |
| EPLDs | `ep300`, `ep320`, `ep600`, `ep900`, `ep1800` ... | `E0320`, `E0600`, `E1800` ... |
| Signetics IFL | `f153`, `f173`, `f100`, `f159`, `f167`, `f105` ... | `F153`, `F82S153`, `F159`, `F82S159` ... |
| GAL6001 | `g6001` | `F6001` |
| other PALs of the library | `p20ra10`, `p20x4`, `p20x8`, `p20x10`, `p18cv8`, `p16hd8`, `p32vx10`, `p22v10lcc`, `p19r8r`, `p19l8r` ... | the CUPL device name |
| PALs with input latches | `p19l8t`, `p19r8t` ... | `P19L8L`, `P19R8L` ... |
| PALs with shared terms | `p20rs8`, `p20rs10`, `p32r16` ... | `P20RS8`, `P32R16` ... |
| PROMs | `ra5p8`, `ra8p4`, `ra8p8` ... | `RA5P8`, `RA8P4` ... |

A `device` string that is a CUPL device name is used as it is; written
in lower case it means that device even where an ABEL-HDL name of the
same spelling means another (`'p22v10'` is the PAL22V10, `'P22V10'` the
GAL22V10).
A part number with a speed grade keeps the grade, which the CUPL device
has no room for: the translation gives the fitter its `tPD` in a PROPERTY
statement, as a CUPL design would (`LC4256V-75T100I` becomes
`Property lattice { tPD = 7.5 };`, `XC9572-7-PC84`
`Property xilinx { tPD = 7 };`).

On the PLDs every pin needs a number. On the ATF150x a pin without a
number is placed by the fitter, and a registered `node` becomes a buried
macrocell (`PINNODE`). A combinational `node` without a number is
collapsed into the equations that read it, unless it is declared
`istype 'keep'`: on the devices with a fitter it then stays a node
(`PINNODE`) that the fitter places.

On the GAL22V10, nodes 25 and 26 (29 and 30 in PLCC) are the global
asynchronous reset and synchronous preset terms: `reset node 25;` with
`reset = r;` resets every register while `r` is 1.

The devices of the last seven rows are described by the device library:
each pin offers what the library gives its macrocell. A sum term or
register of fixed polarity sets *P* (see below), one of programmable
polarity is chosen as on the GAL22V10. The dot extensions are those of
the pin: `.CLK` is a product term where the macrocell has one and
otherwise must be the device's clock pin (EP600: pin 1 for pins 3 to
10, pin 13 for pins 15 to 22); `.OE` is a product term, and the output
enable pin, where there is one, is left out of it because it acts on
the outputs anyway. The P32R16 clocks the registers of pins 1 to 4 and
37 to 40 with pin 36, those of pins 17 to 24 with pin 16. Each quadrant
of the EP1800 has its own clock pin: pin 17 for pins 2 to 13, 19 for 23
to 34, 51 for 36 to 47 and 53 for 57 to 68; another clock is a product
term, which takes the place of the output enable. `.RE` and `.PR` are the asynchronous reset and
preset where the macrocell has them, else the synchronous ones (the
ATV750 has a synchronous preset). A flip-flop without a D input takes
the next state through T, J/K or S/R. Where the macrocell has pin
feedback (`.io`), a registered output with an output enable is read at
its pin, as on the ATF150x.

Buried registers have the device's ABEL-HDL node numbers:

| Device | ABEL-HDL nodes | CUPL nodes |
|---|---|---|
| ATV750 | 26..35: the buried register of pins 14..23 | 25..34 |
| ATV2500 | 217..240 (Q1) and 41..64 (Q2) of pins 4..36 | 65..88 and 41..64 |
| GAL6001 | 26..33: the eight buried macrocells, which are alike | 25..32 |
| MACH | without numbers, placed by the fitter | |

On the MACH devices `.CLK` is the register's clock term (`.ck` in CUPL),
which `machfitr` routes from the clock pin it names, with a number or
without one; a pin that is no clock pin is the fitter's error.

An input pin declared registered (`istype 'reg'`) on a device with
input registers (P19R8R, P19L8R and the like) is read through its input
register (`.dq` in CUPL), clocked by the device's input clock pin; one
declared `istype 'latch'` on a device with input latches (P19L8L) is
read through its input latch (`.lq`). On other pins this is an error.

The input register or latch may also be written as a node, as for the
GAL6001 (its ILMC and IOLMC nodes 70..89) and in older P19L8R designs
(`node 29..36`): a node whose `.D` is an input pin with an input
register, clocked by `.CLK` (a latch: `.LE` or `.LH`) from the input
clock pin (pin 14 of the P19 PALs, ICLK, pin 1, of the GAL6001), is that
pin's register. The `.D` input names the register, so the node number
is not checked. The pin cannot then also be read directly. The latch
is transparent at the level the device has, whichever of `.LE` or `.LH`
names it: the P19L8L's while pin 14 is low, the GAL6001's while ICLK is
high, as the test vectors of the ABEL-HDL examples for these devices
expect.

The enable pin of a PROM enables the outputs when it is low, as the
ABEL-HDL device has it. Compile PROMs with `-h`: they have no JEDEC
file.

Other numbered nodes of these devices, such as the preset terms of the
F159, the buried registers of the F105 and F167 and the complement
array, are reported as not supported, and so are the F-series dot
extensions `.FC`, `.L`, `.M` and `.LD`: the device library has no flip-flop
mode control or load terms, and no data sheet gives the ABEL-HDL node
numbers of the F-series.

ABEL-HDL placed the pins and nodes of the ATV750 and ATV2500 that have
no number with its own fitter. FuseCraft gives them numbers in the order
of their declaration, with a warning for each: an output takes the
first free pin whose macrocell has the register or sum term it needs,
an input the first free input pin and then a free I/O pin, a buried
register the first free buried node (ATV750 26..35, ATV2500 41..64).
ABEL-HDL's fitter may have chosen other pins, so check them against the
board. On the other devices that are not fitted every pin still needs a
number.

Devices the library does not have, such as the RA10R8 registered PROM,
the EP310 and the E22VF10, are reported as unknown.

## Polarity

ABEL-HDL describes outputs at the pin, CUPL describes them at the
macrocell. The front end declares each CUPL output so that the CUPL
variable is the register (or the sum term of a combinational output);
where the device inverts between macrocell and pin, the CUPL pin is
declared active low. With

* *P*: an inverter between register and pin, and
* *al*: the signal is declared active low (`!q pin 19`),

the equations translate as follows:

| ABEL-HDL | Meaning |
|---|---|
| `y = e;` | sum term = e ⊕ al ⊕ P |
| `q := e;` | next register value = e ⊕ al ⊕ P |
| `q.D = e;` (also `.T`, `.J`/`.K`, `.S`/`.R`) | the register input itself; *al* does not apply |
| `q.Q` | register ⊕ al |
| `q.FB`, `q` | register ⊕ P ⊕ al: the value at the pin |
| `q.PIN` | pin ⊕ al, through the pin's own feedback path |

*P* depends on the device and the attributes:

| Device | Registered outputs | Combinational outputs |
|---|---|---|
| GAL22V10 | `'invert'`: inverted; otherwise not inverted | `'invert'` or `'buffer'` if given, else inverted when declared active low |
| GAL16V8, GAL20V8 | always inverted (`'buffer'` cannot change this) | as on the GAL22V10 |
| ATF150x, XC9500, MACH, ispMACH 4000 | `'invert'`: inverted; otherwise not inverted | not inverted |
| PALs of fixed polarity | inverted (R types) | inverted (L and R types), not inverted (H types) |
| devices of the library | as the library gives the pin; if programmable, as on the GAL22V10 | as the library gives the pin; if programmable, as on the GAL22V10 |

The choice matters where it is visible: a register resets to 0, so after
power-up, `.AR` and `.SP` the pin shows *P*.

`.ACLR`, `.ASET`, `.CLR` and `.SET` describe the pin: they reset or
preset whichever of the register's controls gives that pin level. On a
GAL22V10, `!q pin 19 istype 'reg,buffer'` with `q.ACLR` needs an
asynchronous preset, which the device does not have; the front end
reports it. `.CLR` and `.SET` without a synchronous reset or preset in
the macrocell (ATF150x; synchronous reset on the GAL22V10) go into the
register's data input.

## Dot extensions

| Extension | GAL16V8/20V8 | GAL22V10 | ATF150x |
|---|---|---|---|
| `.D`, `:=` | yes | yes | yes |
| `.T` | as a D flip-flop | as a D flip-flop | yes |
| `.J`/`.K`, `.S`/`.R` | as a D flip-flop | as a D flip-flop | as a D flip-flop |
| `.CLK` (`.C`) | must be pin 1 (pin 2 on the 20V8 PLCC) | must be pin 1 (2 on PLCC) | any signal |
| `.OE` | combinational outputs; registered outputs only `!` pin 11 (13, 16 on PLCC) | yes | yes |
| `.AR`, `.RE` | no | yes (shared) | yes |
| `.AP`, `.PR` | no | no | yes |
| `.SP` | no | yes (shared) | into `.D` |
| `.SR` | into `.D` | into `.D` | into `.D` |
| `.ACLR`, `.ASET`, `.CLR`, `.SET` | see [Polarity](#polarity) | | |
| `.CE` | no | no | yes |
| `.LE`, `.LH` (latch enable, active low/high) | no | no | yes |
| `.FB`, `.Q`, `.PIN`, `.COM` | yes | `.PIN` not for registered outputs | yes |
| `.FC`, `.LD` | no | no | no |

`.COM` and `.D` on the right side of an equation stand for the
expression assigned to that output.

A signal read without an extension is its pin feedback when it has an
output enable other than 1 and the device has a pin feedback path for
it; otherwise it is the register feedback (`.FB`). A combinational
output is always read at its pin.

## Equations

An output may have several equations; they are ORed. Equations with `!`
on the left are ORed and then complemented; an output cannot mix both
forms. `when` conditions are ANDed with the equations they control, so
an output that no condition assigns is 0 (a register is cleared).

`=` on a signal declared registered (`istype 'reg'`) without any `:=`
equation is taken as `:=`, with a warning.

`:=` on a T, JK or SR register (`'reg_t'`, `'reg_jk'`, `'reg_sr'`) gives
its next value at the pin; the front end works out the flip-flop
inputs.

Sets assigned to sets need the same number of elements. A number is
truncated or padded with zeros on the left to the width of the set; a
single signal is repeated. A set of one number, such as the truth table
row `[5]`, is that number; a number among other set elements is one
bit.

## Truth tables

```text
truth_table ([a, b, c] :> [q1, q0] -> y)
  [0, .X., 0] :> [0, 1] -> 1;
  [1, 1, 1]   :> 2      -> .X.;
```

Each output is 1 for the rows that give it 1. A `.X.` in the inputs
matches either value; a `.X.` output is a don't care, used as 0. `:>`
outputs are registered (`:=`), `->` outputs combinational (`=`).

The table describes the pins. A row that leaves an output out, or a row
the table does not list, makes the pin 0: for an active-low output
(`!y pin`) that is the value 1. `'pos'`, `'neg'` and `'dc'` do not change
this. A header may name `!y`: the values in the table are then those of
`!y`, but a row that leaves it out still makes the pin 0. The same holds
for the state register of a state diagram (`state_diagram [!q1, q0]`).

## State diagrams

```text
state_diagram [s1, s0]
  state 0: y = a; if a then 1 else 0;
  state 1: case b: 2; c: 3; endcase;
  state 2: goto 3 with z := 1;
  state 3: if c then 0;
```

The state register is a set of registered signals, read at their pins
through the register feedback (`.FB`), also where an output enable and
pin feedback would make a plain reference read the pin itself; state
values are numbers or constants. Equations in a state are ANDed
with being in that state, `with` equations with the transition as well.
`if` chains and nested blocks work as in the language reference; a `;`
before `else` and a missing `endwith` are accepted as well. `case`
items should exclude each other; where several apply, the first is
taken.

Like truth tables, state diagrams describe the pins. When no transition
applies, the pins of D registers go to 0, whatever the inversion of the
output or its active-low name; T, JK and SR registers (`'reg_t'`,
`'reg_jk'`, `'reg_sr'`) keep their value. With `-> state_out` the next
state goes to the combinational outputs `state_out` instead.

## Test vectors

The `test_vectors` of a module are written to `<name>.si`, which `-s`
simulates with csim and, with `-j`, adds to the JEDEC file:

```sh
cupl -j -s -u fusecraft.dl g22v10 counter.abl
```

```text
test_vectors ([clk, rst] -> [q1, q0])
  [.C., 1] -> 0;
  [.C., 0] -> 1;
```

| ABEL-HDL value | input | output |
|---|---|---|
| `0`, `1` | drives the signal | expects the signal |
| `.X.` | 0 | not checked |
| `.Z.` | not driven | expects high impedance |
| `.C.`, `.K.` | pulse 0-1-0, 1-0-1 | |
| `.U.`, `.D.` | goes to 1, to 0 | |
| `.F.` | not driven | |
| `.P.` | preloads the registers given as inputs of the same vector | |

Values are those of the signals, so an active-low output (`!y pin`)
expected at 1 is a low pin. A set in the header takes one value for
the whole set: with `Q = [q1, q0]`, the header `[clk, Q]` takes
`[.C., 2]`. Several `test_vectors` sections are written
one after the other, in one set of columns; a signal a section leaves
out keeps its last input level (0 before it has one) or is not
checked. Inputs that no vector names are held at 0, like `.X.`
inputs. A `.X.` in the
header (`Address = [a15..a12, X, X];`) is a column that is not used. A
bidirectional pin, an output with an output enable that is not
constant (a registered one where the device reads it at the pin), is
driven where the vector gives it a 0 or 1 as an input and checked where
it gives an output value; `.X.` as an input and a section that leaves
the pin out neither drive nor check it. A pin driven and expected at
`.Z.` in the same vector keeps the driven level. A `.C.` after a vector
that left the clock at 1 (`.K.` after 0) is preceded by a vector that
takes the clock back first, so the pulse has its edge. Where the
fitter places pins without numbers, csim simulates the vectors but, as
in CUPL, the JEDEC file gets none (`jedec vectors cannot be created
with undefined pin numbers`). Test vectors
check pins; nodes in them are skipped with a warning. The registers of
PALs of fixed polarity start unknown in csim, as in the device, so
vectors that rely on a power-up state fail there.

A `<name>.si` that was not written from ABEL-HDL is never overwritten:
the compiler warns and simulates that file. A generated one is removed
when the module no longer has test vectors.

## Don't cares

`?=` and `?:=` describe a don't-care set. Without `@dcset` or `'dc'`
they are ignored, as in the language definition. With them, the
don't-care set is still not used for minimization yet: the outputs are
0 where the don't-care set would have allowed either value.

## ABEL-HDL output

`cupl -za design.pld` writes `design.abl`, the compiled equations of the
design as ABEL-HDL source for the same device (in the GUI: Compiler
Options, Output, "ABEL-HDL source (.abl)").  `cupl design.abl` then
compiles to the same fuse map, or one that `jedcompare` proves
equivalent.  The source is written after minimization, so it holds the
minimized product terms, not the original expressions: tables, state
machines and macros are already expanded.  On the fitted devices it is
written before the fitter runs; a pin the design left unnumbered stays
unnumbered.  For a fitter that reads XORs ([XOR form](pla-xor.md)) the
equations are those of the XOR form: where the compiler then fits the
design multiplied out as well and keeps that, the `.abl` may keep the
XOR form instead, when its XORs of many sums are too large to multiply
out; with `FUSECRAFT_PLA_XOR=on` both keep the XOR form.

The device keeps its CUPL name in lower case (`device 'g22v10';`),
which the ABEL-HDL input takes as that device.  Each pin and node is
declared with its number and attributes: a registered output is
`istype 'reg,invert'` when it was declared active low, else
`'reg,buffer'`, so that the ABEL-HDL input chooses the macrocell polarity
the compiler chose; outputs are `'com'`, and combinational nodes without
a number `'com,keep'`, so that they stay nodes as the `PINNODE`s of the
design did.  The buried registers of the
ATV750 and ATV2500 get their ABEL-HDL numbers (see Devices).  A CUPL name
that is an ABEL-HDL keyword gets a `_` appended.

| CUPL | ABEL-HDL output |
|---|---|
| `y = e;` | `y = e;`, or `!y = e;` when the compiler kept the complement |
| `q.d = e;` | `q := e;` |
| `.t`, `.j`, `.k`, `.s`, `.r` | `.T`, `.J`, `.K`, `.S`, `.R` |
| `.l`, `.le` | `q := e;`, `.LH` |
| `.oe`, `.ck`, `.ar`, `.ap`, `.sr`, `.sp`, `.ce` | `.OE`, `.CLK`, `.AR`, `.AP`, `.SR`, `.SP`, `.CE` |
| `$` between two sums | `$` |
| `q.io` | `q.PIN` |
| a registered output read where it has an output enable | `q.FB` |

The output names the reason, and writes nothing, for what has no
counterpart:

- an extension the ABEL-HDL input does not have, such as `.ckmux` of
  the MACH devices;
- T, JK or SR inputs written as the complement of a sum;
- an active-low registered output of the ATF150x and the CPLDs: the
  ABEL-HDL input puts no inverter after their registers, so the output
  would power up low instead of high;
- an output enable of a buried node;
- reading an extension other than `.io`, such as `.lq`;
- a buried node without an ABEL-HDL number;
- a name longer than 31 characters or one that is no ABEL-HDL
  identifier;
- the `virtual` device and devices the ABEL-HDL input does not support.

On the MACH devices, whose fuse maps `jedcompare` cannot simulate, the
`.abl` gives `machfitr` the same input as the design.

An existing `.abl` file that `-za` did not write is left alone, with a
warning; so is the source itself when the design is ABEL-HDL (`-za` is
then ignored).

`jedsim --equations --format=abel map.jed` writes the same kind of
module from a fuse map (see [the JEDEC tools](jed-tools.md)).

## Differences

* Only the first module of a file is compiled; module arguments are not
  supported.
* Identifiers may contain `~`; in the CUPL source it becomes `_`. Names
  that are CUPL or simulator keywords (`set`, `order`, `vectors` ...)
  get a trailing `_`.
* A combinational output and a registered output are distinct: `q = e;`
  for a signal declared `'reg'` is an error.
* Forms of older sources are accepted: `wait` and `cycle` as names,
  a `device` statement without a semicolon or without a device, a comma
  at the end of a pin list, `;` after `declarations` and `equations`,
  `else` right after a `when` equation without its `;`, a `title`
  before `module`, a string opened with `` ` `` and closed with `'`,
  `:=` with `.D`, `.T`, `.J`, `.K`, `.S` and `.R` (taken as `=`, with a
  warning), `name property '...';`, the module's own `interface (...)`
  statement, which is ignored when the module is compiled by itself,
  `in` as a name, `.ck` for `.clk`, a lone `;` among the declarations,
  and declarations of set names such as `[a3..a0] pin 2..5;`.
* `'xor'`, `'collapse'`, `'retain'`, `'pos'`, `'neg'` and `'dc'` do
  not change the logic; the CUPL minimizer chooses the implementation.
  `'keep'` only keeps a combinational node without a number from being
  collapsed (see Devices).
