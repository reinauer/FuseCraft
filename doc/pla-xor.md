# XOR in the fitter PLA

For a device that a fitter implements (ATF1502, ATF1504, ATF1508 and the
XC9500XL family), `cupl` writes the design as a Berkeley PLA: a sum of
products for every output. An equation with XOR has to be multiplied out for
that, and the sum grows exponentially. The parity of 16 inputs is 32,768
product terms; at around 22 inputs the sum no longer fits in `cupl` at all.
The ATF150x and XC9500XL macrocells have an XOR gate, and both fitters can
build XOR from several macrocells, so the multiplied-out form throws away
structure the fitters can use.

FuseCraft's own fitters (`fit1502`, `fit1504`, `fit1508` and `xc95fit`) read
an extension of the PLA that keeps such an XOR: the *XOR form*. `cupl` writes
it only for these programs.

## The XOR form

An output `y` in XOR form is written as `k` outputs, its operands, `y.X1`,
`y.X2`, ... `y.Xk` (k >= 2). Each operand is an ordinary sum of products of
the inputs in the rows of the PLA. The output is their XOR:

```text
y = y.X1 $ y.X2 $ ... $ y.Xk
```

```text
.ilb  a0 a1 a2 a3
.ob   y.X1 y.X2 y.X3 y.X4
.phase 1111
.p 4
1--- 1000
-1-- 0100
--1- 0010
---1 0001
.e
```

- The extension goes after the rest of the name: a register's data input
  is `q.REG.X1`, `q.REG.X2`, ..., a T input `q.T.X1`, ..., a node's `n.X1`.
  Other signals of the same name (`q.C`, `q.OE`, ...) are written as
  before.
- The operands are numbered from 1 without gaps, each number once. With
  two operands the form is the `.X1`/`.X2` pair that the PLA format already
  had.
- `.phase` has an entry for every column; it is always `1`.
- A `-` after the last operand marks an active-low pin or node, as after
  any other output name in `.ob`. It applies to the output `y`, not to one
  operand.
- An operand that is the constant 0 is left out. When every operand is,
  the output is written as the constant 0 in the usual way.

Only the `.ob` names change. The `#$` lines (`#$ PINS`, `#$ NODES`, ...)
name the outputs as before.

## When `cupl` writes it

`cupl` keeps XOR for the fitter only when the device's fitter is one of
FuseCraft's own programs (`fit1502`, `fit1504`, `fit1508` or `xc95fit`) and
`cupl` runs it natively. When the fitter that would run is a Windows program
of that name, or the device is fitted by any other program, the PLA is
written as before.

An equation is written in XOR form when

- its sum of products, multiplied out without minimization, would have more
  than 256 product terms, and
- the XOR form, counting one more term for each operand, is smaller than
  that sum would be after minimization. `cupl` does not minimize the sum to
  find out; it takes the smaller of two bounds: the number of terms
  multiplied out, and 2^(v-1) for an equation of v variables, which no
  function of v variables exceeds.

Every other equation is multiplied out as before, so a design without such
an equation gets exactly the PLA it got before. GAL, PAL and the other
devices that `cupl` fuses itself are not affected.

To get the XOR form, `cupl` moves every XOR to the top of the equation:
AND distributes over XOR, `a # b` is `a $ b $ a & b`, and a negated XOR
becomes a constant 1, which goes into the operand whose complement is
smallest. Operands that are the same cancel. A part of the equation whose
XOR form would not be smaller than its sum of products stays one operand
and is multiplied out. Each operand is then minimized on its own.

If the fitter cannot fit the design with XOR kept, `cupl` compiles the
design again with every XOR multiplied out and runs the fitter on that, so
a design that fits multiplied out always fits. A design that fits neither
way takes as long to report so as it did before the XOR form existed.

## Choosing the form

The XOR form is smaller than the sum of products, but it is not always the
better fit: an operand that is a sum of several products may need a
macrocell of its own where the multiplied-out sum would not, or the fitter
may find a smaller cover of the sum than the bounds above suggest. By
default (`auto`), when `cupl` writes an equation in XOR form, it fits the
design both ways and keeps the better result:

1. the one with fewer macrocells;
2. with as many macrocells, the one with fewer product terms;
3. with as many terms, the one with the shorter worst-case delay: the
   latest arrival at an output pin, or with the setup time at a register.
   The fitter computes it from its timing model of the device, whether or
   not the report shows path delays;
4. with the same delay, the multiplied-out form.

The macrocells and product terms are those of the fit report (`Total
Nodes+FB/MCells` and `Total Pts` of the ATF150x fitters, the `Logic:` line
of `xc95fit`). If only one form fits, `cupl` keeps that one. The files of
the first fit (the `.jed`, `.fit`, `.tt2`, `.doc` and every other file of
the design) are kept in memory while the second one is made, and are put
back when the XOR form is the better one. The screen and the end of the
kept `.fit` report then say what was compared:

```text
XOR form: 13 macrocells / 78 terms; multiplied out: 24 macrocells / 56 terms; keeping the XOR form (fewer macrocells).
```

The delays are shown only when they decide. Multiplying out can take
`cupl` a long time where the sum of products grows exponentially, as for
the parity of many inputs, and the fitter longer still. The second compile
is therefore given a fixed amount of work in the expansion (a count of its
steps, the same on every machine), a little short of what the parity of 12
inputs needs; past that it is given up and the XOR form is kept
(`multiplied out: too large, not fitted`). Comparators, adders and
other XOR logic of ordinary designs typically stay well below it. If the
second compile fails for another reason, the XOR form is kept as well
(`multiplied out: does not compile`).

A design whose equations are all multiplied out anyway is compiled and
fitted once, as before, and its outputs do not change.

The choice is made per design, not per equation; both fits take the same
equations, one with the XOR form where `cupl` would write it, the other
with every XOR multiplied out.

### Settings

The design can choose the form with a property that `cupl` reads itself:

```text
PROPERTY FUSECRAFT { xor_form = off; };
```

The environment variable `FUSECRAFT_PLA_XOR` takes the same values and,
when it is set, overrides the property, so that a test or a script can
compile every design one way. An unknown value of the variable is ignored;
an unknown item or value of the property is reported as a warning and
ignored.

| Value    | Effect                                                         |
|----------|----------------------------------------------------------------|
| `auto`   | The default: the XOR form where it is smaller, as above, and the better of the two fits. |
| `on`     | Every equation with XOR that has an XOR form of at least two operands is written in XOR form, whatever its size; one fit, multiplied out only if that one does not fit. |
| `off`    | Every XOR is multiplied out, for any fitter: the PLA as before the XOR form existed. |

`flat` and `always`, the names of earlier versions, are taken for `off`
and `on`.

The other fitters ignore `PROPERTY FUSECRAFT`: `cupl` copies it into the
fitter input like any property, and the fitters read only their own
vendor's (`ATMEL`, `XILINX`).

## What the fitters do with it

`fit1502`, `fit1504` and `fit1508` read `y.X1` ... `y.Xk` as buried
signals and build `y` from them. Operands that are single literals or
single products are put together in groups whose XOR, multiplied out, fits
in the five product terms of one macrocell; each group of more than one
operand becomes a buried signal of its own, and the groups are combined the
same way, level by level, until one function is left: `y`. An operand that
is a larger sum stays a signal of its own. The fitter then places the
operands and the groups as any other logic: a signal that is small enough
is folded into the macrocells that use it. A buried node in XOR form gets
no pin, and an output or node in XOR form that the design reads back is
read from its feedback, as any other.

A group can also use the XOR gate of its macrocell. The sum then takes the
operands whose XOR, multiplied out, has at most four product terms, and the
gate XORs one more operand into it, held in the fifth product term: an
input or pin, or the XOR of a group of the level before, which then has a
macrocell of its own. A group uses the gate only where that puts more
operands into the macrocell than a group without it, and the last level of
a register's input, or of a signal that has further functions, does not use
it. Each macrocell with the gate takes up to four new operands, so the
parity of 16 inputs takes 5 macrocells. A function that no longer has the
gate's form when the fitter places it is built as any other, and a design
that does not fit with the gates is fitted again without them.
`FUSECRAFT_FIT150X_XOR_GATE=off` leaves the gates out.

`xc95fit` builds the function of `y` from the functions of its operands and
maps it as any other output; its mapping finds the XOR in it.

A PLA written by another program never has more than the `.X1`/`.X2` pair,
which both fitters read as before.
