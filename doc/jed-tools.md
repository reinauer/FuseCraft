# JEDEC inspection, editing and equivalence

`jedinspect`, `jededit`, `jedcompare`, `jedsim` and `jed2svf` use
FuseCraft's shared JEDEC reader. `jedcompare` and `jedsim` also use csim's
device decoder, binder and evaluator. The command-line tools also include the
`jed2pld` compatibility converter and `jed2atf`, which converts MAX 7000
programming files into ATF150x fuse maps. `jedinspect`, `jedcompare` and `jedsim` never modify
their input files or create simulation output files; `jededit` writes the
file it is told to write and nothing else.

## Inspecting a fuse map

```sh
jedinspect design.jed
jedinspect --fuses 0:64 design.jed
jedinspect --diff revised.jed design.jed
jedinspect --json --diff revised.jed --limit 16 design.jed
```

The summary includes the fuse count, counts of zero and one bits, QP pin
count (zero if absent), calculated fuse checksum, presence of a C field,
STX/ETX framing, transmission checksum status, and design text.
`--fuses START:COUNT` prints a range of
zero-based fuse addresses. A zero bit is an intact link; a one is a blown
link. No device library is needed, so inspection works for any architecture
within the shared reader's limit of 4,000,000 fuses.

The reader verifies a C field when present, checks fuse bounds and missing
states, and refuses a file with neither ETX nor a fuse checksum. It accepts
the same fuse-record formatting variations as csim. The inspector additionally
verifies a nonzero transmission checksum. A missing checksum is accepted and
reported as absent; `0000` disables verification and is reported as disabled.
A nonzero checksum requires both STX and ETX. Security settings, notes and
test vectors are not interpreted. Inspection does not establish that a map
implements a valid device configuration.

The transmission checksum is the low 16 bits of the sum of the stored bytes
from STX through ETX, inclusive, with each byte's parity bit excluded. Line
endings are counted as stored: CR LF contributes two bytes, and LF alone
contributes one. This follows the [Data I/O transmission checksum
definition](https://deramp.com/downloads/mfe_archive/060-Standards%20and%20Specifications/Hex%20Data%20Formats/Translation%20Formats.pdf#page=34).
The trailer must contain exactly four contiguous ASCII hexadecimal digits.
ASCII whitespace may separate it from ETX and follow it; one final DOS
Ctrl-Z is also accepted. Empty or whitespace-only trailers, optionally ending
in Ctrl-Z, are absent. Partial digits, extra digits, embedded NULs, or other
trailing text are malformed and rejected, including after `0000`.

These transmission checks apply to `jedinspect`, including both inputs to
`--diff`. The shared reader records the status without rejecting a map:
`csim` and `jedcompare` retain their existing fuse-data admission rules.

`--diff` compares fuse states and lengths, including signature bits. It
ignores design text, QP and record formatting. Missing fuses in a shorter
file are differences, shown as `-` in text or `null` in JSON. At most 64
differences are listed by default; `--limit N` changes that bound, and zero
prints only the count. The total count always covers the complete maps.

`--json` emits one object, with optional `range` and `comparison` members.
`comparison.count` is the total difference count;
`comparison.truncated` says whether the listing was limited. Non-ASCII
bytes in strings are escaped as `\u00XX`, preserving byte values even for
design text that is not UTF-8. Text output escapes non-ASCII and control
bytes in the design heading, except tabs and newlines.

Both the main JSON object and `comparison` include
`transmission_checksum_status` (`verified`, `disabled` or `absent`),
`transmission_checksum` (the recorded hexadecimal value or `null`), and
`transmission_checksum_computed` (the calculated value or `null` without
complete framing). `transmission_checksum_checked` is true only for a
verified nonzero checksum. Invalid input produces a diagnostic and no JSON
object, as for a bad fuse checksum.

Exit status is 0 for successful inspection or equal fuse maps, 1 for
different fuse maps, and 2 for invalid arguments, malformed input or an
I/O error. Equality here describes the fuse data only.

`jedinspect --config [--device PART] FILE` prints the configuration of an
ispMACH 4000 map instead; see
[ispMACH 4000 configurations](#ispmach-4000-configurations).

### Altera programming streams

```sh
jedinspect --pof --json --fuses 0:64 design.pof
jedinspect --pof --diff revised.pof design.pof
```

Use `--pof` for the single tag-17 programming stream in the
[MAX 7000](#altera-max-7000) and [MAX 9000](#altera-max-9000) packages
below. The reader checks the packet sequence, device geometry and file CRC. Offsets count low bits first within each byte. The fuse sum
and comparison exclude padding after the last programming bit.
`pof_crc` and `pof_security` report the file CRC and security field
separately. A matching stream can have different metadata and security
settings. Inspection alone does not establish logic equivalence.

### XACT 5.0 programming files

```sh
jedinspect --xepld xc7336pc44 design.jed
jedinspect --xepld xc7336pc44 --diff design.prg design.jed
```

Use the explicit die and package for XACT MAKEJED files and MAKEPRG
Intel HEX files. XC7318 and XC7336 share the same raw identifiers.
The reader accepts XC7318 and XC7336 PC44, XC7354 PC44/68/84,
XC7372 PC68/84, XC73108 PC84/PQ160/PG144/BG225 and XC7236A PC44.
It rejects missing, duplicate or unexpected programming addresses,
invalid checksums and mismatched identifiers. XACT 5.0 generated an
invalid Intel HEX checksum for the BG225 package identifier in both
test designs. Those raw images are rejected.

The reported count and range offsets cover populated words in ascending
address order, low bit first. `xepld_qf` in JSON preserves the nominal
size separately. XACT uses word addresses in L records, with two byte
planes for XC73108. The displayed checksum is the XACT C value for
these words. Compare the two containers with `--diff`. This checks
programming data only. See [XEPLD readback](#xepld-readback) for logic recovery.

## Editing a fuse map

```sh
jededit --normalize -o clean.jed design.jed
jededit --set 2048,2050-2053 --clear 100:4 -o patched.jed design.jed
jededit --toggle 5 --security 1 --in-place design.jed
jededit --standard-header --drop-notes --drop-vectors -o release.jed design.jed
```

`jededit` reads a fuse map, applies the requested changes and writes the
map again in canonical form. A fuse list is a comma-separated list of
zero-based fuse numbers, inclusive ranges `A-B` and runs `START:COUNT`.
`--set` blows fuses (1), `--clear` restores them (0) and `--toggle` inverts
them; these options may be repeated and are applied in the order given.
Signature and user electronic signature fuses are ordinary fuses here. A
fuse number at or beyond the fuse count (QF) is an error; the map never
grows. `--security 0|1` writes the G field. `--normalize` asks for the
rewrite alone; a call with no change and no formatting option is a usage
error. The summary names the fuses that changed, the fuse checksum before
and after, and the transmission checksum written:

```text
3 fuses changed (set 2, cleared 1); C 1A2B -> 1A3C; transmission 7F01
```

The output has the layout cupl writes, so a cupl file, and one to which
`csim -j` has added test vectors, comes back byte for byte:

1. STX and the design specification as read;
2. `QP` (if the input has one), `QF`, any other `Q` field such as `QV`, the
   first `G` field and `F0`;
3. `L` fields of 32 fuses at multiples of 32, addresses zero-padded to five
   digits or more when the fuse count needs them; fields without a blown
   fuse are left out (`F0` covers them);
4. the fuse checksum `C`;
5. every other field of the input (`N` notes, `P` and `V` test vectors,
   `J`, `E` and anything else) in the order read, without reformatting
   except that the field letter becomes upper case;
6. `*`, ETX and the transmission checksum.

Lines end in CR LF, as cupl writes JEDEC files on every platform; `--lf`
writes LF alone. The transmission checksum is computed over the bytes
written, so it matches the line ends chosen. A `0000` checksum (checking
disabled) is replaced with the computed value unless `--keep-disabled` is
given. `--width N` sets the fuses per `L` field and `--full` writes the
fields without blown fuses as well. Text before STX or after the
transmission checksum is not kept. `jededit` writes no time stamp.

The input is read as by `jedinspect`: lower-case field letters, a missing
STX, ETX or QF, an `F1` default and any distribution of `L` fields are
accepted, and the C field must match the fuses. A wrong transmission
checksum only produces a warning, since the file written gets a new one.

`--standard-header` rewrites the header items of the design specification
(`Name`, `Partno`, `Revision`, `Date`, `Designer`, `Company`, `Assembly`,
`Location`) the way cupl writes them: all eight in this order, each label
padded to 16 columns, in place of the first item found or at the end of the
text. A line counts as an item when it starts with the keyword, in any case,
followed by a blank, the same rule csim uses to compare them with a `.si`
file. Other lines stay as they are.

Test vectors describe the pin behavior of the fuses they were made for.
When fuses change and `V` fields remain, `jededit` warns that they were not
checked against the new map; `--drop-vectors` removes the `V`, `P` and `QV`
fields. `--drop-notes` removes the `N` fields.

`jededit --config CFG -o OUT` writes a new ispMACH 4000 map from a
configuration instead of reading one; the edits above then apply to it.
See [ispMACH 4000 configurations](#ispmach-4000-configurations).

`-o OUT` refuses to overwrite the input file. `--in-place` writes a
temporary file next to the input and renames it over the input, so an error
leaves the input as it was; on POSIX systems the file keeps its permissions
and a symbolic link keeps pointing to the replaced file.

Exit status is 0 when the file was written, 1 for a usage error or a refusal
to overwrite the input (nothing is written), and 2 for unreadable or malformed input, a fuse out of range or an
I/O error.

## Checking pin behavior

```sh
jedcompare original.jed revised.jed
jedcompare -u share/fusecraft/fusecraft.dl -d g22v10 original.jed revised.jed
jedcompare --max-inputs 20 original.jed revised.jed
```

The comparator obtains an exhaustive truth table from csim for each map,
then compares physical pin levels for every assignment to the union of
their used inputs. An output's high-impedance state (`Z`) is distinct from
both zero and one, so output-enable differences are checked too. Different
product-term arrangements, unused fuses and signature bits can still give
equivalent pin behavior.

Every simulation row starts afresh. A successful comparison requires a
complete table with determinate outputs; identical unknown values never
count as proof. The default bound is 16 combined used inputs (65,536
assignments), adjustable from 0 through 20. Exceeding the bound produces an
inconclusive result, unless `--wide` (see [Beyond the input
limit](#beyond-the-input-limit)) proves the maps without the bound, or
`--sample` (see below) asks for random input sequences instead; their
absence of differences is not a proof.

csim's JEDEC reader, which gives the truth tables, reads no POF files
and none of the devices whose readers build a logic graph (MAX 7000,
MAX 9000, MAX 5000, classic EPLD, ispLSI, XC7300, FLASH370, Ultra37000,
CoolRunner-II). Where it cannot read one of the two maps at all, both
are read as `--sequential` and `--registers` read them and proven by
input cubes, as `--wide` proves them, whatever the number of inputs. A
POF can so be compared with itself, with another POF or with a JEDEC
file of another device (`jedcompare original.pof converted.jed`). A
map with registers or latches stays inconclusive here (`storage`), as
the default check is combinational; `--sequential` or `--registers`
compares it.

For example, comparing AND with OR reports a reproducible counterexample:

```text
Not equivalent: P23 is 0 versus 1
Inputs: P2=1 P3=0
```

The device library is located as for cupl/csim, or selected with `-u`.
Device detection uses the JEDEC heading, fuse count and QP; `-d` overrides
it for both files. An explicit mode that disagrees with the mode fuses,
or a QP value that disagrees with the selected package, is rejected.
Adjacent `.pld`, `.abs` and `.si` files are never consulted: pin numbers
and electrical polarity come from the fuse map and library alone.

Current proof scope:

- Named ispGAL16Z8 DIP and PLCC maps in registered, complex and simple
  modes. Either TC fuse value permits the same normal logic operation;
  TC selects held versus released outputs only during programming or
  diagnostics. These serial programming and diagnostic protocols are
  outside normal JEDEC logic simulation.
- ATV5000 maps, including the four regional buses, universal feedback,
  shared sums, all 128 D/T registers, asynchronous controls and input
  latches. Unused storage is excluded from the decoded circuit so pure
  combinational maps support exhaustive truth-table comparison; use
  `--sequential` for retained registers, latches or output feedback.
  Initial latch values are conservatively unknown because the specified
  register power-up reset does not establish a latch reset value. A
  reachable output that still depends on that value makes the comparison
  inconclusive.
- GAL16VP8 and GAL20VP8 maps in simple, complex and registered modes,
  including GAL20VP8 PLCC. In simple mode a center cell with AC1=1 is
  an undriven pin if all its product rows are false (disabled or
  contradictory), as in compiler output for an unused center output;
  center AC1=1 with live rows has unverified behavior and is reported as
  unsupported.
  Polarity, AC1 cell selection, AC2 output-buffer
  selection, all product-disable bits, output enables and feedback are
  decoded. Open-drain high outputs release the pin. Sequential comparison
  handles registers and physical output feedback; disabled registered
  outputs retain their internal feedback. Raw Q resets low, making the
  initial output high or released, independently of programmed polarity.
- Simple combinational PAL10L8/H8, PAL12L6/H6, PAL14L4/H4 and PAL16L2/H2
  maps. A device name in the JEDEC heading or `-d` is required: L/H output
  polarity is fixed in silicon and cannot be inferred from fuse count or
  contents. `csim -fl p10l8 design` also accepts a positional device name.
- Programmable-polarity `p10p8`, `p12p6`, `p14p4` and `p16p2` catalog
  maps, including their `v` views. A device name is required. These are
  combinational outputs without feedback or output enables. The `v`
  views double the product allocation and require the catalog's fixed
  mode-bit pair `1,0` for each output; other encodings are rejected.
- GAL18V10 maps (`g18v10`) with 3540 fuses, or 3476 without the
  signature. A device name is required. Each output cell is registered
  or combinational with programmable polarity and its own enable term;
  registers clock on pin 1, start with Q low, reset asynchronously and
  preset synchronously from shared terms, and feed Q-bar back.
  Combinational cells feed back their pin.
- PAL16P8V, PAL16RP4V, PAL16RP6V and PAL16RP8V catalog maps (`p16p8v`,
  `p16rp4v`, `p16rp6v`, `p16rp8v`) with 2072 fuses. A device name is
  required. They decode the PAL16P8/RP4/RP6/RP8 array: per-output
  polarity, enable products, rising-edge registers on pin 1 with the
  shared active-low enable on pin 11, register Q-bar feedback and pad
  feedback. Each output's two mode bits must be `0,0`. The register
  power-up state is undocumented and starts unknown, so sequential
  comparison of registered maps is inconclusive without raw-Q preloads.
- TIEPAL10H16ET6 maps (`p1016et6`, `p1016et6lcc`) with 1542 fuses. A
  device name is required. Six latches, transparent while /LE is low,
  with polarity fuses 1536-1541 (intact = active low) and a shared /OE;
  the latches feed the array also while the outputs are released. They
  start unknown, so sequential comparison needs latch preloads.
- Intel 85C508 maps (`pc508`) with 256 fuses. A device name is required.
  Eight latches, each fed by one NAND product term, follow their data
  while ALE (pin 15) is high; the outputs are always driven and have no
  feedback. They start unknown, so sequential comparison needs latch
  preloads.
- MMI MegaPAL maps (`p32r16`, `p32r16lcc` with 8466 fuses, `p64r32`,
  `p64r32pga` with 33316). A device name is required. Output pairs
  share sixteen steered terms, banks of eight registers may be bypassed
  (then their feedback reads unknown), and the registers start low.
  Sequential comparison holds /PL inactive and explores /PS (PAL64R32);
  use `--preload-left`/`--preload-right` for other starting states.
  `p64r32pga` maps whose live terms read inputs 29-32 are refused: their
  PGA pins are not documented. See "MMI MegaPAL banks, preload and
  reset" in [device-implementation.md](device-implementation.md).
- PAL18L4, PAL20L2 and PAL20L10 maps, including `lcc` and `mlcc`
  packages. A device name is required. The first two have dedicated
  active-low outputs with 6/4/4/6 and 8/8 product allocations and no
  feedback. PAL20L10 has ten outputs with one enable and three data
  terms each; its middle eight cells feed the physical pad back to the
  array. A released pad can be driven externally without assuming a
  pull-up. These maps support combinational equivalence.
- Fixed PAL16L8/R4/R6/R8 and PAL20L8/R4/R6/R8 maps, with DIP pin numbering,
  PAL16 `alcc`, and PAL20 `lcc`/`mlcc` variants. Active-high PAL16H8 maps
  use DIP numbering. These need a device name in the heading or
  `-d`: their 2048/2560 array fuses encode neither register allocation nor
  polarity. Combinational cells have seven data terms and an enable term;
  registered cells have eight data terms, a rising-edge clock and shared
  active-low output enable. Register feedback remains available while the
  pin is disabled. Registers start unknown; sequential proof requires
  explicit known or symbolic raw-Q preloads for observable initial state.
- PAL24L10/R4/R8/R10 maps. A device name selects the fixed allocation
  of ten output cells within the common 3840-fuse map. Combinational
  cells have seven data terms plus an enable; registered cells have
  eight data terms, a rising-edge clock on pin 1 and shared active-low
  enable on pin 15. Raw Q resets low, so registered physical outputs
  start high. Register feedback is independent of the output enable;
  combinational feedback follows the pad. Known or symbolic preloads
  are available for sequential comparison.
- PAL19 R/T maps: `p19l8r/t`, `p19r4r/t`, `p19r6r/t`, `p19r8r/t`
  and their `lcc` packages. A device name is required: all 16 interfaces
  have 2443 fuses, comprising a 38-column, 64-row array and 11 independent
  input-storage bypass selections. R inputs capture on rising INCLK;
  T inputs are transparent at low INLE. Input and output storage starts
  unknown. Selected input storage requires sequential analysis, with
  `R<pin>` input-register or `L<pin>` input-latch preloads as needed.
- PAL16LD8 and PAL16HD8 maps have eight data terms per dedicated output,
  no output-enable term, and six physical output-feedback taps. They use
  the 2048-fuse array and require a device name to select their fixed
  output polarity. These devices have no storage; feedback networks can
  be checked with sequential mode's combinational settling.
- PAL20RP maps in DIP and `lcc` packages: older `p20rp4/6/8` interfaces
  have eight outputs and 2568 fuses; enhanced `p20rp4a/6a/8a/10a` interfaces
  have ten outputs and 3450/3370/3290/3210 fuses respectively. The names
  select distinct maps and cannot be substituted for each other. Per-cell
  polarity, register clocks, combinational enables and disabled-register
  feedback are decoded. Enhanced registers reset raw Q low and put the
  polarity XOR before D, so all registered pads start high. Older catalog
  interfaces retain unknown startup and post-register polarity. All 14
  require a device name; sequential proofs accept raw-Q preloads.
- PAL20RA10 and GAL20RA10 maps: `p20ra10`, `p20ra10lcc`,
  `p20ra10slcc`, `p20ra10mlcc`, `g20ra10` and `g20ra10lcc`.
  A device name is required, since the 28-pin package maps differ.
  Decode all ten cells' data, polarity, clocks, asynchronous reset/preset,
  local/global enables and physical pad feedback. GAL signatures may be
  omitted. Registers reset raw Q low; `csim -f` also accepts parallel
  preload through the dedicated preload pin with the outputs disabled.
  Permanently asserted reset and preset select combinational bypass.
- PAL20S10 and PAL20RS4/8/10 maps, including `lcc` and `mlcc` packages.
  Shared product terms, polarity, enables, registers and feedback are
  decoded. A device name is required. Registers reset raw Q low and use
  rising-edge clocks; disabled outputs retain register feedback.
  Sequential comparison accepts known or symbolic raw-Q preloads.
- ECL PAL10H20P8 maps, named `p1020p8` for DIP24 or `p1020p8lcc` for
  PLCC28. All eight outputs have programmable polarity and physical pad
  feedback. Each pair shares eight product terms exclusively; a live
  term routed to both outputs is rejected. An empty sum still drives
  its output because these cells have no output enables. Use sequential
  comparison when physical output feedback is present.
- PAL1016RM4 maps with an explicit `p1016rm4` name and DIP24 pinout.
  Four D registers have programmable polarity before D and asynchronous
  active-high reset on pin 1. The left bank clocks from pin 9 OR pin 13;
  the right bank clocks from pin 16 OR pin 13. A clock held high suppresses
  pulses on the other input of its OR gate. All outputs remain driven.
  Startup is unknown; sequential comparison accepts explicit or symbolic
  raw-Q preloads. Other packages and latch variants remain unsupported.
- SP/RSP catalog maps: `p16sp8`, `p16rsp4`, `p16rsp6`, `p16rsp8`,
  `p20sp8`, `p20rsp4`, `p20rsp6`, `p20rsp8`, and the four PAL20 names
  suffixed with `lcc`. Each pair's terms may feed either output, both,
  or neither. The decoder uses the catalog's row addresses, polarity,
  register allocation, clock, enables and feedback. Startup remains
  unknown as specified by these interfaces; sequential comparison needs
  known or symbolic raw-Q preloads when initial state is observable.
  A device name is required. PAL20RSP8 shares its 2696-fuse count with
  PEEL18CV8; an unnamed map selects PEEL18CV8 only with `QP20`.
- PAL22RX8 maps (`p22rx8`, `p22rx8lcc`), with 3616 fuses. Each cell XORs
  one product with an eight-product OR sum before its optional D register.
  The decoder includes independent output enables, global asynchronous
  preset/reset, and registered or physical-pad feedback. Registers reset
  raw Q low independently of the XOR path, making enabled registered
  outputs high at startup. Known and symbolic raw-Q preloads are supported.
- GAL20XV10 maps in both global modes and packages, with or without the
  signature. OR/XOR data paths and output enables are decoded. Registered
  outputs and physical feedback are supported by `--sequential`, including
  explicit raw-Q preload states.
- Combinational GAL16V8, GAL20V8, GAL22V10, GAL26CV12 and PAL26V12 maps, including decoded PLCC
  packages and a GAL22V10 map without its signature fuses.
- ATF1502AS/1504AS/1508AS maps in the fitter's supported packages,
  including internal feedback, foldback, product-term cascades and output
  enables. Use `--sequential` for registers and for latches built from
  logic. These use the built-in wiring tables. The loader recognizes
  both the native `Device f1504plcc44` heading and programmer headings
  such as `JEDEC file for: ATF1504 PLCC44`. If the heading omits the
  package and QP is ambiguous, supply `-d f1504plcc44` or the appropriate
  device name. ATF1502BE, ATF1504BE and ATF1508BE
  maps use distinct built-in configuration layouts. A macrocell whose
  output-enable select picks product term 5 (S0-S2 all set, S17 clear)
  while that term stays in the sum (S14 clear) is rejected with its name
  and pin: the device does not define that enable. Some fitters write it
  for macrocells that hold buried logic behind an unused pin; clearing
  those three select bits with `jededit` disables that pin's output.
- XC9500XL maps (XC9536XL, XC9572XL, XC95144XL, XC95288XL) and XC9500
  maps (XC9536 to XC95288), described in
  [XC9500XL fuse maps](#xc9500xl-fuse-maps). Use `--sequential` for
  registers and for latches built from logic.
- ispMACH 4000 maps (LC4032 to LC4512 in their V, B, C, ZC and ZE
  variants), described in
  [ispMACH 4000 fuse maps](#ispmach-4000-fuse-maps). Use `--sequential`
  for registers, latches and the ZE input holds.
- GAL24V10 maps in simple, complex or registered mode, including maps
  without signature fuses. Use `--sequential` for registers or feedback.
- Matching physical pin interfaces. A different pin count or input/output
  role is reported as an interface difference; pins are not remapped. A
  pin that one map reads and the other leaves unused is driven for both,
  and the logic decides: a map whose logic for an input cancels out, so
  that its fuses do not read the pin, matches one that reads it to no
  effect.
- Binary external inputs and logical output levels, including high
  impedance. Timing, hazards, programming/security settings and analog
  behavior are outside the comparison.
- PAL18G8 (`p18g8`) maps with 2624 fuses. All 16 modes independently
  select output polarity, register bypass, pin/product-term OE and
  Q-bar/physical-pin feedback. An enabled Q-bar path retains its register
  even in combinational output mode. Sequential comparison includes
  those hidden registers, raw-Q startup and independent preloads.
- PAL20G10 maps with 3990 fuses through `p20g10`, `p20g10lcc`,
  `p20g10slcc` and `p20g10mlcc`. Specify the package name explicitly.
  All eight macrocell modes include selectable polarity, registered or
  combinational output, and pin or product-term OE. Register feedback
  uses Q-bar independently of output polarity and OE; combinational
  feedback observes the physical pin. Power-up clears raw Q, and
  sequential proofs accept independent raw-Q preloads.
- PLC16V8 and PLC20V8 maps through the `f16v8`/`f20v8` names and their
  `d`/`s` compiler views. All four macrocell modes are decoded, including
  input-only and fixed-output cells. Registers reset raw Q low and feed
  back Q-bar while their outputs are disabled. Pin 1 is the shared clock;
  pin 11/13 is the active-low global OE. Their configuration bit can make
  both pins logic inputs. Sequential proofs accept raw-Q preloads.
- PLC18V8Z maps through the `f18v8z`, `f18v8zd` and `f18v8zs` names.
  The decoder reads all four macrocell modes independently of the selected
  compiler view. Register reset/preset, global clock/enable selection and
  feedback are included; use sequential mode for registers or feedback.
- M16V8 maps through `m16v8a` and its `s`/`c`/`r` views. The catalog's
  simple, complex and registered modes use 3136 fuses, or 3120 without
  the signature. Each row interleaves 32 AND and 16 OR fuses. The decoder
  includes output polarity, feedback, term/global OE and the catalog's
  raw-Q startup state. Sequential proofs accept independent preloads.
  Settings outside these modes, including OR routes outside the catalog's
  cell row groups, are rejected rather than ignored.
- PAL18P8 (`p18p8`) maps with 2600 fuses, programmable polarity and local
  output enables. PAL18U8 (`p18u8`) maps with 2688 fuses; specify its name
  because another architecture shares that fuse count. U8 decodes all
  combinations of output mode, polarity and local/global enable. Registers
  start with raw Q low and feed back Q-bar; combinational cells read the
  pad. Asynchronous reset, synchronous preset and raw-Q preloads are
  included. Physical feedback and registers use sequential mode.
- PAL18V8 (`p18v8`) maps with 2752 fuses. Output polarity, register or
  pad feedback, asynchronous reset and synchronous preset are decoded.
  Registers and feedback use sequential mode, including raw-Q preloads.
- PEEL18CV8, PEEL20CG10, PEEL22CV10Z and the `p22cv10lcc` catalog map.
  A PEEL20CG10 map with `QP28` uses the PLCC numbering of `p20cg10lcc`.
  Registers, hidden register feedback and physical output feedback use
  sequential mode. Hidden storage is listed by `--list-state` and accepts
  raw-Q preload values. The 22CV10Z standby option does not change logical
  results; its wake-up delay is outside the model.
- The default mode rejects registers, power-down state and physical output
  feedback. Use sequential mode for these designs and for ATF750/ATF2500
  maps with buried registers. Invalid active routing configurations are
  rejected.

Enhanced PAL20RP geometry, polarity and package numbering follow AMD's
1988 Programmable Logic Handbook/Data Book, pages 5-295, 5-298 and
5-300 through 5-303. Tests encode rows and column pairs independently,
exercise both polarities, and check clocked feedback with disabled pads.
The older eight-output RP interfaces model their catalog layouts; they
are not aliases for the manufacturer's enhanced ten-output devices.

PAL19 input-storage selectors, array routing and control polarity follow
TI's [1988 Programmable Logic Data Book](https://bitsavers.trailing-edge.com/components/ti/_dataBooks/1988_TI_Programmable_Logic_Data_Book.pdf),
pages 2-169 through 2-190. Tests encode maps independently of the compiler,
exercise every product row and input selector, and check both feedback
paths with output buffers enabled and disabled. Compiled ABS and JEDEC
traces also cover both packages and every stored input. This is simulator
validation; it does not establish operation on physical devices.

PAL22RX8 routing and register behavior follow AMD's
[1988 PAL Device Data Book](https://ftpmirror.your.org/pub/misc/bitsavers/components/amd/_dataBooks/1988_AMD_PAL_Device_Data_Book.pdf),
pages 5-87 through 5-94. Independent maps test both XOR operands, all
bypass combinations, asynchronous controls and feedback. D, T and J/K
behavior uses the same D-register data path; T and J/K functions are
synthesized by the product terms, without separate register-type fuses.

PAL18L4, PAL20L2 and PAL20L10 geometry follows AMD's
[1988 PAL Device Data Book](https://ftpmirror.your.org/pub/misc/bitsavers/components/amd/_dataBooks/1988_AMD_PAL_Device_Data_Book.pdf),
pages 5-118, 5-155 and 5-156. Independent maps exercise each physical
row and column, both LCC package conventions, output enables and pad
feedback. Compiled ABS/JEDEC checks cover every output and both source
polarities. These tests validate simulation, not physical programming.

PAL24 geometry, register allocation and startup follow AMD's
[1990 PAL Device Data Book](https://ftpmirror.your.org/pub/misc/bitsavers/components/amd/programmable_logic/1990_AMD_PAL_Device_Data_Book_Bipolar_and_CMOS.pdf),
pages 2-282 through 2-298. Independent maps check every row and column,
both kinds of feedback, startup, raw-Q preloads and equivalent or changed
maps. Compiled ABS and JEDEC traces cover every output and both source
polarities. These checks validate simulation, not physical programming.

Fixed PAL16/20 geometry, output cells and package numbering follow the
[TI Programmable Logic Data Book, pages 2-3 through 2-22](https://bitsavers.trailing-edge.com/components/ti/_dataBooks/1988_TI_Programmable_Logic_Data_Book.pdf).
The supported names are `p16l8`, `p16r4`, `p16r6`, `p16r8`, `p20l8`,
`p20r4`, `p20r6`, `p20r8`, the four PAL16 names suffixed with `alcc`,
and the four PAL20 names suffixed with either `lcc` or `mlcc`. The alternate
pinouts follow the [AMD PAL Device Handbook, pages 2-6 and 2-168](https://bitsavers.trailing-edge.com/components/amd/programmable_logic/1993_AMD_PAL_Device_Handbook.pdf).
The `p16h8` interface follows the active-high output diagram in the
[AMD Programmable Array Logic Handbook, page 2-14](https://bitsavers.trailing-edge.com/components/amd/programmable_logic/1984_AMD_Programmable_Array_Logic_Handbook.pdf).
Package numbering and fixed output polarity cannot be inferred from QF.

The steering PAL cells and package diagrams follow the
[AMD PAL Device Data Book, pages 5-103 through 5-112](https://ftpmirror.your.org/pub/misc/bitsavers/components/amd/_dataBooks/1988_AMD_PAL_Device_Data_Book.pdf).
The supported names are `p20s10`, `p20rs4`, `p20rs8`, `p20rs10`, and
each name suffixed with `lcc` or `mlcc`. Fuse addresses use the catalog's
AND rows and two-column steering records. A cleared steering fuse
connects a term; a live term connected to both outputs is rejected because
sharing is mutually exclusive. An output with no connected terms has a
false sum. Polarity precedes the register D input; output and feedback
use Q-bar, so reset drives an enabled registered pin high in either
polarity. The decoder supplies this documented reset in its private
simulation image; the catalog's unspecified startup field is unchanged.
The RS4 MLCC entry has a 3338-bit catalog length but its last steering bit
is 3329. The decoder accepts both 3330-bit maps and that catalog form;
the extra eight bits have no modeled logic effect. Other map lengths
must match their named entry. These are logical simulation checks, not
physical programming verification.

The VP8 decoder follows the
[Lattice GAL16VP8](https://www.latticesemi.com/api/document/download?id=109)
and [GAL20VP8](https://www.latticesemi.com/api/document/download?id=116)
data sheets, pages 4 through 9. SYN/AC0 select the global mode; AC1 selects
input/output or registered/combinational cells where that mode permits
it. AC1 has no effect in complex mode. Simple-mode decoding supports
AC1=0 for the two center outputs, as shown in the documented configuration.
With AC1=1 the output is off and simple mode routes no array column from the
pin, so a center cell whose product rows are all false (disabled or
contradictory) is decoded as an undriven pin. Ordinary compiler maps that
leave a center output unused have that form; the catalog defaults are
retained. AC1=1 with live rows is unverified and reported as unsupported.
Complex and registered modes do not have this restriction. AC2 independently selects a totem-pole output (one) or
open drain (zero). The signature does not affect logic.
`csim_gal_vp8` tests each data row and dedicated input literal, all polarity
and buffer combinations, mode-dependent AC1 selection, each product-disable
bit, output enables, every available feedback pin, package and mode rejection,
compiled ABS/JEDEC behavior, and equivalence/counterexample results.

PAL10H20P8 follows the
[AMD PAL Device Data Book, pages 5-386 and 5-388](https://ftpmirror.your.org/pub/misc/bitsavers/components/amd/_dataBooks/1988_AMD_PAL_Device_Data_Book.pdf).
Its 32 rows have 40 input columns, followed by eight polarity bits and
64 steering bits. A cleared polarity bit selects positive output polarity;
a cleared steering bit connects the term to that output. The decoder
retains the catalog's fuse addresses and requires an explicit device name.
`csim_pal_ecl` covers every input literal and product-row destination,
every polarity combination, physical feedback, disconnected and invalid
routing, package selection, compiled ABS/JEDEC vectors and equivalence
counterexamples. The simulator models logic levels without ECL voltages
or termination circuitry.

PAL18P8 geometry follows AMD's
[1984 Programmable Array Logic Handbook, pages 2-19 through 2-23](https://www.bitsavers.org/components/amd/programmable_logic/1984_AMD_Programmable_Array_Logic_Handbook.pdf).
PAL18U8 geometry, eight macrocell configurations, reset/preset and power-up
behavior follow AMD/MMI's
[PALC18U8Q data sheet, publication 10267 revision A, pages 3–5](https://datasheet.datasheetarchive.com/originals/scans/Scans-057/DSA2IH0017189.pdf).
The independent tests encode the numbered array diagrams separately from
the model and decoder; configuration-bank addresses follow the catalog's
selector records. This validates logical behavior and map consistency,
not programming voltages or propagation timing.

The `p18v8` array and macrocell behavior follow the TICPAL18V8 diagrams in
the [TI Programmable Logic Data Book, pages 2-260 through 2-262](https://bitsavers.trailing-edge.com/components/ti/_dataBooks/1988_TI_Programmable_Logic_Data_Book.pdf).
Fuse addresses come from the catalog's array and macrocell records; its
2752-fuse map is distinct from the PEEL18CV8 (`p18cv8`) map. TI also
specifies a 72-bit electronic signature word in the
[TICPAL18V8 data sheet, page 2-269](https://datasheet.datasheetarchive.com/originals/scans/Scans-001/Scans-0022965.pdf).
The catalog's array and selector fields occupy bits 0 through 2679,
leaving exactly 72 bits. This is consistent with signature storage, but
the data sheet does not establish its JEDEC address or bit order.
The compiler retains the catalog's disabled signature metadata.
`jedinspect --diff` includes all trailing bits; logical simulation and
equivalence ignore them. This is not validation of a device programming
algorithm or signature encoding.

PAL18G8 behavior follows the PLDC18G8 macrocell, configuration and array
diagrams in the [Cypress 1990 BiCMOS/CMOS Data Book, pages 4-26 through
4-31](https://bitsavers.trailing-edge.com/components/cypress/_dataBooks/1990_Cypress_BiCMOS_CMOS_Data_Book.pdf).
Its 72 rows have 36 columns, followed by four selector bits per cell.
C3 selects feedback independently of the output mode: zero selects Q-bar,
one selects the physical pin. C2 selects term OE when set, the opposite
encoding to PAL20G10. Hidden registers appear as `R21` through `R28` in
`--list-state`, corresponding to output pins 19 through 12. Their startup
and preload values describe raw Q; programming voltages and timing are
outside the logical model.

PAL20G10 behavior follows the PLDC20G10 macrocell diagrams, configuration
and package tables in the [Cypress 1994 Programmable Logic Data Book,
pages 2-39 through 2-45](https://bitsavers.trailing-edge.com/components/cypress/_dataBooks/1994_Cypress_Programmable_Logic_Data_Book.pdf).
The decoder uses the catalog's 44-column, 90-row array and 30 selector
fuses. It constructs a private cell view for all eight hardware modes,
including register/product-term OE and combinational/pin OE combinations
that the compiler does not normally emit. The DIP, JEDEC PLCC, standard
PLCC and LCC mappings have independent raw-map tests. Programming,
security and timing are outside the logical model.

### Sequential equivalence

```sh
jedcompare --sequential left.jed right.jed
jedcompare --sequential --max-states 100000 --max-transitions 10000000 left.jed right.jed
```

Sequential mode supports GAL16V8, GAL20V8, GAL20XV10, GAL22V10, GAL26CV12,
PAL18U8, PAL18V8, PAL22RX8, PAL26V12, PAL32VX10, PLC16V8, PLC18V8Z, PLC20V8, PAL18G8, PAL20G10, M16V8,
PAL19, PAL20RP, PAL20RA10, GAL20RA10, PAL24,
ATF750, ATF2500, ATF150x, XC9500XL and ispMACH 4000 maps. It explores reachable pairs of states from their configured
power-up values. It tries every binary assignment to the union
of used inputs at each state, including asynchronous controls and clocks.
Registers need not occupy matching macrocells or have matching counts.
Physical output feedback is included, along with output enables. Output
pins are not externally driven during comparison; an undriven feedback
pin needs a determinate pull or keeper value when its output is disabled.
ATF150x power-down retains
registers, clock history, output values and output enables; logical pin
keeper state is retained too.

Logic that feeds back on itself without a register in an ATF150x map (a
latch built from gates, such as `q = d & en # q & !en`, or two
cross-coupled gates) holds its level, as in
[XC9500XL maps](#xc9500xl-fuse-maps): each transition evaluates the logic
again, starting from the levels of the previous one, until no switch
matrix input, global output enable or foldback term changes, and all of
them take their new levels in the same round. The loop may run through a
macrocell's feedback, a pin read back (`.io`), a foldback term or
several macrocells. A loop starts unknown at power-up and stays `X` until
its inputs set it; one that finds no stable level, such as a ring of
inverters or a set/reset latch whose set and reset are released
together, reads `X`, which `jedsim` shows as `~X`. Power-down keeps the
loop's levels. A design with such a loop is stateful for `jedcompare`.

RA10 sequential comparison holds the dedicated preload pin inactive;
`--preload-left` and `--preload-right` select the initial raw-Q states.
Dynamic reset and preset asserted together produce a known bypass output
but unspecified stored Q. Such transitions make a proof inconclusive,
including release without a clock or a single reset/preset control.
An undriven disabled pad likewise has unknown feedback; no pull is assumed.
Permanently bypassed cells have no live register state.

PAL32VX10 maps (`p32vx10`, `p32vx10lcc`) have 9738 fuses and require an
explicit device name in the file or command line. Their ten registers
power up raw Q high. The decoder includes XOR data, synchronous reset,
asynchronous preset, live output bypass and independent Q-bar/pad
feedback. Bypass selects the data path while clock edges still update
storage; numbered aliases observe the same raw Q as their physical
registers. Even constant-bypass maps use `--sequential`, since this
decoder retains their physical registers. Known and shared symbolic
preloads apply to those ten `R<pin>` storage elements.

The first input assignment settles the power-up inputs. Subsequent
assignments use csim's binary-vector transition rules: register updates
are simultaneous, and derived clocks are processed until the circuit settles.
A clock pin that changes in an assignment changes after the other inputs:
a register whose data reads the clock pin loads the level from before the
edge, as for a `C` pulse in csim (the path through the array is slower
than the clock, and the registers need no hold time). A loop that holds
an unknown level is settled; one that leaves a known level and finds no
other is unstable. As for the CPLD loops, one that starts unknown stays
`X` until its inputs set it.
Inputs are simultaneous logical levels, without a timing or hazard model.
By default the comparison starts at power-up. To select other initial
storage values, first list the storage decoded from each map:

```sh
jedcompare --list-state left.jed
jedcompare --list-state right.jed
jedcompare --sequential --preload-left MC1=s,MC2=1 --preload-right MC5=s left.jed right.jed
```

`MC<n>` identifies ATF150x registers, `FB<b>_<m>` the register of
macrocell `m` in function block `b` of an XC9500XL or XC9500, `A_M<m>` that of
macrocell `m` in GLB `A` of an ispMACH 4000; `R<n>` identifies
registers in the other architectures. These names refer to raw register Q, before output polarity
and output enable, including buried registers. The listing gives the
configured power-up value of each storage element. Names are local to
each map and need not match between maps.

`L<n>` identifies the input or feedback latch at physical pin `<n>` on
PALCE16V8HD and ATV5000. Its value is the captured pin level. A latch and an
output register at the same pin are separate storage: `L4=s,R4=t` varies
them independently. An unknown initial latch value is listed as `X`;
preload it explicitly when proving behavior from a known or symbolic
initial state. An open latch follows its input during initial settling,
so its preload matters only while the latch is closed.

PAL26V12 maps decode both clock inputs, output polarity, independent register
and pin feedback, and shared asynchronous reset and synchronous preset. A
register used only for feedback behind a combinational output appears as
`R29` through `R40`, in macrocell order (pins 27 through 15, skipping 21).
These are simulation storage identifiers; the package still has 28 pins.

A preload value is `0`, `1`, a symbolic bit such as `s`, or its complement
such as `!s`. A shared name denotes the same bit on both sides. Every binary
assignment to the named bits is checked, so `MC1=s` and `MC5=!s` describe a
pair of registers with opposite encodings of the same initial state.
Different symbolic names vary independently. Storage omitted from the
preload list retain their configured power-up values. Preloading changes
storage before the first input-settling step; it does not clock the design
or apply reset/preset controls by itself.
Preload lists have no spaces and support up to 20 distinct symbolic bits.
Use the concrete initial assignments printed with a counterexample to
repeat that comparison. The sequential simulation API can also replay its
exact steps, including buried storage; csim's `.si` preload vectors address
only registers exposed by its pin/node interface.

Equivalence is reported only when every reachable pair and outgoing input
assignment has been checked. A difference includes a shortest input trace
starting at the selected initial state, with physical pin numbers and
levels. A preload counterexample identifies its initial symbolic assignment.
Indeterminate outputs or nonsettling controls return inconclusive, with
the shortest input trace and any preload assignment that reached the
problem. This trace explains the inconclusive result; it is not a proof
that the two designs differ.
Identical unknown values are not accepted as proof, except with
`--match-unknown` (below).

The defaults are 10,000 state pairs and 1,000,000 transitions. The maximum
limits are 1,000,000 states and 1,000,000,000 transitions. State exploration
buffers have a 512 MiB budget; decoded models and runtime overhead are
additional. All preload assignments share the same exploration budget.
The combined-input limit applies in both modes. Reaching any
limit returns inconclusive, even if every transition checked so far agrees.

Exit status is 0 only for proven equivalence within this scope, 1 for a
pin-interface difference or a counterexample, 2 for an error,
unsupported design, indeterminate output or exceeded exploration bound, and
3 when `--sample` replaced an exceeded bound and found no difference: not a
proof. The
proof is relative to csim's existing decoder and models; it is not an
independent validation of those models or a physical device test.

### Matching unknown levels

```sh
jedcompare --sequential --match-unknown original.pof recovered.pof
```

In a MAX 5000 or MAX 9000 map, a register whose clear and preset are
active together has an unknown level, as in the MAX+PLUS II simulator
(the device data gives no priority), and an output it feeds reads `X`.
Such a map cannot be equivalent to anything in the binary sense, not
even to itself. `--match-unknown` compares the three-valued behaviour
instead: an output that is `X` in both maps at the same step of the same
input sequence agrees, and the unknown register levels become part of
the explored state pairs. An output that is `X` in one map only, one
that does not settle, or one driven from outside while enabled is still
inconclusive. Equivalence then means that the maps agree wherever
either is known and are unknown at the same steps; it says nothing
about the level a device settles to when both controls are active.

### Combinational loops

A latch built from logic, such as `q = d & g # q & !g`, has no register:
its level lives in a loop of the logic. In the maps of the devices that
`jedsim` decodes to logic (MAX 7000, MAX 9000, MAX 5000, the classic
EPLDs, ispLSI 1000, XC7300, FLASH370, Ultra37000 and CoolRunner-II),
`--sequential` and `--registers` cut each loop at feedback nets: the
nets that most of the loop reads, as the output of a cell is, until the
rest of the loop has no cycle; a cut that later cuts made unnecessary
(such as an expander that only reads a cut cell) is taken back. A cut net
holds the level it last settled
at and is listed by `--list-state` as `L<net>`, after the registers, with
an unknown power-up level (`L<net>=X`); it can be preloaded like a
register. The ispMACH 4000 model holds its loops in the same way. Without
loops, nothing changes.

At each step the logic before a loop settles first. The loop then
settles from its held levels: first towards unknown wherever a level
changes, then to the levels its gates give from there, both for every
level its unknown cut nets may have. A level is known only where every
order of the changes at the cut nets ends there. The logic between the
cut nets settles at once, so this search does not see a race between two
cells of one loop that are not both cut nets. Before it reports a
difference, `jedcompare` therefore steps the trace again with every cell
of each loop as state (each macrocell, expander and pad of the loop; in
the ispMACH 4000 graph every gate): from the levels the cells held, each
cell first goes towards unknown wherever its logic gives another level,
until nothing changes, and then takes what its logic gives (three-valued
settling). A level known after that is the one every order in which the
cells switch ends at. The difference is reported only if the output has
known, different levels in both maps then; otherwise the result is
inconclusive and names the race:

```text
jedcompare: inconclusive: race: P8 is 0 versus 1 with each combinational loop held at its cut nets, but not for every order in which the cells of a loop switch: left map: P8 is indeterminate: the combinational loop through LC5 has no single settled level (a race)
```

followed by the trace. `--registers` checks its counterexamples (which
depend on no register) the same way, one step from power-up with the
input levels it found. A loop that leaves a known level
unknown although its inputs are known oscillates, as a ring oscillator
does, or races, as a set-reset latch released from both inputs does. The
outputs it reaches are unsettled, and `--sequential` stops with the loop:

```text
jedcompare: inconclusive: transition of ring.pof: P8 is indeterminate: the combinational loop through LC5 oscillates
```

The level a loop powers up at is unknown, so an output that reads it
before the inputs write it cannot be compared. `--sequential` notes the
first such output and searches on: a difference elsewhere, with known
levels in both maps, holds for every power-up level and is reported as a
counterexample. With no difference the result is inconclusive and names
the output and the trace that reaches it. Shared preload seeds (for
example `--preload-left L2=s --preload-right L7=!s`) prove the maps for
every power-up level the two loops share.

`--registers` matches cut nets like registers whose next level is the
level their loop settles at, as a function of the held levels, the
inputs, the registers and the loops before it, computed as the
sequential model does. A cut net may match the complement of one of the
other map. As their power-up level is unknown, a group holds at most one
cut net of each map, and the proof holds for every power-up level the
two share. The pairs come from simulation: both maps are stepped with
the same random input sequences, and cut nets whose levels agree
wherever both are known (up to polarity) are paired, the best agreeing
first; equal candidates go by the output pins that read them, and when
the pairing does not prove the maps, other orders of equal candidates
are tried (up to 16 pairings), and last the pairing by the output pins
alone. Two fits of one loop may read its cells in other numbers, so that
each map cuts it at another cell (in a latch of two cells, one map at
the first, the other at the second) and no pairing matches: then the
right map is cut again at the cells of the names the left map is cut at,
as far as its loops allow, and the cut nets of the same names are
paired; only a proof counts from that last try. Held levels are those a loop can keep: settled for some
levels around it, as after any step; a loop is taken to power up
settled too, so both sides of a cross-coupled latch are not high at
once after its inputs let go. A loop that could oscillate or race from
such held levels, for some levels of its inputs and the registers,
makes the result inconclusive:

```text
jedcompare: inconclusive: left: the combinational loop through LC9 can oscillate or race
```

When it does so at the first step with the registers at their power-up
levels, for some power-up levels of the loops, the report says so and
gives one such input assignment and the held levels (`(any)` when every
level does), by the names `--list-state` uses, to preload with
`--sequential` (which reports the loop once an output reads it). For
the ring oscillator above:

```text
jedcompare: inconclusive: left: the combinational loop through LC5 can oscillate at the first step, for some power-up levels of the loops (below)
Does not settle from power-up with inputs: P4=1
Held levels of the left map: (any)
```

### Ignoring pins

```sh
jedcompare -i 22 original.jed debug.jed
jedcompare --sequential --ignore-pins P12,P17,P18 left.jed right.jed
```

`-i` or `--ignore-pins` takes a comma-separated list of physical pin
numbers, each optionally written `P<n>`. An ignored pin is left out of the
pin-role check and its outputs are not compared, in both modes. Its level
may be unknown or unsettled, which otherwise makes a comparison
inconclusive; an unknown level on any other output still does. This allows
a spare debug output in one map, or an output that floats while disabled.
The report names the pins:

```text
Outputs compared: 1 (ignored: P22)
```

An ignored pin that either map reads as an input is still driven with every
level, so ignoring a used input changes nothing. A pin that one map reads
while the other drives it cannot be ignored: this interface conflict exits
with status 2. A pin number beyond the package is an error too.

Unknown levels can propagate: in `t16c` (see `tests/csim_jed/t16c.pld`)
pin 12 reads the three-state pin 16, and pin 17 reads the three-state pin
18, which in turn depends on pin 17. A sequential comparison of that map
against itself needs `-i 12,17,18`.

### Sampled fallback

```sh
jedcompare --sample 1000 original.jed revised.jed
jedcompare --sequential --sample 200 --sample-length 128 --seed 7 left.jed right.jed
jedcompare --sequential --sample 1 --sample-start 42 --seed 7 --sample-length 128 left.jed right.jed
```

`--sample N` is off by default. It runs only where the exhaustive check
stops at a limit: too many combined inputs (in either mode), too many
preload assignments, or the state, transition or memory limit of
sequential exploration. The comparison then simulates N random input
sequences of `--sample-length` steps (default 64, at most 100,000) on
both maps from the same initial state, at most 1,000,000,000 sequences.
A map that is unsupported, or whose compared outputs are unknown in a
state the exhaustive check reached, is never sampled; it remains
inconclusive. Combinational maps are sampled only if they pass the
truth-table admission rules.

Sequence K is generated from `--seed` (default 1) and K alone, so the
same seed always gives byte-identical output, and `--sample-start K`
replays a reported sequence. Each sequence draws its preload seed bits
and a density at random; its steps mix uniformly random inputs, inputs
biased to that density, and corner vectors (all zero, all one, one-hot).
Input vectors hold one level per pin, so maps with more than 32 used
inputs, such as ATF1508 designs, are sampled too. The seed is always
printed:

```text
Sampling: 1000 sequences x 64 steps, seed 1, first sequence 0
No difference in 1000 sequences x 64 steps (seed 1). Not a proof.
```

Sampling that finds no difference exits with status 3. This is not a
proof: only status 0 means proven equivalence. A difference prints the
initial assignment and the input trace of its sequence, with the options
that replay it, and exits with status 1. An indeterminate compared output
or a failed transition exits with status 2, after the trace that reached
it.

### Beyond the input limit

```sh
jedcompare --wide original.jed revised.jed
jedcompare --sequential --wide original.pof recovered.pof
```

`--wide` proves maps that read more inputs than `--max-inputs` allows,
in both modes, with the same models, outputs and reachable states as the
exhaustive check. Below the limit it changes nothing: the exhaustive check
runs. Beyond it, each step starts with every input at X (unknown). The
device models are monotone in X: an output level or a stored level that
they compute with an input at X is the level that both binary levels of
that input give. So where both maps give known levels on every compared
output and in their whole next state, one step stands for all the
assignments of that cube of inputs. Otherwise the cube is split on the X
input whose two levels leave the fewest unknown levels, down to binary
assignments where needed, and those are stepped exactly as the exhaustive
check steps them. One binary assignment of every cube is stepped as well,
both to report it and to confirm the three-valued step; a disagreement,
which would be a model fault, is inconclusive. An address decoder of 24
inputs, for example, takes a few hundred steps instead of 16,777,216
assignments.

A difference prints a binary input trace (in sequential mode the shortest
one, as the exhaustive check does) or, for combinational maps, the input
levels, and exits with status 1. The verdicts are those of the exhaustive
check: an indeterminate compared output in a reachable state, a step that
does not settle or a state limit is inconclusive, and `--sample` takes
over at a limit as it does there. The transition limit counts the cubes
stepped; at most 200,000,000 three-valued steps are taken (another
inconclusive limit). The keeper level of a pin that the comparison drives,
or of a pin that neither map uses, is never read, so in this mode it is
not part of the state; the number of state pairs can therefore be smaller
than the exhaustive check would count.

`--wide` needs a model that reports which stored levels are unknown: the
ATF150x, XC9500 and XC9500XL and ispMACH 4000 models, and the logic graph
that the MAX 7000, MAX 9000, MAX 5000, classic EPLD, ispLSI 1000, XC7300,
FLASH370, Ultra37000 and CoolRunner-II readers build. The csim model of
the other GAL and PAL maps cannot; such maps stay inconclusive beyond the
limit. `--wide` cannot be combined with `--registers`, `--list-state` or
`--match-unknown`.

### Matching registers

```sh
jedcompare --registers original.pof converted.jed
jedcompare --registers -i 16 original.jed revised.jed
```

`--registers` proves two maps equivalent at their pins from power-up on,
for any number of inputs and registers, where the exhaustive modes stop
at their limits. It works on the logic `jedsim` decodes from both maps,
with every input pin and every register a variable of binary decision
diagrams. A register may correspond to a register of the other map, or
to its complement where their power-up levels differ. The comparison
starts with all registers of a known power-up level in one group and
splits a group while its registers differ in their clock, their next
value, or their asynchronous reset and preset, as functions of the
inputs and the groups. When no group splits any more, the groups hold at
power-up and after every input step. The maps are then equivalent if
each output pin has the same output enable, open-drain release and
value under these groups. A pin read back while its output is released
counts as an input. On the ispMACH 4000ZE, `OSCOUT` and `TIMEROUT` are
inputs and `DYNOSCDIS` and `TIMERRES` outputs, as in the other modes,
and maps whose timers use different dividers differ.

A difference that depends on no register is a counterexample: the
comparison prints the input levels and exits with status 1. Any other
difference, a register whose power-up level is unknown that an output
depends on, a combinational loop that could oscillate or race (see
[Combinational loops](#combinational-loops)), or functions too large to
build (6 million decision diagram nodes, then once more with 24 million,
about 1 GB), make the result inconclusive (status 2),
without a claim that the maps differ; the exhaustive modes may still
decide them. Maps of different packages are not compared. `-i` leaves
pins out as in the other modes. `--registers` cannot be combined with
`--sequential`, `--sample` or the preload options.

The report gives the compared outputs, the inputs, the registers of
each map and how many groups have registers in both:

```text
Equivalent from power-up: 19 outputs, 34 inputs, registers 90 and 90 (90 matched)
```

Maps with combinational loops add the held loop levels of each map:
`..., registers 94 and 94 (96 matched), held loop levels 2 and 2`.

## XC9500XL fuse maps

`jedsim`, `jedcompare` and `csim -f` read the JEDEC files of the 3.3 V
XC9500XL CPLDs: XC9536XL, XC9572XL, XC95144XL and XC95288XL. The
decoder rebuilds each macrocell from the fuses: the product terms and
the inputs each function block selects, the sharing of product terms
between neighbouring macrocells, the XOR product term and output
polarity, D or T register or combinational output, clock (global clock
pin or product term, either polarity), clock enable, reset and preset
(global set/reset pin or product term, reset first), power-up level,
output enable (global enable pin or product term) and the pins the map
ties to ground. Unused inputs keep their last level when the map selects
the keeper, and float when it does not.

Logic that feeds back on itself without a register (a latch built from
gates, such as `q = d & en # q & !en`, or two cross-coupled gates) holds
its level: each transition evaluates the logic again, starting from the
levels of the previous one, until no function block input changes, and
every block input takes its new level in the same round. A loop starts
unknown at power-up and stays `X` until its inputs set it. A loop that
finds no stable level, such as a ring of inverters or a set/reset latch
whose set and reset are released together, reads `X`, which `jedsim`
shows as `~X`. A design with such a loop is stateful for `jedcompare`.

The package is taken from `-d`, from the part name the fitter writes in
the JEDEC heading (such as `XC95144XL-10-TQ100`), or from the pin count
when only one package of the device has it. `-d` accepts the catalog
names (`xc95144xltq100`) and part names with or without the speed grade
(`xc95144xl-10-tq100`, `xc95144xl-tq100`). Without either, a 144-pin
XC95144XL map is ambiguous (TQ144 or CS144) and is refused. In a
ball-grid package the pins are numbered in ball order, A1 first, then A2
and so on row by row. Use `BALL_AC18` in jedsim commands to distinguish
a ball from a numeric position. Both `jedsim` and `csim -f` accept XC95216 and XC95288
BG352 and XC95288XL BG256, FG256 and CS280 maps. BG256 uses 272 vector
positions in the package model. Use `jedcompare --sequential` or
`jedcompare --list-state` for these larger maps. The ignore list takes
numeric positions in the same order as the simulator. Exhaustive combinational
truth tables still allow up to 255 positions. `csim -flj` writes one
vector column for every package position, also above 255.

Timing, slew rate, power mode, the user code and the protection bits are
not simulated. The device catalog has entries for the packages with
numbered pins (`xc9536xlpc44`, `xc9536xlvq44`, `xc9536xlvq64`,
`xc9572xlpc44`, `xc9572xlvq44`, `xc9572xlvq64`, `xc9572xltq100`,
`xc95144xltq100`, `xc95144xltq144`, `xc95288xltq144`,
`xc95288xlpq208`); `cupl` compiles designs for them to the PLA file of
the `xc95fit` fitter, which fits them and writes their fuse maps.

### XC9500XL configurations

`xc95fit -dump` prints the configuration of an XC9500XL fuse map as text,
and `xc95fit -config` writes the fuse map of such a configuration:

```sh
xc95fit -dump design.jed -o design.cfg       # part from the N DEVICE note
xc95fit -dump design.jed -p xc95144xl-10-tq100
xc95fit -config design.cfg -o design.jed
```

A configuration names every setting of the device, one statement per
line; `#` starts a comment:

```
device xc95144xl-10-tq100
global fclk0 term=keeper
fb 3 enable
mc FB3_5 pt0=sum pt1=sum clk=fclk0 reg=dff out=ff oe=pt oeinv
pt FB3_5 0 pad:FB1_2 !pad:FB1_3
pt FB3_5 1 pad:FB1_5
```

- `device` comes first: the part with speed grade and package, or the
  part alone (the fuse map then has no pin count).
- `global` sets the global clock (`fclk0` to `fclk2`) and output enable
  (`foe0` to `foe3`) enables, `fsrinv` for the inverted set/reset pin,
  `term=keeper` or `term=float` for unused pins, and `usercode=0x...`.
- `fb <n>` sets the function block flags `enable`, `export_enable`,
  `pullup_disable`, `read_prot` and `write_prot`.
- `input <fb> <im> pad FBb_m`, `mc FBb_m` or `none` chooses what block
  input `im` (0 to 53) selects.
- `mc FBb_m` sets the macrocell: `pt0` to `pt4` = `none`, `sum`,
  `export` or `special` (term 0 the clock, 1 the output enable, 2 the
  reset or clock enable, 3 the set or clock enable, 4 the second XOR
  input), `up` and `down` = `sum` or `export` for the terms coming from
  the macrocell below and above, `dir=up|down` for where its exported
  terms go, `clk=fclk0|fclk1|fclk2|pt`, `clkinv`, `ce=none|pt2|pt3`,
  `rst=pt|fsr`, `set=pt|fsr`, `reg=dff|tff`, `init` (power-up high),
  `out=comb|ff`, `inv` (inverts the sum), `oe=pt|foe0..foe3`, `oeinv`,
  `gnd`, `slew=fast|slow`, and the low-power flags `pt0hp` to `pt4hp`
  and `sumhp`.
- `pt FBb_m <n>` lists the inputs of product term `n`: `i<im>` or
  `!i<im>` for a block input, or a source `pad:FBb_m` or `mc:FBb_m`
  (complemented with `!`), which takes a block input that selects it or
  the first free one that can. `1` is a term without inputs.

Every setting not named stays erased. `name=#<n>` gives the raw fuses of
any field, and `input <fb> <im> raw <n>` those of a block input; the dump
uses them for combinations that have no name, so that a dumped fuse map
is written again fuse by fuse.

### XC9500 maps

The decoder and `xc95fit -config`/`-dump` also handle the 5 V XC9500:
XC9536, XC9572, XC95108, XC95144, XC95216 and XC95288 in all their
packages. Their macrocells are those of the XC9500XL with these
differences:

- A function block has 36 inputs. Each selects a pin, the local
  feedback of a macrocell of the same block (`fbk FBb_m`; not on the
  XC9536), or `uim`: the wired AND of the macrocell outputs that the
  block input connects. `uim <fb> <im> FBb_m ...` lists those macrocells
  (`none` for none). A block input that selects nothing reads 0.
- Every macrocell drives the interconnect through its own output enable,
  `uimoe=gnd|vcc|oe`: a macrocell that is off leaves the wired AND to the
  others, so several macrocells form an internal three-state bus.
  `uiminv` inverts the macrocell's contribution.
- The pad has its own output enable, `ioboe=gnd|vcc|oe`, where `oe` is
  the enable that `oe=pt|foe0..foe3` selects. There is no clock enable,
  no `clkinv` and no `oeinv`.
- The global clocks are selected and inverted per function block clock:
  `fclk0=gclk0|gclk1`, `fclk1=gclk1|gclk2`, `fclk2=gclk2|gclk0`, each
  with `fclk<n>inv`; likewise `foe0` to `foe3` select a global enable pin
  (`goe0` to `goe3`; two on the XC9536, XC9572 and XC95108) with
  `foe<n>inv`.
- In a configuration, `pad:FBb_m` takes a block input that selects the
  pin, `fbk:FBb_m` one that selects the local feedback, and `mc:FBb_m`
  one whose wired AND holds that macrocell alone.
- The XC95288 connects each pin to the interconnect only where its input
  buffer fuses (`ibuf FBb_m`) are set; the decoder rejects a map whose
  block input selects a pin without them.

An erased XC9500 fuse reads 1, and the JEDEC file lists the function
blocks one after the other, each with its product term rows and then its
wired AND rows. The XC95216 has as many fuses as the XC95288XL; a map
that names neither in its heading nor with `-d` is refused as
ambiguous.

### Mapping XC9500XL designs

`xc95fit -map` reads a design and prints it mapped to XC9500XL macrocells,
the step before placing it:

```sh
xc95fit -map design.pla                      # the PLA cupl writes
xc95fit -map design.edf -p xc95144xltq100    # EDIF from Yosys
xc95fit -map design.pla -optimize density -o design.map
```

The PLA is the one `cupl` writes for an XC9500XL device: pins and nodes
from its `#$ PINS` and `#$ NODES` notes, active-low pins included, the
extensions of the outputs, `.pin` inputs for the pad of a pin with logic,
and `.phase`. EDIF comes from Yosys with its internal gates and flip-flops:

```sh
yosys -p 'read_verilog design.v; tribuf; synth -top top -flatten -noabc;
          dffunmap; abc -g simple; clean; write_edif -pvector bra design.edf'
```

Every gate is a node of its own there, so an XOR stays an XOR until the
mapping decides how to build it; `$_TBUF_` drives an output or
bidirectional port with an output enable. A `LOC`, `PIN` or `PIN_NUMBER`
property of a port (`"P22"` or `22`) puts it on that pin.

The mapping
- removes buried nodes no other node reads, then collapses combinational
  nodes into the logic that reads them whenever the result still fits
  one function (`-optimize speed`, the default) or only when that does
  not take more macrocells (`-optimize density`); `-pterms` (36) and
  `-inputs` (54) set what one function may have;
- moves a register into the output macrocell that only buffers or
  inverts it;
- chooses per function the form with the fewest product terms: the sum
  or its complement through the macrocell's inverter, either XORed with
  one product term (an input, a term of either sum, or the literals two
  such terms share), and for a register D or T;
- minimises each sum: the smaller of two irredundant covers, improved by
  Espresso, and for a function of up to ten inputs a search over its
  prime implicants for a cover with fewer terms; both steps stop after a
  fixed amount of work (counted, not timed), so the result depends only
  on the design;
- lets a function read another combinational node instead of that
  node's inputs, where it reads those inputs only through the node's
  value, then takes fewer terms, and no path through it gets more
  combinational levels than the longest path of the design has: a
  parity of seven inputs reads the parity of four that another output
  already has;
- with `-extract` takes logic that several functions share out into
  nodes of its own: the candidates are the kernels of the sums (what
  remains of a sum after dividing it by a term common to two or more of
  its terms) and the functions of the nodes collapsed into their
  readers; a function whose sum divides by a candidate reads the
  candidate's node instead of the terms it covers. The candidate whose
  readers save the most terms, less its own, is taken while that is at
  least two terms (one where a node with that function exists already);
  new nodes take part in the next rounds, so shared logic comes out over
  several levels. No path gets more than one combinational level more
  than the longest path had; the nodes that got small are then collapsed
  as usual, and with `-optimize speed` extracted nodes on paths longer
  than before are collapsed again;
- puts a clock enable on its product term or folds it into the data,
  whichever takes fewer terms;
- gives latches and other logic that holds its own value a cover that
  changes without glitches;
- splits functions that do not fit: XOR chains into XOR nodes, functions
  of too many inputs, and the rest by expansion;
- picks the global clock, set/reset and output enable nets.

It then compares every function of the result with the design (`-nocheck`
leaves that out). A PLA of more than four million rows, or functions too
large to work with, are refused with a message.

The mapped netlist lists the inputs, the global nets and one `mc` line per
macrocell with its sum, XOR term and controls; a register that took over
another node says so with `takes`. The last two comment lines count
macrocells, registers and product terms.

### Fitting XC9500XL designs

`xc95fit` with a design and no other mode maps it, places it on the
device and writes its fuse map and a fit report next to it; `cupl` starts
it this way for an XC9500XL device:

```sh
xc95fit design.pla                           # design.jed and design.fit
xc95fit design.edf -p xc95144xltq100 -o out.jed   # out.jed and out.fit
```

It exits with 0 when the design fits, 1 when it does not, and 2 for an
error in the design, such as a pin the package does not have.

The placement
- puts every pin with a number on that pin; a number that is not an I/O
  pin of the package is an error;
- puts the global clocks, the global set/reset and the global output
  enables on the global pins the package has (three clocks, one
  set/reset, two or four output enables); a global net locked to another
  pin, or one for which no global pin is left, becomes a product term of
  every macrocell that uses it; a signal used as several global nets
  keeps the pin it gets first (the clocks are placed first on the
  XC9500XL, the set/reset on the XC9500, the output enables last), and
  its other nets become product terms that read that pin;
- splits a pin whose block cannot read the inputs of all the pins locked
  there: the logic moves to a buried macrocell, and the pin's macrocell
  only passes its value on;
- gives each node a function block with room for it (18 macrocells, 90
  product terms, 54 block inputs, a free pin for an output), the one that
  gains the fewest new inputs, and a macrocell in it;
- spreads the product terms: term 0 the clock, 1 the output enable, 2 the
  reset or clock enable, 3 the set or clock enable, 4 the XOR input, the
  rest for the sum; a sum of more terms takes them through the export
  chains from the nearest macrocells with spare terms, below it, above
  it or on both sides, through macrocells that use their own terms too;
  the macrocells between two such sums are split between them so that
  the sums reach their terms in the fewest hops. Where no such split
  gives every sum its terms, the chains run in one direction around the
  block (a macrocell that takes terms from the chain sends its own spare
  terms on). Macrocells move within the block until every sum has its
  terms;
- then exchanges nodes between the blocks in use where a block's export
  chains reach farther than its sums need (a block filled to its last
  terms leaves its large sums no lenders nearby, and every macrocell a
  term passes adds to the delay): a node moves to another block, or two
  swap, when the farthest lender of the two blocks comes nearer, first
  where neither block gains an input, then where each keeps 20 of its 54
  inputs free (those moves are kept only if the farthest lender of the
  whole device comes nearer and the slowest path gets faster); no block
  is taken into use for it. If the result cannot be routed, the placement
  is used as partitioned;
- matches the signals each block reads to its 54 inputs, each of which
  can select only a few pins and macrocell outputs; input pins without a
  number go where the matching works, and buried nodes move between the
  macrocells of their block until every signal has an input;
- then moves buried nodes within their block where that shortens the
  export chains and every block still gets its inputs.

When the design does not fit, `xc95fit` tries again with other orders.
When a node finds no block with room for it although the device has
terms and macrocells to spare (the free terms are spread over the
blocks, a few in each), its sum is split: as many of its terms as the
roomiest block that can read it has free go to a new buried node, whose
output takes their place in the sum, for one more macrocell and one more
term; this is repeated up to eight times. Then `xc95fit` maps the design
again with `-optimize density`, and with fewer product terms per
function (25, 16, 8).

When a mapping fits, the design is mapped again with shared logic
extracted (`-extract`), with the options asked for and, when the fit
came from a retry, with those of the retry; such a fit replaces the
first where it is better for the optimization asked for: for speed where it takes no more
macrocells, no path is slower, and it takes fewer macrocells or product
terms; for density where it takes fewer macrocells, or fewer product
terms, at least five (what a macrocell brings) for every macrocell it
adds. Only when none of these mappings fits, `xc95fit` tries with shared
logic extracted, and last with `-optimize density` and extracted without
a limit on the length of the paths (`-pterms` terms per function, then
16); a mapping with nothing to extract is not placed again. Logic that
grows too large to work with ends only the try it comes up in.

`-spread` (or `-str spread ON`, or `spread = on` in a PROPERTY of class
`xilinx`) spreads the logic over the function blocks instead: each node
goes to the block that is least used afterwards (the largest share of
its macrocells, product terms or block inputs), and among equals to the
one that gains the fewest new inputs. The design then usually takes more
block inputs in all, but every block keeps room for later changes, so a
changed design can be fitted again with its pins locked. When the design
does not fit spread, it is packed as without the option; `xc95fit` warns
about it and the fit report says so (*Placement: packed; the design does
not fit spread*).

The fuse map leaves everything the design does not use erased: unused
pins are held by the bus keepers, unused blocks and macrocells are off.
Output pins have the fast slew rate, and an output without an output
enable is always on. The power-up level of every register is the one
the design gives it, also where the mapping took over an inverted
register. The user code is the first four characters of the design's
name.

The fit report lists per function block the macrocells, product terms,
block inputs and pins it uses, the global nets, every pin with its
macrocell, and every macrocell with its signal and the terms it uses or
lends to its neighbours.

### Fitting XC9500 designs

`xc95fit` fits designs into the 5 V XC9500 the same way; `cupl` starts
it for `xc9536pc44`, `xc9536vq44`, `xc9572pc84`, `xc9572pq100`,
`xc95108pc84`, `xc95108pq100`, `xc95108pq160`, `xc95144pq100`,
`xc95144pq160`, `xc95216pq160`, `xc95216hq208` and `xc95288hq208`, and
`-p` names any package of the six devices (`-p xc95144-15-tq100`). The
fit follows what the [XC9500 maps](#xc9500-maps) can do:

- A function block has 36 inputs (`-inputs` is at most 36). A block
  reads the output of one of its own macrocells by local feedback (not
  on the XC9536), and the output of a macrocell of another block through
  the interconnect, as a wired AND of that macrocell alone. A pin
  reaches each block through a few of its inputs; on the XC9536 through
  one.
- There is no clock enable: it becomes part of the register's data.
- A macrocell cannot invert its clock or output enable; an inverted
  clock or output enable pin takes a global clock or output enable of
  that polarity. The three global clocks select their pins in pairs
  (`fclk0` GCK1 or GCK2, `fclk1` GCK2 or GCK3, `fclk2` GCK3 or GCK1), the
  four global output enables of the larger devices likewise (two of GTS1
  and GTS2 on the XC9536, XC9572 and XC95108). The placement chooses the
  pins so that the global nets of the design get one where they can; a
  net left without one becomes a product term of every macrocell that
  uses it. A signal used as several global nets keeps one pin.
- A pin that the package leaves unconnected is refused: *a: pin 4 is not
  connected in the package*.
- The XC95288 connects a pin to the interconnect where it is read; its
  input buffer fuses are set for each pin used as an input.

The interconnect does more than carry single macrocell outputs; `-nouim`
turns all of these off:

- **Wired AND.** A buried combinational node that is the AND of
  macrocell outputs (true or complemented) needs no macrocell of its
  own: one block input connects all those macrocells, and a macrocell
  whose complement the AND takes drives the interconnect inverted
  (`uiminv`; a block that reads it alone takes the complement back in its
  terms). The mapping finds such nodes after collapsing, most often the
  part of a wide AND that does not fit the 36 inputs of a block (`y$1`
  of `y = q0 & ... & q39`). The wired AND takes the delay of the
  interconnect, as one macrocell does, so the AND of forty registers is
  one level of logic instead of two. `-map` lists it as
  `wand <name> = <cube>`, the report under *Interconnect* with the
  macrocells it connects.
- **Output enables on the interconnect.** cupl accepts an output enable
  on a buried node (`n.oe`). While the enable is off the node reads 1 in
  every block, as an interconnect line that nothing drives. The fitter
  either keeps the enable: the macrocell drives the interconnect only
  while its enable term is on (`uimoe=oe`, a *gated* node, read by every
  block through the interconnect and never by local feedback); or turns
  it into logic, `n # !n.oe`, which every reader takes in. It keeps the
  enable only where that takes fewer product terms (a single enable
  term, the sum with the complement of the enable larger). Several gated
  nodes ANDed into one block input form an internal three-state bus. A
  registered or latched node with an enable keeps its storage in a
  macrocell of its own (`<name>$reg`) and the enable on the node.

Each design is fitted with these and, where it uses one of them, again
without them; the fit keeps them only where they take no more
macrocells and product terms, save at least one of them or some delay,
and, unless `-optimize density`, leave the slowest path no slower. The
report then says what they save against the fit without them.

- **Wired ANDs read in place of macrocell outputs.** Only when the design
  fits neither way, although the device has the macrocells and product
  terms it needs: a product term that reads several macrocell
  outputs takes their wired AND on one block input instead of one input
  each, where every term that reads one of them reads them all alike (`y0$and` of
  `y0 = q0 # ... # q7`: the AND of the complemented registers, which
  `y0` takes complemented). The macrocells and product terms stay the
  same, and a block whose terms read many such outputs needs fewer
  inputs; the outputs reach the term through the interconnect, also
  those of its own block, which would otherwise use the faster local
  feedback. The report counts these wired ANDs and lists them under
  *Interconnect*.

The `xc95180pq160` and `xc95180hq208` entries are refused: *the XC95180
cannot be fitted; there is no device data for it*.

### XC9500XL path delays and timing simulation

Timing options are set in the design with a PROPERTY statement of class
`xilinx`, which cupl passes to `xc95fit` in the PLA, or on the command
line with `-str name value`, which wins over the property:

```
property xilinx { timing_report = on; tPD = 10; timing_netlist = on };
```

```sh
xc95fit design.pla -str timing_report ON -str tPD 7
xc95fit design.pla -str Verilog_sim sdf      # design.vo and design.sdo
xc95fit -timing design.jed                   # the path delays of any fuse map
```

| Option | Values (default first) | Effect |
|---|---|---|
| `timing_report` | `off`, `on` | Add the path delays to the `.fit` report. |
| `tPD` | the grade of the part name, else the fastest | Speed grade of the delays: `tPD = 10` for `-10`. |
| `timing_netlist` | `off`, `on` | The same as `Verilog_sim sdf`. |
| `Verilog_sim` | `OFF`, `Verilog`, `sdf` | Write a Verilog netlist of the fitted device, with `sdf` also an SDF file of its delays. |

The speed grades are those of the devices: `-5`, `-7` and `-10` for
the XC9536XL, XC9572XL and XC95144XL, `-6`, `-7` and `-10` for the
XC95288XL; on the XC9500 `-5`, `-7`, `-10` and `-15` for the XC9536,
`-7`, `-10` and `-15` for the XC9572 and XC95144, `-7`, `-10`, `-15` and
`-20` for the XC95108, and `-10`, `-15` and `-20` for the XC95216 and
XC95288. A part named with its grade (`-p xc95144xl-7-tq100`) selects
it; a grade the device does not have is an error. A PROPERTY of another
class, such as `atmel`, is left to the other fitters; an unknown name of
class `xilinx` is reported and ignored.

The section *Path Delays* adds up the delays of the device's speed data
along the paths of the fitted design: input buffer to block input,
macrocell output to block input (feedback through the switch matrix),
product term into the sum (high-performance or low-power macrocell),
one import delay for terms taken from a neighbour and one step for each
further macrocell of the export chain, the combinational output, clock
to output, set/reset to output, the global clock, set/reset and output
enable drivers, the product-term clock, clock enable, set/reset and
output enable, and the output buffer by slew rate. On the XC9500 a
macrocell output reaches a block input by local feedback or through the
interconnect (the wired AND, which arrives with its latest macrocell),
each with its own delay, and a set or reset term has the delay of a term
into the sum, high-performance or low-power as the term is set. A
macrocell that drives the interconnect only while its output enable is
on also delays the block input by its enable: the enable term or global
enable as it would reach a pin, then the interconnect. It lists

- per output pin: `tPD` from an input pin through logic only, `tCO`
  from a clock pin (also through registers whose clock is a product term
  of another register's output, and through an output enable driven by a
  register), `tAO` from a set or reset pin, and `tOE` from an output
  enable pin, each with the pin of the worst path;
- per register: its clock and `tSU` and `tH` of its data and clock
  enable against the clock pin (a negative time shown as 0). A
  product-term clock from another register's output is a derived clock:
  the register's times count from the clock of that other register;
- per clock pin: the worst register to register path and the minimum
  clock period, which is at least twice the clock pulse width, and fMAX.
  A product-term clock of several pins counts for each of them;
- per derived clock, listed apart from the clock pins: the same for the
  registers it clocks.

`xc95fit -timing` prints the same section for a fuse map; the part comes
from `-p` or the `N DEVICE` note, and the names are those of the pins and
macrocells.

With `Verilog_sim sdf` (or `timing_netlist = on`) `xc95fit` also writes

- `design.vo`: a structural Verilog netlist of the device as programmed,
  built from the same configuration as the fuse map. Every element is an
  instance of a cell of `xc95xl_cells.v`: the input buffer of each pin
  (`P12$ibuf`), each block input of the switch matrix (`FB1$uim7`), the
  global clock, set/reset and output enable drivers (`GCK1$glob`,
  `GSR$glob`, `GTS2$glob`; on the XC9500 the global clocks and enables
  of the function blocks with their polarity), on the XC9500 the wired
  AND of a block input (`FB1$uim7`) and each macrocell output that
  drives it with its enable and polarity (`FB2_3$uimdrv`), each product
  term (`FB1_5$pt2`), the terms
  taken from neighbours (`FB1_5$exp0`), the sum, the XOR gate with the
  polarity, the combinational output, the D or T register with its
  clock, clock enable, reset and set, and the output buffer with its
  output enable. The module has the design's name and one port per pin
  used, named after the signal on it, at pin level; nodes appear as
  wires of their names.
- `design.sdo`: an SDF 3.0 file with the delay of every instance from
  the same speed data, so that the delays along a path add up to the
  path delay section; the registers get SETUP and HOLD checks.

`-str Verilog_sim Verilog` writes the netlist alone, `OFF` neither file;
the option changes no other output. The cell library is installed to
`share/fusecraft/verilog/xc95xl_cells.v`; its cells have no delays of their
own, so without the SDF file the netlist simulates the logic only. A
testbench annotates the instance (`$sdf_annotate("design.sdo", dut)`),
or the netlist compiled with `FUSECRAFT_SDF_ANNOTATE` defined annotates
itself from `design.sdo` in the current directory:

```sh
iverilog -gspecify -o sim design_tb.v design.vo /usr/local/share/fusecraft/verilog/xc95xl_cells.v
vvp sim
```

## ispMACH 4000 fuse maps

`jedsim`, `jedcompare` and `csim -f` read the JEDEC files of the Lattice
ispMACH 4000 CPLDs, LC4032 to LC4512, in all their variants and
packages:

| Family | Parts | Packages |
|---|---|---|
| 3.3/2.5/1.8 V | LC4032V/B/C, LA4032V | 44 and 48 TQFP |
| | LC4064V/B/C, LA4064V | 44 and 48 TQFP (32 I/O cells), 100 TQFP |
| | LC4128V/B/C, LA4128V | 100, 128 and 144 TQFP (144 TQFP: V only) |
| ZC | LC4032ZC, LA4032ZC | 48 TQFP, 56 csBGA |
| | LC4064ZC, LA4064ZC | 48 and 100 TQFP, 56 and 132 csBGA |
| | LC4128ZC, LA4128ZC | 100 TQFP, 132 csBGA |
| ZE | LC4032ZE | 48 TQFP, 64 csBGA |
| | LC4064ZE | 48 and 100 TQFP, 64 csBGA, 64 ucBGA, 144 csBGA |
| | LC4128ZE | 100 and 144 TQFP, 132 ucBGA, 144 csBGA |
| 3.3/2.5/1.8 V | LC4256V/B/C | 100 and 176 TQFP (100 caBGA, 144 TQFP: V only), 256 fpBGA and ftBGA |
| | LC4384V/B/C | 176 TQFP, 256 fpBGA and ftBGA |
| | LC4512V/B/C | 176 TQFP, 256 fpBGA and ftBGA |
| ZC | LC4256ZC | 100 and 176 TQFP, 132 csBGA |
| ZE | LC4256ZE | 100 and 144 TQFP, 144 csBGA |

The csBGA parts above are not offered in every variant; the table lists
the packages the decoder knows.

The LC4256 has two dies: one with 128 I/O cells, which every LC4256
part uses but the 256-ball ones marked B, and one with 160, which gives
each I/O cell its own place in the output routing. In the 256-ball
packages the part number tells them apart: `LC4256V-5FT256AC` is the
128-I/O die, `LC4256V-5FT256BC` the 160-I/O die; the names are
`LC4256V-FT256A` and `LC4256V-FT256B` (`lc4256v-ftbga256b`). A map that
names `LC4256V` without its package is told apart by its fuse count. The
LC4512 has 208 I/O cells in the 256-ball packages and 128, eight in each
of 16 GLBs, in the 176-pin TQFP. The GLBs after `P` are `AX` to `HX` on
the LC4384 and `AX` to `PX` on the LC4512. Some packages bond
I/O cells as inputs only (on the LC4256V in the 100-pin TQFP: pins 12,
23, 27, 62, 73 and 77); they are read as inputs.

The LC4384 and LC4512, and the 160-I/O LC4256, have not been checked
against fuse maps of real designs; the LC4032, LC4064, LC4128 and the
128-I/O LC4256 (V and ZE) have.

The decoder rebuilds every generic logic block (GLB) from the fuses: the
36 inputs each GLB selects from the switch matrix (macrocell feedback, I/O
pins, clock and dedicated input pins), the 83 product terms, the steering
of each macrocell's five-term cluster to its neighbours and the
SuperWIDE steering of a whole allocator four macrocells on, the XOR term
and output inversion, D or T register, latch or combinational output,
the clock (one of four block clocks, made of the clock pins with either
polarity, a product term of either polarity, or the shared clock term),
clock enable, initialization (the macrocell's term or the shared term of
its GLB, with its polarity) and the asynchronous term that sets the
opposite level, the power-up level, the input register, the output
routing (the macrocell, a neighbour up to seven on, or the five-term
cluster alone with either polarity), the output enable (a global enable,
term 4 of the routed macrocell with either polarity, on or off), the
global output enables (their pins, or the OE bus the shared enable terms
of the GLBs drive, each with its polarity), open drain, and the bus
maintenance: pull-up, pull-down, keeper or none, for the whole device or,
on the ZE, per pin. On the ZE an input can also be held by its GLB's
block input enable (the shared enable term): it then passes the pin
while the term is high and keeps its last level while it is low.

Reset has priority over set in other families; here a macrocell whose
initialization and asynchronous term are asserted together reads `X`.
Undriven inputs read their bus maintenance level, so at power-up, before
any input is driven, a pull-up reads 1. Logic that feeds back on itself
without a register holds its level as in
[XC9500XL maps](#xc9500xl-fuse-maps). A GLB input that selects more
than one source, an OE bus line that no GLB or more than one GLB drives,
an output enable from a term 4 that is in the sum, or a pin that the
package does not bond is reported when the logic uses it. The ZE
oscillator and timer replace the feedback of their two macrocells (C15
and F15 on the LC4256ZE) with `OSCOUT` and `TIMEROUT`, and the outputs
of these macrocells drive `DYNOSCDIS` and `TIMERRES` when the map lets
them stop the oscillator and reset the timer. The model has no time:
`OSCOUT` and `TIMEROUT` are inputs after the package pins, which
`jedsim`'s `osc` command drives
([the oscillator](#the-ispmach-4000ze-oscillator)) and which
`jedcompare` treats as free inputs; `DYNOSCDIS` and `TIMERRES` are
outputs after them. `jedcompare` also requires the same timer divider.
The portable export formats refuse a map that uses the oscillator.
Timing, slew rate, input thresholds, the zero hold time setting and the
security fuse are not simulated.

`--equations` names a macrocell after the first pin that shows its
output, and other macrocells `A_M3` (macrocell 3 of GLB A, `AX_M3` in
GLB AX); an input
that its block input enable holds is the latch `A_M3_PG` or `CLK0_PG`.
An open-drain output is shown with the output enable `OE & !output`.
The oscillator and timer outputs are the nodes `OSCOUT` and `TIMEROUT`,
and the logic that drives its inputs the node equations `DYNOSCDIS` and
`TIMERRES`; a note gives the timer divider.
`jedcompare --list-state` lists the same names, the registers before
output inversion and enable.

The part is taken from `-d`, from the part the JEDEC heading names
(a `DEVICE NAME: LC4064ZE-5TN100C` line, a `NOTE DEVICE NAME` or an
`N DEVICE` field), or,
when the map names none, from its fuse count and pin count (QP). A part
named without its package takes the package of the QP pin count. Lattice
part numbers are accepted with or without the speed grade and the
temperature range (`LC4064ZE-4TN100C`, `LC4064ZE-TN100`), and so are the
names `lc4064ze-tq100`, `lc4064zetq100` and `LC4064ZE_TQFP100`. The
32-I/O LC4064 (95 rows of 352 fuses) has a fuse count of its own, so
`LC4064V` alone selects it or the 100-pin die by the fuse count. The ZE
dies have the fuse counts of the others: a map that names no part and
no package is refused as ambiguous. In a ball-grid package the pins are
numbered in ball order, as for the XC9500; use `BALL_B3` in jedsim
commands.

Maps written with LF line ends are read; their transmission checksum
then usually counts CR LF, which `jedinspect` reports (and
`jedinspect --config` only as a warning).

### ispMACH 4000 configurations

`jedinspect --config` prints the configuration of an ispMACH 4000 fuse
map as text, and `jededit --config` writes the fuse map of such a
configuration:

```sh
jedinspect --config design.jed > design.cfg
jedinspect --config --device LC4064ZE-TN100 design.jed
jededit --config design.cfg -o design.jed
```

```
device LC4032V-T48
fill pt 0
glb A bclk01=normal clkpol=pos
mc A6 func=d clock=bclk0 cluster=self invert=off init=reset initsrc=pt3
io A6 orp=0 mode=bypass oe=on      # pin 3
pt A6 0 A1.pin !A2.pin
pt A6 3 CLK1
```

One statement per line; `#` starts a comment. A statement names every
field of what it sets that it does not leave erased; every fuse not set
stays erased (1), so a hand-written configuration names the fields it
needs (an erased macrocell steers its cluster to macrocell n-1 and
inverts its output).

- `device` comes first: a part, with or without its package (the map
  then has no pin count).
- `fill pt 0` clears every product term first. A cleared term connects
  every input in both polarities and is false; an erased term connects
  none and is true.
- `global`: `goepol0`..`goepol3=low|high`, `goesrc0`, `goesrc1=pin|bus`,
  `zerohold=on|off`, `pull=up|down|keeper|float` (not on the ZE), and on
  the ZE `oscen=dynamic|on`, `oscreset=reset|free`, `timerout=on|off`,
  `oscout=on|off`, `timerdiv=128|1024|1048576`.
- `input CLK<n>` or `IN<n>`: `threshold=high|low`, and on the ZE `pull`
  and `guard=on|off`.
- `glb A`: `bclk01`, `bclk23=normal|pair0|pair1|inverted` (block clocks
  0 and 1 are CLK0 and CLK1, CLK0 and !CLK0, !CLK1 and CLK1, or !CLK1
  and !CLK0; likewise 2 and 3 with `pair2`, `pair3`), `clkpol=neg|pos`
  and `initpol=low|high` for the shared clock and initialization terms,
  `oebus0`..`oebus3=on|off` for the OE bus lines the shared enable term
  drives.
- `mc A3`: `xor=pt0|off`, `invert=on|off`,
  `cluster=minus2|self|plus1|minus1`, `wide=self|plus4`,
  `func=comb|latch|t|d`, `clock=bclk0..bclk3|pt1|!pt1|shared|gnd`,
  `ce=pt2|!pt2|shared|on`, `init=set|reset`, `initsrc=pt3|shared`,
  `async=pt2|off`, `pt4oe=on|off`, `inreg=on|off`.
- `io A3`: `orp=0..7`, `mode=orm|bypass|fast|!fast`,
  `oe=goe0..goe3|pt4|!pt4|on|off`, `slew=fast|slow`, `drive=pp|od`,
  `threshold=high|low`, and on the ZE `pull` and `guard`. The writer
  adds the pin as a comment.
- `gi A <n> SOURCE...` sets what GLB input `n` selects: `A3` (macrocell
  feedback), `A3.pin`, `CLK0`, `IN2`, or `none`.
- `pt A3 <k> LITERAL...` gives term `k` (0 to 4) of a macrocell,
  `pt A init|clock|oe` a shared term; a literal is `i<n>` or `!i<n>` for
  GLB input `n`, or a source, which takes a GLB input that selects it or
  the first free one that can. `1` is a term without inputs, `0` a
  cleared one.
- `fuse <n> 0|1` sets a fuse the other statements do not describe.

`name=#<n>` gives the raw value of any field; the writer uses it for
values that have no name, so a fuse map is written again fuse by fuse.
The macrocells of a GLB are numbered 0 to 15 and the GLBs A to P, then
`AX` and on (`io AX3`). Only the macrocells that have an I/O cell take
`io` settings: the even ones on the 32-I/O LC4064, the 128-I/O LC4256,
the LC4384 and the LC4512 in the 176-pin TQFP; 0, 1, 2, 4, 6, 8, 9, 10,
12 and 14 on the 160-I/O LC4256; on the 208-I/O LC4512 the even ones,
but 0, 4, 8 and 12 in GLBs D, E, H, I, L and M and their `X` GLBs.

## Stepping a fuse map

```sh
jedsim design.jed
jedsim -e 'set a=1 rst=1; clock; v C1001 *H*L; state' design.jed
jedsim --no-names -d g22v10 design.jed < steps.txt
```

`jedsim` loads a fuse map with the device decoders of `csim -f` and runs
it one transition at a time. Commands come from `-e` (separated by `;`,
the option may be repeated) or from standard input, one per line; `#`
starts a comment. On a terminal it prompts with `> `. Pins are named as
in the `.pld` next to the map (unless `--no-names`), as `P<n>` or by
number, and all levels are pin levels, so an active-low pin reads 0 when
its signal is true.

| Command | Effect |
| --- | --- |
| `set PIN=V ...` | Drive inputs with 0, 1 or X. An output pin may be driven with 0 or 1 (a conflict with the device is shown), or left to the device with `Z` (a disabled pad floats), `H` (the array keeps the level it read) or `*`, csim's test values |
| `step`, `eval` | One transition with the current levels |
| `clock [PIN]` | The clock pin high, then low; the default is the only clock pin of the map |
| `v CHARS` | One character per column, as in a csim vector: `0 1 X` drive, `C` and `K` pulse, `H L Z X` expect an output level, `*` expects nothing |
| `preload S=V ...` | Set storage (names from `state`) to 0, 1 or X, then settle |
| `osc N` | A transition, then N cycles of the ispMACH 4000ZE oscillator, which drives `OSCOUT` and, divided, `TIMEROUT` |
| `state`, `show` | Storage values; the pins of the last transition |
| `reset`, `help`, `quit` | Back to power-up; the commands and the `v` columns; stop |

Inputs start at 0. The first transition settles power-up without a clock
edge (`clock` settles first when nothing has run yet). Every transition
prints a line; an output that does not settle is `~X` (one that holds an
unknown level through its own feedback is settled, `X`), a driven output
that the device drives too is marked `(conflict)`:

```text
#3  in: clk=0 a=1 b=0 c=0 rst=1 | out: z=L y=H q1=H q0=H
#6  in: clk=0 a=1 b=0 c=0 rst=1 | out: z=L y=H q1=L q0=L
    user expected (H) for q0
1 expected level differed
```

The exit status is 0 on success, 1 if an expected level differed and 2
on an error (a bad command stops a script; a map without a decoder fails
at load). The ATF150x and XC9500XL maps use the same model as `jedcompare`.

### The ispMACH 4000ZE oscillator

```sh
jedsim -e 'set rst=0; osc 1048576; osc 2097152; state' blink.jed
```

A map that routes the oscillator or the timer of an ispMACH 4000ZE has
the inputs `OSCOUT` and `TIMEROUT` after its pins, and when its logic
stops the oscillator or resets the timer, the outputs `DYNOSCDIS` and
`TIMERRES`. Time passes only in `osc N`: it runs N cycles of the
oscillator (5 MHz nominal, so N = 5000000 is about one second) with the
other inputs as they are. Each cycle is a rising and a falling
transition of `OSCOUT`; the timer counts the rising edges and drives
`TIMEROUT` high after TIMER_DIV/2 of them and low again after TIMER_DIV
(128, 1024 or 1048576, from the map). `TIMERRES` holds the count at 0;
the timer takes it in at an edge, so that the count starts one cycle
after it goes low. While `DYNOSCDIS` is high the oscillator stops, the
timer is reset and `osc` ends early. When the logic reads `TIMEROUT`
but not `OSCOUT`, only the edges of `TIMEROUT` are transitions, so even
long runs are quick; with `OSCOUT` in use a run costs two transitions
per cycle. The other commands take no oscillator time, and `set` can
drive `OSCOUT` and `TIMEROUT` directly, for instance with `clock
TIMEROUT`; `reset` also resets the timer.

### Reading back the equations

```sh
jedsim --equations design.jed
jedsim --equations --pld design.jed > readback.pld
jedsim --equations --json --no-names design.jed
```

`--equations` prints the logic of the map instead of stepping it: the
used pins with their polarity and role, then one equation per output,
register input and control, in the style of the Expanded Product Terms
of a `.doc` file:

```text
q0.d  =>  /* clock: clk */
    a & !q0
  # b & q1

q0.ar  =>
    rst  /* shared */

y.oe  =>
    !rst
```

The equations come from the decoded model, not from a `.pld`: a pin
declared low in the `.pld` gives `!` on the left as cupl would write it,
a product row that drives several outputs (such as the global reset of
a 22V10) is repeated with `/* shared */`, an XOR is printed as
`(...) $ (...)`, and an empty sum is `0`. Enables that are always on and
resets and presets that are always off are left out, and so are buried
nodes that no pin depends on. Unnamed pins are `P<n>`. Registers name
their clock pin in a comment where the device fixes it; a clock product
term is an equation of its own (`.ck`). PLS sequencers store JK
flip-flops as D terms, so their storage is printed as
`.d = J & !Q # !K & Q` with a comment; the gates of their shared logic
plane and complement array are intermediate variables `P<n>`, numbered
after the pins. Sums are cut at 2048 products,
which a note says.

On ATF150x maps a macrocell is named after its output pin, or `MCn`
when it is buried; cascades from neighbouring macrocells are expanded
into the sum, a pin read back through its pad is `.io`, and a foldback
product is the intermediate `MCn.fb`. Clock, enable, reset, preset and
output enable are equations (`.ck` or `.le`, `.ce`, `.ar`, `.ap`,
`.oe`).

On XC9500XL maps a macrocell is named after its output pin, or
`FB<b>_<m>` when it is buried; product terms taken from neighbouring
macrocells are expanded into the sum. A pin read back through its pad is
`.io`, and `<pin>Q` is the register of a pin whose output is the
combinational sum. Clock, clock enable, reset, preset and output enable
are equations (`.ck`, `.ce`, `.ar`, `.ap`, `.oe`). A pin the map ties
to ground is printed as `= 0` with a note.

`--pld` writes the same logic as a `.pld` for the same device: a
header, `Pin` and `Pinnode` declarations and `=` equations that cupl
compiles. Compiling it and comparing the result with `jedcompare` (add
`--sequential` for registers) checks the reading; the test suite does
this for the GAL, PAL, ATV and PLS families and the ATF150x maps. A PLS
design read back this way has D storage and intermediate variables in
place of `.j` and `.k`, so its map has other fuses than the original;
`jedcompare --sequential` proves the two equivalent. On ATF150x maps use
`--no-names`: the fitter may move pins away from the names in the `.pld`. `--json` gives the description for
programs: the signals with pin, role and polarity, and the equations as
lists of products of literals.

### Choosing a source format

```sh
jedsim --devices
jedsim --formats board.jed
jedsim --equations --format=verilog board.jed > recovered.v
jedsim --equations --format=vhdl --pins board.pins board.jed > recovered.vhd
jedsim --equations --format=opal -a board.jed > recovered.eqn
jedsim --equations --format=graph-json board.jed > recovered.json
jedsim --equations --format=palasm board.jed > recovered.pds
jedsim --equations --format=abel board.jed > recovered.abl
jedsim --equations --format=abel --profile=portable board.jed > recovered.abl
jedsim --equations --format=ahdl --profile=portable board.jed > recovered.tdf
jedsim --equations --format=plusasm --profile=portable board.jed > RECOVER.PLD
```

`--devices` lists decoder bindings with package sizes and fuse counts.
Use `--formats` on the actual file to see which writers can emit its
logic and why others refuse it. [The format matrix](format-matrix.md)
lists the answer for every device of FuseCraft's test maps, how each
accepted source was checked, and what portable output leaves out. In
the IDE, File > Export Fuse Map As offers the writers `--formats`
accepts and writes the chosen one. A successful write does not guarantee
a fit. The shell truncates redirected files before launching a command.
Use `jed2pld -o FILE` when replacing an existing source file.

| Format | Result |
| --- | --- |
| `text`, `json` | Expanded equations. `--json` selects the JSON form |
| `cupl` | Same-device CUPL, also selected by `--pld`; for MAX 7000 only the parts with a CUPL entry, which `max7fit` fits (registers that power up high become active-low nodes). Use `--profile=portable` for the virtual device, up to 200 used pins |
| `graph-json` | Schema 1 with ports, numbered gates and storage. Port data and output enable are separate. Ball names and active-low labels describe physical connections. See [graph metadata](#graph-metadata) |
| `verilog`, `vhdl` | Verilog-2001 module or VHDL-93 entity named `recovered`. These are digital simulation models. Check termination, power, timing and programming options separately |
| `opal` | Boolean equations. `-a` selects `!`, `&`, `#` and `$` operators |
| `galette`, `galasm` | GALasm syntax for representable DIP GAL16V8, GAL20V8, GAL22V10 and GAL20RA10 designs |
| `palasm` | PALASM for the same PAL or GAL, which `cupl` reads back (see below) |
| `abel` | ABEL-HDL for the same device, which `cupl` reads back (see below) |
| `abel --profile=portable`, `ahdl` | Experimental Boolean source requiring `--profile=portable`. The generic Boolean writers reject transparent latches, nonzero initialization, and with `abel`, pad readback and combined asynchronous controls. `ahdl` reads a pad back through a `BIDIR` port driven by a `TRI`, and gives a register both `clrn` and `prn` (unknown when both are active, as in MAX 5000 and MAX 9000; where the device resets first, the preset is gated off by the clear) |
| `plusasm` | Portable XEPLD equations for XACT 5.0 FITEQN. Requires `--profile=portable`. Save as `RECOVER.PLD`. Pin identifiers record source positions. The fitter assigns new positions. No VMF or partition constraints are generated; `--project` writes a pinned XACT 6.0.1 project with a VMF |

#### Graph metadata

Besides the logic, the graph JSON gives each port and storage element
the following placement and control facts, where the decoder knows them:

| Key | On | Meaning |
| --- | --- | --- |
| `cell` | ports, storage | The macrocell that drives the pad or holds the state, named as the decoder names it: `FB2_5` (XC9500), `MC17` (ATF150x), `A_M3` (ispMACH 4000; `IN<pin>` for a ZE input hold latch), or the buried node name of the other CPLD readers (`LC9`, `MC3`, `GLBA0Q1`) |
| `clock_pin`, `clear_pin`, `preset_pin`, `enable_pin`, `sync_set_pin` | storage | The package pin the control comes from, through wires and inverters only: a global or dedicated clock, reset or clock enable. Absent when the control is a product term or a constant |
| `enable_pin` | output ports | The pin of an output enable that comes straight from a package pin, such as a global OE |
| `feedback` | storage | 1 when logic reads the state back: a gate, a storage input, or the pad of another known cell takes it through wires and inverters. Its own pad does not count |

PAL and GAL outputs have no separate cell: the pin names the
macrocell. `ball` gives the package position where it is not the pin
number. Placement and these keys are facts about the decoded map. The
portable writers do not carry them.

`power` and `nc` list the package pins that are not ports: each
`power` entry gives the `pin`, the supply `net` and the `ball` (empty
for a numbered package), each `nc` entry the `pin` and `ball` of a pin
the package does not connect. A pin the map uses is a port and appears
in neither list. They come from the device data jedsim decodes with:

| Devices | Source | Nets |
| --- | --- | --- |
| XC9500, XC9500XL | the package table of the decoder | `VCCINT`, `VCCIO`, `GND` |
| ispMACH 4000 | the package table of the decoder | `VCC`, `VCCIO`, `GND`, `GNDIO` |
| PAL, GAL, ATV, MAPL and the other library devices, ATF150x, MAX 7000 up to the EPM7160S, XC7300 in leaded packages, the Classic parts with a library entry | the pin records of the `fusecraft.dl` entry named like the decoded device | `VCC`, `GND`, `VEE` (the negative supply of the ECL parts) |

A library pin counts as unconnected when all of its pin records say so
and no node record uses it. The library entries describe the pins as
the CUPL compiler sees them, with one `VCC` net for all supply pins.
Without a library, `jedsim` and `jed2pld` take them from their built-in
PAL and GAL images and a table of the GAL6001 and MAPL entries.
Devices without such an entry of the same pin count have empty lists:
MAX 5000, MAX 7000 from the EPM7192 on, MAX 9000, ispLSI, FLASH370, Ultra37000,
CoolRunner-II, the EP1810 and the XC73108 PGA and BGA and XC7354 PLCC84.

`palasm` and `abel` write source in the other two languages `cupl`
reads, for the same device, so that `cupl recovered.pds` or `cupl
recovered.abl` compiles the logic back: the fuses come out the same, or
`jedsim --equations` reads the same equations from them, or
`jedcompare` proves the maps equivalent. `jed2pld --format=palasm` and
`--format=abel` write the same files (`.pds`, `.abl`).

- `palasm` writes `CHIP name device` with the CUPL device, `PIN`/`NODE`
  declarations (`/` for active low, `REGISTERED` or `COMBINATORIAL`),
  `=` and `:=`, `.TRST`, `.CLKF`, `.RSTF` and `.SETF`, and the operators
  `/ * + :+:` (see [PALASM designs](palasm.md)). It refuses the MACH
  devices, the CPLDs and the virtual device, and what PALASM has no
  words for: the pin of a registered output (`.io`) and other read
  extensions, T, JK and SR flip-flops, latches, clock enables, `.ckmux`,
  `.oemux`, `.tec`, `.byp`, input registers, intermediate variables and
  complemented control equations.
- `abel` writes a module with `device 'g22v10';` (the CUPL device, in
  lower case), `pin`/`node` declarations with `istype 'reg,invert'`,
  `'reg,buffer'` or `'com'`, `:=` for D and latch inputs, the dot
  extensions `.T .J .K .S .R .LH .OE .CLK .AR .AP .SR .SP .CE`, `.PIN` for
  `.io` and `.FB` for a registered output behind an output enable (see
  [ABEL-HDL designs](abel.md)). It refuses devices the ABEL-HDL input
  does not support, `.ckmux`, `.oemux`, `.tec`, `.byp` and other
  extensions it has no counterpart for, complemented control equations,
  and active-low registered outputs of the ATF150x and the CPLDs, which
  the ABEL-HDL input would power up at the other level.

`tests/jedsim_sources.py` round trips the 89 maps of the equation tests
(the `tests/csim_jed` designs, one design per device family, GAL, ATV,
ATF150x and PLS maps): PALASM 60 back and 29 refused, ABEL-HDL 75 back
(one of them only by 500 random sequences, as the state space is too
large for a proof) and 14 refused. The generic netlist of
`--format=abel --profile=portable` stays experimental: the ABEL-HDL input
compiles only 16 of those maps back, because the netlist gives every
register its own buried node, which PALs and GALs do not have.

The PLUSASM writer supports Boolean nodes and edge-triggered D storage.
It rejects tristate or open-drain drivers, pad readback, latches, dual-edge
clocks, nonzero initialization and simultaneous asynchronous controls.
All 77 tested exports compiled in XACT 5.0 with
`FITEQN -e RECOVER -p 73108-12PC84`. Review the resulting pin and
fit reports and verify the behavior before using a new target.

Portable CUPL retains used package positions 1 through 200. For a
larger package it assigns higher positions in order to free virtual
pins. A comment such as `/* package P291 */` records the original
position beside each changed declaration. Use the original position
for `--pins`, `jedsim` and `csim -f` with the input map.

The portable HDL writers preserve physical levels. A pin called
`/RESET` on pin 2 becomes `P2_RESET` and a low level is still a low
level. Pin files contain whitespace-separated entries, with `#` at
the start of a word introducing a comment. For example,

```text
/RESET:2  ADDR0:3
READY:18  # output
```

For equation and graph export, `--labels` enables JEDEC `NOTE PINS`.
`--pins FILE` enables it too. Explicit entries take priority over
matching companion PLD declarations, then notes, then generated names.
Pin labels may contain up to 79 bytes. For names that are reserved,
too long or otherwise invalid in CUPL, the equation writers use a
unique identifier such as `JPin9_0`. The original spelling appears
in the JSON signal's `label` field and in text and CUPL comments.
A label whose polarity differs from the name the decoder gave the pin
restates its equations in that polarity: the output or register input
and every use of the pin are negated, and a reset of the signal is a
preset (`.ar` and `.ap`, `.sr` and `.sp` change places).
Comments escape asterisks, percent signs and nonprinting or non-ASCII
bytes with a percent sign and two hex digits.

The compatibility writers for PAL and GAL use their own pin-file and
note conventions. Use `--no-names` alone to ignore external names.
`--strict` requires STX and ETX in JEDEC, checks numeric fields and
verifies supplied checksums. A zero transmission trailer disables that
check. A zero fuse checksum is checked.

For GAL16V8, GAL20V8, GAL22V10 and GAL6001 maps with the signature
present, both JSON views include it in hexadecimal. CUPL output
stores a text signature in `PartNo`. A binary signature appears as
an `@ues` comment and requires separate programming. Strict CUPL
export rejects a signature that cannot be encoded in `PartNo`.

### Selecting parts and reading Classic POF files

```sh
jedsim -d xc9536 --package pc44 --equations --format=verilog board.jed
jedsim -d ep610 --package dip24 --equations --json part.jed
jedsim --equations --format=vhdl part.pof
jedsim -e 'set P2=1; step; set P13=1; step' part.pof
```

Use a device mnemonic with `-d` when the programmer omitted the part.
For a part with several packages, append the package suffix or give it
with `--package`. The reader recognizes binary Classic POF by its file
signature and checks record sizes, matrix geometry and CRC. The Classic
decoder covers EP610 and EP600I in DIP24 or J28, EP910 and EP900I in
DIP40 or J44, and EP1810 and EP1800I in J68 or PGA68. Use
`--package pga68` or the full ordering code for a PGA. The numerical
positions follow the J68 library entry. Graph JSON supplies the physical
coordinate in `ball`, and scripts can use `set BALL_B7=1`. PGA source
uses the portable profile. Native placement is unavailable.
These are functional readback paths. The reader does not recover all
programming options.

For Classic, MAX 5000, MAX 7000, MAX 9000, GAL6001,
MAPL, XEPLD, ispLSI 1000 and 2000, FLASH370, Ultra37000 and CoolRunner-II, `csim -fl DEVICE board`
runs `board.si` against `board.jed` using the same graph as `jedsim`.
List all required inputs in ORDER. Undriven input pins start unknown.
Use physical P numbers or `BALL_` coordinates for a grid package.
In a preload vector, put `P` on the clock and `0`, `1` or `X` on a
register output to load raw Q. This skips clock and asynchronous
updates for the preload vector. A path through buffers or inversion
is accepted. A numeric preload on a combinational output is rejected.
Use `jedsim` storage names to reach buried registers.

`csim -flj` also appends the vectors to `board.jed`, with one column per
package position. This works for JEDEC maps read by these decoders and
for XC9500 and XC9500XL maps. POF and XEPLD images are refused and
left unchanged. Positions without a logic pad are written as `N`, untested,
because the decoded view does not distinguish supply, JTAG and unbonded
pins. The writer inserts `QV` in front of the `G` field. A map without
a `G` field, such as an ISE map, gets no `QV` field.

### XEPLD readback

```sh
jedsim --formats design.jed
jedsim --equations --format=verilog design.jed > design.v
jedsim -d xc7336pc44 --equations --format=graph-json design.prg
jed2pld -o RECOVER.PLD --format=plusasm --profile=portable design.jed
```

XACT 5.0 MAKEJED headings select the die and package. Give the full
device with `-d` for MAKEPRG or XACT 6.0.1 HPREP6 Intel HEX. Use
`jedinspect --xepld` to check the container even if a design uses
unsupported logic. The signature (four bytes from MAKEJED, up to eight
from XACT 6.0.1, where it is the design name) does not affect logic.

Readback covers every function block of the XC7318, XC7336, XC7354,
XC7372 and XC73108, and the XC7236A in part (below). A fast block cell gives a sum of up to four
products, an output inversion, a D or (XC7318, XC7336) toggle
flip-flop on fast clock 0 or 1, a preset or reset product (preset only
on the XC7354, XC7372 and XC73108), an output that is always enabled,
buried or enabled by FOE0 or FOE1, and feedback through the universal
interconnect matrix (UIM). A cell read back by its own block can see
its inverted output. A cell can instead take its first product alone
and lend its other four, with what it received, to the next cell
(`.EXPORT`). Lines 12 to 23 of a fast block can read FastInput pins
instead of the UIM (`.FI` in XACT 6.0.1). The XC7354, XC7372 and
XC73108 use the output inversion bit to select a fast input; their
fast outputs are always inverted, as in every fit.

A high-density cell combines two sums with its ALU: D1, its first four
products less those used as controls plus up to four of the block's
shared products, and D2, its fifth product plus up to eight shared
products, of which the last three can be gated by the cell's own
output (`.FBK`) or that of the cell before it (`.SHIFT`). Any of the
16 functions of D1 and D2 is decoded; those of both sums use
intermediate signals named `<cell>_D1` and `<cell>_D2`. The register
takes fast clock 0 or 1 or a product clock, set and reset products and
a power-up level (`.PRLD`); the output can be inverted after the
register and enabled always, by FOE0 or FOE1 or by a product. Several
sources ANDed on one UIM line (a UIM node) become an intermediate
`UIM<block>_<line>`; the fitter inverts pads into such a line with a
bit in the cell of the pad, for the FastInput pins in cells 1 to 6 of
the third and fourth lanes, and for the fast block pads of the XC7354
in the same cell of lanes 4 (FB1) and 5 (FB2); fast block pads of the
XC7372 and XC73108 are outputs only. Buried cells become nodes named
`FB<block>_<cell>`.

Power-up follows the data sheet: fast block registers start high, or
low under a reset product; high-density registers start at their
preload level (low unless `.PRLD = VCC`). The MR pin is not modelled
as a reset. On the XC7318, XC7336 and XC7354 PC44 it can be a logic
input (`MRINPUT`), read on fast block line 16 or, on the XC7336,
through the UIM.

Rejected with a diagnostic: the arithmetic carry (`.ADD`), input
registers and latches, an inverted pad whose polarity bit was not
measured, unverified fast input lines (the fifth line while pin 1 is
the master reset, the first and last line of the XC7372 PC68), pin 1
as a logic input on the XC7354 PC68 and PC84, a local feedback read
with the inversion bit set, products lent past the last cell or to an
unused cell, and pads or routes not seen in the probe fits.

The XC7236A has four high-density blocks with 21 UIM lines each. Its
fits used only combinational cells or registers on the first two fast
clocks, with outputs enabled always or by the FOE pin 32 and no shared
products; other configurations are rejected.

| Device | Package | Function blocks |
| --- | --- | --- |
| XC7318 | PC44 | FB1, FB2 (fast) |
| XC7336 | PC44 | FB1 to FB4 (fast) |
| XC7354 | PC44, PC68, PC84 | FB1, FB2 (fast), FB3 to FB6 |
| XC7372 | PC68, PC84 | FB1, FB2 (fast), FB3 to FB8 |
| XC73108 | PC84, PQ160, PG144, BG225 | FB1, FB2 (fast), FB3 to FB12 |
| XC7236A | PC44 | FB1 to FB4 (high-density, combinational or fast clock) |

The PG144 and BG225 vector numbers follow XACT's pin report order,
the 144 positions of the three outer rings row by row. Use `ball` in
graph JSON for the physical labels. Portable exports omit placement,
timing and the programmer signature. There is no native XEPLD fitter
in FuseCraft.

### Altera MAX 7000

```sh
jedsim --devices | grep '^epm7'
jedinspect --pof logic.pof
jedsim --equations --format=verilog logic.pof > logic.v
```

The POF order code selects the device and package. The 58 entries cover
EPM7032, 7064, 7128 and 7256 in S, AE and B variants, EPM7512AE and
7512B, plus EPM7160S and 7192S. Use the exact package shown by
`--devices` for an explicit `-d`. BGA, FineLine BGA and Ultra FineLine
BGA vector positions count across each row from A1 (A1 is 1, B1 is 11
in a 100-ball package, 8 in a 49-ball one). The BGA 256 of the EPM7512AE
and B has its 256 balls on a 20 by 20 grid (rows A to Y without I, O,
Q, S and X), so its positions run from 1 (A1) to 400 (Y20).
Graph JSON gives the physical coordinate in `ball`.

The decoder follows pin inputs and macrocell feedback through the
programmable interconnect array (PIA) across logic array blocks (LABs).
The S, AE and B families support direct products, sums, inversion,
XOR, buried logic, shared and parallel expanders, D and toggle
registers on either global clock (the second one is GCLK2 or GCLK1
inverted) or a product clock, clock enable, global or product clear,
product preset, all six global output enables (ten on the EPM7512, at
the 363 of their 410 selector positions that MAX+PLUS II fits use),
open-drain and slow-slew outputs, and JTAG pins used as I/O. On AE and B
a register can power up high. A cell whose turbo bit is off runs at low power; its logic reads
as with the bit on. Each family accepts only the cell settings seen in
fitted images of that family: all three accept the settings MAX+PLUS II
fits of all three have shown and 121 that Quartus II 13.0 fits of probe
designs show on S, AE and B alike; S also accepts 6 more that only
Quartus II images use, 2 of which AE accepts too. A shared expander can read other
expanders, as in MAX+PLUS II and Quartus II fits. The user code (16 bits on S, 32 on AE and B,
in the last device bits) does not change the logic.

Unknown cell modes, conflicting selections and use of reserved JTAG
pins can prevent recovery. Use `jedinspect --pof` to check the stream
in that case. `max7fit` fits all parts of the three families, of 32 to
512 cells; there is no electrical simulation. The reader also takes the
POF header of Quartus II, which leaves the high half of the bit count
of the 160- to 256-cell parts zero.
`jed2atf` converts EPM7032, EPM7064 and EPM7128 designs for the
ATF150x; see [Converting MAX 7000 programming files](#converting-max-7000-programming-files).

### Altera MAX 9000

```sh
jedsim --formats delay.pof
jedsim --equations --format=vhdl delay.pof > delay.vhd
```

The POF device field selects EPM9320 (LC84, RC208, GC280, BC356) or
EPM9320A (LC84, RC208, BC356).

**What the models cover.**

- Routing:
  - all 164 I/O pads and the four dedicated inputs;
  - row and column channels between LABs, with local feedback.
- Products and cells:
  - product sums with XOR or inversion;
  - shareable expanders;
  - combinational, D and T cells.
- Register controls:
  - product clocks, or a global clock from dedicated input 1 or 2 on
    its rising or falling edge;
  - clock enable;
  - product clear or preset, both at once giving an unknown level as
    in the MAX+PLUS II simulator;
  - the global clear, also with a product preset.
- The eleven peripheral control lines: two clocks, seven output
  enables and two clears. Each is driven by a logic cell through a
  row channel; the clear lines can also come from dedicated input 0
  or 3, either polarity.
- Pads:
  - output enable from a peripheral line, active low;
  - outputs without a source, which drive low: with an output enable
    they act as open drain;
  - I/O cell registers on inputs and outputs, clocked from dedicated
    input 1 or 2 or a clock line, cleared from a clear line and
    enabled from an output enable line or CLR0.

LC84 and RC208 use lead numbers. Grid packages number their balls in
ball order over the balls present: A1 first, then along each row, with
rows A to Y followed by AA to AF. Graph JSON reports the ball in
`ball`, and csim accepts `BALL_` names.

**What the reader rejects.**

- bidirectional pads;
- the six LAB line options no fit has used, and unverified cell
  modes;
- security and programmed user codes.

Use portable source profiles for refitting. Timing and electrical
behavior are unverified.

### Altera single-array MAX 5000

Both JEDEC and POF files are accepted for EPM5016 (D, L, P, S)
and EPM5032 (D, J, L, P, S). Supply the full package or order code
if a JEDEC file has no device note.

```sh
jedsim -d epm5016 --package L --formats board.jed
jedsim --equations --format=verilog board.pof
```

These models handle shared expanders, pad feedback, XOR, registers,
latches and global or local clocks. Latches start unknown. Simultaneous
preset and clear produce an unknown value. Use portable source profiles.
Native fitting is unavailable.

### Altera multi-array MAX 5000

Use a MAX+PLUS II POF containing matrix packets for EPM5064 (J, L),
EPM5128 (G, J, L), EPM5128A (L), EPM5130 (G, J, L, Q, W) or EPM5192
(G, J, L). The package in the POF selects the pinout. For PGA parts,
graph JSON reports physical balls. Vector positions use the equivalent
L package numbers for EPM5128 and EPM5192, and Q numbers for EPM5130.

```sh
jedsim --formats example.pof
jedsim --equations --format=verilog example.pof > example.v
```

These models cover every logic cell, buried or bonded, in each LAB:
the three-product sum and its XOR product, D registers and latches
with product or global clocks, preset, clear and output enable. A LAB
reads its own cell feedback, the dedicated inputs, its 32 shareable
expanders and 24 programmable interconnect (PIA) lines. Each PIA line
selects one logic cell or I/O pad of the device; an I/O pad read while
its own cell drives it appears as `P<n>.io`.

The reader refuses a LAB whose clock mode fuses disagree, a register
with a product clock in a LAB on the global clock, a PIA line with
several sources, and a line that selects an unbonded pad or an unused
cell. Fits from MAX+PLUS II of combinational, registered, tri-state,
expander, buried and cross-LAB designs replay on all 14 variants.
Hardware remains unverified.

### Lattice ispLSI 1000 readback

The loader uses the ispEXPERT `PART NAME` header or an explicit device
and package. Run `jedsim --devices` for the accepted spellings for
1016, 1024, 1032, 1048, 1048C, 1016E, 1032E and 1048E.

```sh
jedsim -d ispLSI1016-60LJ44 --formats board.jed
jedsim --equations --format=verilog board.jed
jedsim --equations --format=abel --profile=portable board.jed
```

Drive the active-low reset high during normal operation. The 1016 and
1016E can use Y1 as a clock instead of the reset; such a map has no
reset pin. For PGA parts use the ball names
in graph JSON. Numeric vector positions follow the equivalent PLCC84 or
PQFP128 pinout.

Readback covers direct, registered and latched input pads, logic
feedback, product banks, XOR, combinational and registered outputs,
Y0 and product clocks, and the global clock lines from the Y pins or
the clock GLB that fits have exercised. Outputs can be always on or
enabled by a product term, with either polarity. The C and E parts can
also use their global output enable pins. A registered input samples
on the rising edge of its I/O clock and a latched input is transparent
while it is low; either can invert the clock, and the global reset
clears both. Clock line sources not yet seen in a fit, unverified
dedicated routes, security or signature fields and other unsupported
control modes cause an error.

Each I/O pad and the dedicated inputs Y0 to Y3 have their pull-up
decoded, and E-die output pads also have their slew rate. The reset
pin has none.
The 1016, 1024, 1032, 1048 and 1048C have no slew control. The pin
list marks them, for example `input, pull-up` or `output, slow slew`,
and graph JSON adds `"termination": 2` and `"slew": "slow"` to the
port. An undriven input reads its pull-up: `set PIN=Z` in jedsim, or
`Z` in a csim vector, reads 1 on a pad with the pull-up and `X`
without it. The Verilog export adds a `pullup` on the port, and both
HDL exports read a floating pad as 1. The portable ABEL export writes
`PLSI property 'PULLUP pin';` and `PLSI property 'SLOWSLEW pin';`.
The ispLEVER fitter, however, takes both from its project options
(pull-up and slow slew for the whole device), so set those to match.
CUPL has no such property; its export names them in the pin comments
only. Slew has no logic model.
Use portable source profiles. The external fitter and placement
constraints are separate from readback.

### Lattice ispLSI 2000 readback

The 2032, 2064, 2096, 2128 and 2192 and their A, E, VE and VL parts
load like the 1000 family, from the `PART NAME` header
(`ispLSI2032A-110LJ44`) or `-d` (`isplsi2032alj44`); `jedsim
--devices` lists every part and package.

```sh
jedsim -d ispLSI2064VE-100LT100 --formats board.jed
jedsim --equations --format=verilog board.jed
```

Readback covers the routing pool, the four-product fast path, the
product steering and sum sharing, XOR with a product or with another
sum, combinational and registered outputs on Y0, Y1, Y2 or a product
clock, the clear from the reset pin or a product, the dedicated
inputs that are not also ISP pins (those need `ISP OFF`; maps that use
them are refused), output enables (always, GOE0, GOE1 or a megablock product)
with either output polarity, pull-ups, the slew rate and open drain
on the packages that have it (the 2128E LT176 and the VE and VL 2128
in 160-, 176- and 208-pin packages and the 2192 BGA). An open-drain
pad drives low only; graph JSON marks it `"open_drain": 1`, and HDL
exports keep the pad's enable and data. Drive the active-low reset
high during normal operation; the 2032 and the 44-pin 2064 use Y1 as
the reset pin unless the map makes Y1 a clock (`Y1_AS_RESET OFF`),
when the device has no reset. The fitter leaves the reset pin's
pull-up fuse intact whatever its option, so jedsim gives the reset
pin no pull-up. Fuses the layout does not name, codes not seen in a
fit, security and signature fields cause an error.

### Cypress FLASH370 readback

Use the package from the device marking when the JEDEC header has no
`NOTE PACKAGE` ordering code. The reader accepts binary L records and
Warp hexadecimal K records. A file must use one encoding throughout.

```sh
jedsim -d c371 --package J --formats board.jed
jedsim -d CY7C371-143JC --equations --format=verilog board.jed
jedsim -d c374g --equations --format=vhdl board.jed
jedsim -d c374g -e 'set BALL_F2=0; step' board.jed
```

| Device | Package codes |
| --- | --- |
| CY7C371, CY7C371i | A, J, Y |
| CY7C372, CY7C372i | J, Y |
| CY7C373, CY7C373i | A, J |
| CY7C374 | A, G, J, Y |
| CY7C374i | A, G, J, Y |
| CY7C375, CY7C375i | A, G, U |

For G packages the graph includes ball coordinates. Numerical positions
follow J on the 374 and A on the 375. Use `--profile=portable` for CUPL.
Native placement and programming-file generation are unavailable.

Supported logic includes combinational cells, D and T registers,
latches, shared asynchronous controls, output enables and sampled
inputs. On the 372 and 374 a buried cell can store the pad of its I/O
cell instead of its sum; the block clock polarity bit inverts its edge
or enable as it does for the other cells. The reader refuses unverified
modes including inverted asynchronous controls and 372/374 input
latches. Warp 6.3 fits only the i devices and writes no clock polarity
for a buried input latch written as `if le = '0'`, so such a file
simulates as high-transparent. The i devices reserve the programming
pin. These models have been tested with synthetic maps and compared
with vendor fitter reports. Electrical characteristics and hardware operation
remain unverified.

### Cypress Ultra37000 readback

The reader takes the part from `-d`, the `NOTE PACKAGE` ordering code or
the device line of a Warp header, and needs the package when the die
comes in several. Device names are the part and package code, for
example `cy37064p100a` or `cy37256vp256bb`.

```sh
jedsim --devices | grep '^cy37'
jedsim -d CY37064P100-125AC --equations --format=verilog board.jed
jedsim -d cy37128vp100bb --equations --format=graph-json board.jed
jedsim -d cy37256p256bg -e 'set BALL_M2=1; step' board.jed
```

| Die | Packages |
| --- | --- |
| CY37032, CY37032V | 44 PLCC (J), 44 TQFP (A), 48 FBGA (V only, BA) |
| CY37064, CY37064V | 44 PLCC and CLCC (J, Y), 44 TQFP, 84 PLCC, 100 TQFP, 100 and 48 FBGA (V only, BB, BA) |
| CY37128, CY37128V | 84 PLCC and CLCC, 100 TQFP, 160 TQFP, 100 FBGA (V only) |
| CY37192, CY37192V | 160 TQFP |
| CY37256, CY37256V | 160 TQFP and CQFP (A, U), 208 PQFP (N), 256 BGA (BG), 256 FBGA (V only, BB) |
| CY37384, CY37384V | 208 PQFP, 256 BGA |
| CY37512, CY37512V | 208 PQFP and CQFP, 256 and 352 BGA, 400 FBGA (V only) |

`--devices` lists the packages whose bonding has been measured. Ball-grid
pins count ball positions row by row from A1, so B1 of the 256 BGA, a 20
by 20 grid, is pin 21; graph JSON gives the `ball` and simulation takes
`BALL_` names. The JEDEC pin count of the 256 and 352 BGA is the number
of balls.

The model covers the product-term array and its steering, D and T
registers, latches, combinational cells, the four clock inputs and the
product-term clock with their polarity, the banked reset and preset
terms, both output enable terms of each half block with their polarity,
and input registers, latches and two-stage synchronizers on every die.
Each block reads 39 interconnect lanes, and every lane position of every
die is mapped: from vendor fits on the CY37032, and from vendor fits and
the measured lane rule, checked on held-out fits, on the larger dies.
A selection of a position that no bonded pin reaches (an input pad that
no package of the die bonds) is refused. Use `--profile=portable` for CUPL. Native
placement and programming-file generation are unavailable, and
electrical behavior is unverified.

### Xilinx CoolRunner-II readback

Use the JEDEC `N DEVICE` note or supply a complete part and package.
Choose the exact package even for devices with identical pin counts.

```sh
jedsim --devices | grep '^xc2c'
jedsim -d xc2c32a --package vq44 --formats board.jed
jedsim --equations --format=graph-json board.jed
jedsim --equations --format=vhdl board.jed
```

The decoder covers XC2C32, 32A, 64, 64A, 128, 256, 384 and 512.
For ball grids, use the `ball` values in graph JSON and the
`BALL_` prefix in simulation. The P numbers for these packages are
indices in package record order. DI numbers identify die pads.
Both `csim -f` and `jedsim` accept positions above 255.

The model covers routed sums, XOR, buried and pin feedback, registers,
dual-edge clocks, latches, open drain and tristate drivers. It refuses
unknown interconnect patterns, unverified clock codes, divided clocks,
active DataGATE inputs, voltage-reference inputs and unsupported global
enables. Graph JSON reports input termination. Electrical behavior and
bank voltage compatibility have not been qualified. Use portable HDL
for simulation. These paths provide no ISE placement or programming
file generation.

### Recovering an editable project

```sh
jedsim --project recovered original.jed
jedsim --project recovered --validate original.jed
python3 recovered/validate.py
```

`--project DIR` writes an editable project into a new directory. The
family of the map selects the target:

| Family | Project |
|---|---|
| ATF150x AS | CUPL, fitted by `cupl -jxm1` |
| MAX 7000 parts with a CUPL entry | CUPL, fitted by `cupl -jxm1` and `max7fit` |
| MAX 7000 parts without a CUPL entry (EPM7192S, EPM7256, EPM7512), or any MAX 7000 part with `--format=vhdl` or `--format=verilog` | Quartus II 13.0, VHDL (`--format=verilog` for Verilog) |
| ispMACH 4000 parts with a CUPL entry | CUPL, fitted by `cupl -jxm1`, then `machfitr` with `recovered.lci` |
| ispMACH 4000 V, B, C, ZC and ZE parts (any package) with `--format=abel` | ispLEVER Classic 2.1, ABEL with an `.lct` constraint file |
| XC9500, XC9500XL | Xilinx ISE, VHDL (`--format=verilog` for Verilog) |
| MAX 5000, MAX 9000, classic EPLDs (EP600 to EP1810) without a CUPL entry, and classic EPLDs or MAX 7000 with `--format=ahdl` | MAX+PLUS II 10.2, AHDL with an ACF |
| ispLSI 1000, 1000E, 1048C, 2000, 2000A, 2000E, 2000VE, 2000VL | ispLEVER Classic 2.1, ABEL with an `.xpn` pin file |
| XC7318, XC7336, XC7354 (PC44, PC68), XC7372, XC73108 | XACT 6.0.1, PLUSASM with the pins locked in the source and a VMF for XACT 5.0 |
| GAL, PAL and other maps that export as native CUPL | CUPL, compiled by `cupl -jxm1` and checked by `csim -f` with test vectors |
| GAL16V8, GAL20V8, GAL22V10, PAL22V10 and the small combinational PALs with `--format=verilog` or `--format=vhdl` | FuseCraft Verilog or VHDL with a `.pins` file, compiled by `cupl -j --top recovered` and checked by `csim -f` with test vectors |
| any other (FLASH370, Ultra37000, XC7354 PC84, XC7236A, CoolRunner-II, ATF150x BE) | refused; export HDL with `--equations --format=vhdl --profile=portable` |

In the IDE, **File > New Project from JED/POF** runs this command, then
the checks of `validate.py` with the programs that come with FuseCraft (no
Python needed), shows the result and opens the recovered source; for a
refused family it offers the HDL export
(`doc/help/getting-started.html`, *New Project from JED/POF*).

The older forms `--equations --pld --project` and `--equations
--format=vhdl --profile=native --project` still work. `--labels` and
`--pins FILE` name the pins as for an export.

Every project directory contains the following files:
- the recovered sources;
- `original.jed` or `original.pof`, a copy of the input;
- `project.json`, which lists the target, the build steps, the decoded
  device options and the options the target cannot set. When jedsim had
  `-d DEVICE` (a PAL map, whose fuses do not name the device), its
  `decoder` entry holds the name, and `validate.py` passes it to
  `jedcompare` and `jedsim --options`. An `unknown levels` entry says
  why the original leaves some levels unknown (a MAX 5000 or MAX 9000
  register whose clear and preset can be active together);
- `validate.py`, which needs Python 3.

`validate.py` runs the build steps and proves the rebuilt map
equivalent to the original with `jedcompare`. It tries `--sequential`,
then `--registers`, then `--sequential --max-inputs 20`, then
`--sequential --wide`, and where `project.json` names `unknown levels`,
then `--sequential --match-unknown` (outputs unknown in both maps at the
same step agree: a MAX 5000 or MAX 9000 register whose clear and preset
are active together is unknown in the device model, as in the MAX+PLUS
II simulator, and the rebuilt register must be unknown at the same
steps). Then it
compares the device options of the two maps (`jedsim --options`). It
prints one of the following results and records it in `project.json`:

| Result | Exit status | Meaning |
|---|---|---|
| `PASS` | 0 | equivalent logic and equal options |
| `FAIL` | 1 | a build step failed, the logic differs, or an option differs |
| `INCONCLUSIVE` | 2 | no proof within the limits of `jedcompare`, or a map it cannot read |
| `NOT RUN` | 3 | a tool is missing, such as Xilinx ISE (Quartus II, MAX+PLUS II, ispLEVER, XACT: `INCONCLUSIVE`) |

The output of every command goes to `validate.log`. FuseCraft programs
come from `--tools DIR`, `$FUSECRAFT_BIN`, the directory of the `jedsim`
that wrote the project, then `PATH`. Xilinx ISE comes from `PATH`,
Quartus II from `$FUSECRAFT_QUARTUS`, MAX+PLUS II from `$FUSECRAFT_MAXPLUS`,
ispLEVER Classic from `$FUSECRAFT_ISPLEVER` and XACT 6.0.1 from
`$FUSECRAFT_XEPLD`, then `PATH` (see
[Recovering a Quartus II project](#recovering-a-quartus-ii-project),
[a MAX+PLUS II project](#recovering-a-max-plus-ii-project),
[an ispLEVER Classic project](#recovering-an-isplever-classic-project) and
[an XACT project](#recovering-an-xact-project)).
`--no-build` compares a map that is already built, for example by ISE
on another machine. `--validate` runs the script as soon as the project
is written. Then the exit status of `jedsim` is 0 for `PASS`, 1 for
`FAIL` and 2 for the other results.

### Device options

```sh
jedsim --options design.jed
```

`--options` prints the settings of a map that its logic does not show,
one `KEY VALUE` per line:
- `security` comes from the G field of a JEDEC file;
- ATF150x: `jtag`, `pin-keep`, `power-reset`, `tdi-pullup` and
  `tms-pullup` (with JTAG), `input-transition-detection`, `power-down`,
  `user-code`, and for every output pin `slew`, `open-drain` and
  `power`;
- XC9500: `read-protection`, `write-protection`, `user-code`,
  `termination` (XC9500XL), and for every output pin `slew` and `power`;
- MAX 7000: `security` (the POF security field), `jtag`, `user-code`,
  and for every output pin `slew`, `open-drain` and `power` (`low` when
  the turbo bit of its cell is off);
- ispMACH 4000: `zero-hold`, `termination` (all pins; on the ZE per pin),
  and for every used pin `threshold`, for an output pin also `slew` and
  `open-drain`.

Register power-up states are part of the logic: `jedcompare
--sequential` checks them.

### ATF150x projects

The project is `recovered.pld`. Its device options are `PROPERTY ATMEL`
statements at the end of the file. A map with JTAG on gets the `isp`
mnemonic, such as `f1502ispplcc44`, which reserves the JTAG pins.

```sh
cd recovered
cupl -jxm1 recovered.pld
jedcompare --sequential original.jed recovered.jed
```

`validate.py` runs the fitter in the legacy mode
(`FUSECRAFT_FIT150X_MODE=legacy`), as `project.json` says. The extended
mode cannot turn the pin keeper on.

The following options are not carried over, and the validation fails
when the original has them:
- a user code (UES) other than `0xFFFF`: cupl has no property for it;
- a slew rate that is fast on some output pins and slow on others: the
  `output_fast` property sets all output pins or none;
- input transition detection on exactly two of the three clock pins.

The project writer refuses BE maps, power-down controls and
combinational hold loops. Check timing before programming a part.

### MAX 7000 projects

```sh
jedsim --project recovered design.pof
cd recovered
cupl -jxm1 recovered.pld
jedcompare --sequential original.pof recovered.pof
```

A MAX 7000 programming file whose part has a CUPL entry (see the MAX
7000S, AE and B entries in `doc/device-implementation.md`) becomes a
CUPL project for that entry, which `cupl -j` fits with `max7fit`. The
device options are `PROPERTY ALTERA` statements: `jtag = off`, `slew =
slow` (all outputs slow) or `output_fast` with the fast output pins
(where some are slow), `mc_power` with the output pins whose cells run
at low power (`mc_power = on` where all of them do, which puts the
buried cells at low power too, as MAX+PLUS II's `TURBO_BIT = OFF` for a
whole design does), `open_drain` with the open-drain pins, and
`usercode` with a user code that is not erased; long lists take several
statements. On AE and B a register
can power up high, but a cupl register starts low. The project declares
such a node active low and writes the logic of its complement; max7fit
then stores the complement, which powers up high.

Every buried cell keeps its number: the node of cell n is `Pinnode
p+n = LCn`, where p is the number of pins of the entry (`Pinnode 101 =
LC1` on a TQFP100), the node numbering of the CUPL MAX 7000 entries.
max7fit puts such a node into the cell of its number, so a design that
filled the part is placed as in the original fit, and it may then take
the cell settings that fits of all three families have shown (see
`max7fit` in `doc/help/fitters.html`). Where they do not fit so,
max7fit maps the design again reading the shared expanders as the
original fit does: an expander counts as the inputs of its term against
the 36 a LAB reads, it may be the XOR term together with another
literal, and each node keeps the inputs the project gives it. Where the
nodes still cannot all take their cells, max7fit warns and places them
freely. A cell that drives a
global output enable stays a node even when it only repeats another
signal (`LC104 = LC46;`): each enable reaches only some cells, and the
refit may need that one to reach it.

A user code other than all ones becomes `PROPERTY ALTERA {usercode =
1234};` (four hex digits on S, eight on AE and B), which max7fit writes
into the last device bits. The power mode of a buried cell is not
compared: `--options` lists the output pins only.

The EPM7192S, EPM7256 and EPM7512 parts have no CUPL entry. For them
the project is a Quartus II project; `--format=cupl` refuses them. The
EPM7160S has CUPL entries in its three packages, so its maps get CUPL
projects that max7fit fits, and Quartus II projects with
`--format=vhdl` or `--format=verilog`.

### ispMACH 4000 projects

```sh
jedsim --project recovered design.jed
cd recovered
cupl -jxm1 recovered.pld
machfitr recovered.pla -lci recovered.lci
jedcompare --sequential original.jed recovered.jed
```

An ispMACH 4000 fuse map whose part has a CUPL entry (the TQFP
packages) becomes a CUPL project for that entry. `cupl -j` fits it with
`machfitr`, which does not read pad settings from the `.pld`. So the
project also holds `recovered.lci`, a constraint file with the pad
settings of the map, and the build fits the PLA of cupl again with it:
- `[PULLUP]`: the termination of all pins (`Default`), or on the ZE of
  each used pin;
- `[SLEWRATE]`: the slow and the fast output pins;
- `[IO TYPES]`: `LVCMOS33` for a pin with the high threshold, `LVCMOS18`
  for the low one, with `_OD` for an open-drain output.

The zero hold time is `machfitr -sh`. machfitr starts every register
low, so a register that powers up high (ispLEVER sets one for a preset)
is written as an active-low node with the logic of its complement, as
for MAX 7000; `jedsim --equations --pld` does the same. The ball grid
packages have no CUPL entry, so the command refuses them; write an
ispLEVER Classic project for them with `--format=abel` (see
[Recovering an ispLEVER Classic project](#recovering-an-isplever-classic-project)),
or export them with `--equations --format=vhdl --profile=portable`.

### GAL and PAL projects

```sh
jedsim --project recovered design.jed
cd recovered
cupl -jxm1 recovered.pld
csim -f recovered
jedcompare --sequential original.jed recovered.jed
```

A map that `jedsim --equations --pld` writes as a `.pld` for its own
device (GAL, PAL, ATV and the other simple PLDs) becomes a CUPL project.
The PartNo line carries the signature of the map. The project also
holds `recovered.si`, test vectors for every used pin. jedsim steps the
original map with the model of `csim -f` to get their expected levels:
the first vector holds the inputs low, every second vector after it
pulses the clocks, and the inputs take every combination for a small
combinational design, or pseudo-random values otherwise. `csim -f`
checks the rebuilt map against them before `jedcompare` proves it
equivalent. When `jedcompare` finds no proof, for example because the
original reads a floating pin, the `INCONCLUSIVE` result says that the
rebuilt map passed the vectors. Output columns are expected as csim
reads them: a disabled output floats. A map with an output that does
not settle (a latch built from gates, which csim stops at) gets no
vectors, and the manifest says so. The vectors stay useful as a test bench when the design is
changed.

cupl writes no G field, so a secured original is reported as not
carried.

#### Verilog and VHDL

```sh
jedsim --project recovered --format=verilog design.jed
cd recovered
cupl -j --top recovered --pins recovered.pins g22v10 recovered.v
csim -f recovered
jedcompare --sequential original.jed recovered.jed
```

With `--format=verilog` or `--format=vhdl`, a GAL16V8, GAL20V8,
GAL22V10, PAL22V10 or small combinational PAL map (PAL10L8 to PAL20P2,
the devices of [Verilog designs](verilog.md#device-support)) becomes a
project for FuseCraft's own Verilog or VHDL front end instead:
`recovered.v` or `recovered.vhd`, a module or entity `recovered` with a
port for each used pin, `recovered.pins` with the pin of each port, and
`recovered.si`. `validate.py` compiles them with `cupl -j --top
recovered --pins recovered.pins DEVICE` and checks the result with the
vectors and `jedcompare` as for a CUPL project. Without `--format`, or
with `--format=cupl`, the map is still a CUPL project.

The ports are named after their pins (`P23`, or `P23_name` with a pin
name of the map), and the vectors name the package pins, so `csim -f`
checks them without the source. The source states the logic of the map
as gates and registers, with the asynchronous reset, the synchronous
preset of the GAL22V10 and each output enable; the power-up state is
that of the device. Where the original drives a pin from the complement
of a register, `cupl --top` keeps the register in the macrocell of that
pin with an active-low output, as the original has it.

A combinational output that other logic reads is an `inout` port, and
the readers read the pin, as the GAL does: an output enable of one
product term that reads another output then still fits, where the logic
behind that output would not. On a GAL16V8 or GAL20V8 the registered
outputs are enabled by the active-low output enable pin (pin 11 or 13)
even where the map does not name it. A loop through the pin of an output
that can be disabled is pad feedback and is kept.

cupl writes no PartNo for an HDL design, so a signature of the original
is reported as not carried, besides the device options that are not.

jedsim refuses, with the reason, the maps that `cupl --top` cannot
express:

- devices without a Verilog or VHDL mapping, such as PAL16L8, PAL16R8,
  GAL18V10, ATF750C or ATF2500 (omit `--format` for a CUPL project where
  the map has one);
- a combinational loop, such as a latch of two cross-coupled outputs,
  since the front ends reject combinational cycles;
- on a GAL16V8 or GAL20V8 in registered mode, a registered output whose
  data is a constant or its own state: without the power-up level,
  which `cupl --top` does not take, synthesis turns the register into a
  constant, and the combinational output that remains cannot share the
  output enable pin of the registered outputs;
- latches, dual-edge registers, an asynchronous preset and open-drain
  outputs, which no supported GAL has but the decoder could report.

### Recovering a Xilinx ISE project

```sh
jedsim --project recovered original.jed
cd recovered
sh build.sh
python3 validate.py --no-build
```

For XC9500 and XC9500XL maps, the project contains synthesizable VHDL
or Verilog for Xilinx ISE (`--profile=native`). The model differs from
the functional model in three places:
- pads are read directly;
- storage uses asynchronous clear before preset and the rising edge;
- an output without an enable is driven unconditionally.

An unknown power-up state has no initial value. Latches, dual-edge
storage, synchronous set and open drain are refused. The XC9500
decoder produces none of them.

The project also contains the following files:
- `recovered.ucf` with one `LOC` per used pad (the ball name on CS and
  BG packages), and `SLEW` and `PWR_MODE` for every output pin;
- the XST project and script;
- `build.sh`, which runs `xst`, `ngdbuild`, `cpldfit` and `hprep6`.
  `validate.py` runs the same four commands.

ISE needs a speed grade in the part name. It comes from `-d`, as in
`-d XC95144XL-10-TQ100`, or from the `N DEVICE` note that ISE writes
into its maps. Without either, the command refuses. On XC9500XL parts
`cpldfit` gets the decoded input termination, `-terminate keeper` or
`-terminate float`. `hprep6 -n` gets the user code as four characters;
a user code with other bytes is not carried over. ISE does not write
read or write protection into a map: the programmer sets it, so a
protected original fails the validation. Macrocell placement is not
preserved.

A Verilog simulator treats the time-zero change of a clock net from
X to 1 as a `posedge`. This happens, for example, with an inverted
clock pin held low. Hardware and VHDL `rising_edge` do not see this
edge. A Verilog simulation of the native model can therefore load its
registers once at time zero. Simulate the VHDL model, or compare the
refitted map with `jedcompare`.

### Recovering a Quartus II project

```sh
jedsim --project recovered design.pof
cd recovered
quartus_sh --flow compile recovered
jedcompare --sequential original.pof recovered.pof
```

A MAX 7000 programming file whose part has no CUPL entry becomes a
Quartus II 13.0 SP1 project. So does any MAX 7000 file with
`--format=vhdl` or `--format=verilog`. The project contains these
files:
- `recovered.vhd` (or `recovered.v`), a synthesizable model with the
  top-level entity `recovered`, written as for an ISE project (see
  below);
- `recovered.qpf` and `recovered.qsf`, the Quartus II project;
- `original.pof`, `project.json` and `validate.py`, as for every
  project. `project.json` names the toolchain `quartus`.

`recovered.qsf` sets the following:
- `FAMILY` (`MAX7000S`, `MAX7000AE` or `MAX7000B`) and `DEVICE`, the
  order code with the speed grade, such as `EPM7512AETC144-10`. The
  speed grade comes from `-d`, as in `-d EPM7512AETC144-10`, or from
  the device name in the POF, which Quartus II and max7fit `-p` write.
  Without either, the project uses the slowest grade and
  `project.json` warns about it. Quartus II 13.0 lacks some packages of
  the FuseCraft tables, such as the EPM7512B in PQFP 208, and the command
  refuses them;
- `set_location_assignment PIN_n -to NAME` for every used pin, with
  the ball name (`PIN_A1`) on grid arrays;
- settings that keep the recovered logic and pins:
  `RESERVE_ALL_UNUSED_PINS "AS INPUT TRI-STATED"` (Quartus II would
  otherwise drive unused pins low), `ALLOW_POWER_UP_DONT_CARE OFF`,
  `REMOVE_DUPLICATE_REGISTERS OFF`, `AUTO_OPEN_DRAIN_PINS OFF` and
  `SLOW_SLEW_RATE OFF`;
- `MAX7000_OPTIMIZATION_TECHNIQUE AREA`: the recovered logic filled the
  part once, and optimized for speed a large design may no longer fit
  ("Can't pack LABs");
- the device options: `SECURITY_BIT`, `MAX7000_ENABLE_JTAG_BST_SUPPORT`
  and the user code (`MAX7000S_JTAG_USER_CODE` with 16 bits on S,
  `MAX7000_JTAG_USER_CODE` with 32 bits on AE and B);
- `SLOW_SLEW_RATE ON` for each slow output pin.

An open-drain output is an `OPNDRN` primitive in the HDL (library
`altera`). A register that powers up high has the initial value `'1'`,
which Quartus II keeps as its power-up level. The turbo bit is
`AUTO_TURBO_BIT ON` when every output cell has it, and `OFF` when none
does. When the output cells differ, `AUTO_TURBO_BIT` takes the setting
of the outputs that are driven by a constant, if those agree, and is
`ON` otherwise. Each other cell gets `MAX7000_INDIVIDUAL_TURBO_BIT`
(`ON` or `OFF`). Quartus II takes that assignment for a register or a
kept node, but not for a pin or a constant. So the assignment names the
register in the pin's own cell, or else the net that drives the pin,
which the HDL marks with the `keep` attribute, and
`MAX7000_IGNORE_LCELL_BUFFERS OFF` keeps it as a cell. A register of
another cell (one register driving two pins, say) reaches the pin
through a cell that only repeats it, with a turbo bit of its own, so
such a pin gets the kept net too. Quartus II may still put a register
in a buried cell that feeds a separate pin cell; that pin cell then
keeps the global setting, and `validate.py` reports the pin's power
mode as a difference.

Quartus II 13.0 SP1 accepted each of these assignment names and
values. Round trips through it reproduce the options of the original.
jedsim refuses a POF whose security field is set, so a project never
has `SECURITY_BIT ON`. Macrocell placement is not preserved. Check
timing separately.

`validate.py` runs `quartus_sh --flow compile recovered`, then
compares `recovered.pof` with the original. The Quartus II programs
come from `$FUSECRAFT_QUARTUS`, then `PATH`. `FUSECRAFT_QUARTUS` is either
the Quartus II `bin` directory or a command that runs the Quartus
program named by its first argument, such as a Wine wrapper:

```sh
#!/bin/sh
# quartus-wine: run a Quartus II program under Wine in the current directory
program=$1; shift
exec wine "C:\\altera\\13.0sp1\\quartus\\bin\\$program.exe" "$@"
```

```sh
FUSECRAFT_QUARTUS=/path/to/quartus-wine python3 recovered/validate.py
```

Without Quartus II, the result is `INCONCLUSIVE: Quartus not available`.
A compile needs no license: the Web Edition covers MAX 7000.

The decoder reads only the cell settings that it has seen in fits.
Quartus II uses some settings that MAX+PLUS II and max7fit do not, so
jedsim refuses some Quartus II files with `unsupported MAX 7000 cell
mode`. The same can happen to the rebuilt `recovered.pof`. jedcompare
then cannot read it, and the result is `INCONCLUSIVE`.

### Recovering a MAX+PLUS II project

```sh
jedsim --project recovered design.pof
jedsim --project recovered --format=ahdl ep610.jed
cd recovered
maxplus2 -c -i recovered
jedcompare --sequential original.pof recovered.pof
```

MAX 5000 and MAX 9000 maps (JEDEC or POF) become MAX+PLUS II 10.2
projects; classic EPLD maps (EP600 to EP1810) do when the device has no
CUPL entry or with `--format=ahdl`, and MAX 7000 maps with
`--format=ahdl`. The project directory holds:

- `recovered.tdf`, the logic in portable AHDL (the restrictions of
  `--format=ahdl --profile=portable` apply: no latches or nonzero
  power-up levels; a pad that logic reads back is a `BIDIR` port, locked
  as `BIDIR_PIN`, and a register with clear and preset gets both `clrn`
  and `prn`);
- `recovered.acf`, with the device, one pin lock per used pad, the
  device family and the device options: security bit, and for MAX 7000
  JTAG, the user code and per-pin slow slew rate (`SLOW_SLEW_RATE`) and
  low power (`TURBO_BIT = OFF`).

The part is the ordering code with its speed grade: the device name in
a POF (`EPM5128JC-2`), the PART or DEVICE field of a JEDEC header, or
`-d` (`-d EP610IPC-15`). Without one, the project uses the slowest grade
MAX+PLUS II lists for the package and `project.json` warns about it.
Classic EPLDs share one fuse layout per package between the EP610,
EP610I and EP600I (and the 900 and 1800 parts); without a name, the
project uses the commercial EP610, EP910 or EP1810 part. Logic cell
placement is not preserved. Check timing separately.

`validate.py` runs `maxplus2 -c -i recovered`, which writes
`recovered.pof`, then compares it with the original. `maxplus2` comes
from `$FUSECRAFT_MAXPLUS`, then `PATH`. `FUSECRAFT_MAXPLUS` is the MAX+PLUS
II directory or a command that runs the program named by its first
argument in the current directory, such as a Wine wrapper:

```sh
#!/bin/sh
# maxplus-wine: run MAX+PLUS II under Wine in the current directory
program=$1; shift
exec wine "C:\\maxplus2\\$program.exe" "$@" > maxplus.log 2>&1
```

Without MAX+PLUS II, the result is `INCONCLUSIVE: MAX+PLUS II not
available`. MAX+PLUS II needs its license for the families of the
project.

### Recovering an ispLEVER Classic project

```sh
jedsim --project recovered design.jed
jedsim --project recovered --format=abel lc4064v.jed
```

ispLSI 1000, 1000E, 1048C and 2000 maps become ispLEVER Classic 2.1 projects:

- `recovered.abl`, the logic in portable ABEL; its pins carry no
  numbers. An I/O cell latch of a pad stays a latch (`q := pad;` with
  `q.lh` its enable) of `REGTYPE q IOC`; its clear, the global reset,
  is left to `Y1_AS_RESET` (an explicit `.ar` would make the compiler
  build the latch from gates in a GLB);
- `recovered.xpn`, the pin file of the fitter, with one lock per used
  pad (a pin number, or a ball on the grid arrays);
- `options.par`, the device options of the fitter: the part, Y1 as the
  reset pin and `ISP_EXCEPT_Y2` when the Y2 pin (also the ISP clock) is
  an input (ispLSI 1016, 2032 and the 44-pin 2064), the pull-ups, the slew rate (ispLSI 1000E
  and 2000), open drain (ispLSI 2000) and security. The fitter sets
  open drain for the whole device, on every I/O cell in use: a map
  whose used pads are all open drain gets `OPENDRAIN ON` in
  `options.par` and `PLSI PROPERTY 'OPENDRAIN ON';` in `recovered.abl`;
  in any other map an open-drain pad is written as an output enable
  that drives low only, and the pad setting is listed as not carried.
  Outputs that bypass the routing pool (ispLSI 1048C) get
  `PLSI PROPERTY 'CRIT pin';`. Per-pin `PLSI PROPERTY` pull-up, slew
  and open-drain lines change no fuse.

The part (`ispLSI1016-60LJ44`) comes from `-d` or the PART NAME of the
JEDEC header; without a speed grade, the project uses the slowest and
`project.json` warns about it. The fitter sets the pull-up and the slew
rate for all pads; when the pads of the map differ, the option of the
majority is used and the others are listed as not carried. Logic
placement is not preserved. Check timing separately.

`validate.py` runs the ispEXPERT compiler steps of the ispLEVER Classic
project navigator (`ahdl2blf`, `iblifopt`, `iblflink`, `idiofft`, then
`dpm` twice), which write `recovered.jed`, and compares it with the
original. The programs come from `$FUSECRAFT_ISPLEVER`, then `PATH`.
`FUSECRAFT_ISPLEVER` is a directory that holds the programs or a command
that runs the program named by its first argument in the current
directory with the environment of an ispLEVER command prompt; `dpm` is
the compiler of `ispcpld\bin`. Without ispLEVER Classic, the result is
`INCONCLUSIVE: ispLEVER Classic not available`.

With `--format=abel`, ispMACH 4000 maps of the V, B, C, ZC and ZE
series (LC4032 to LC4512, every package) become ispLEVER Classic 2.1
projects too:

- `recovered.abl`, the logic in ABEL; its pins carry no numbers and it
  names no device. The cell has no inverter after the register, so a
  register that `jedsim --equations` names active low (a pin register
  that powers up high) is written by the level of its pin: its data and
  every read inverted, its reset and preset swapped and its power-up
  level inverted. A T input behind the inverter of the cell (`!q.t` in
  `jedsim --equations`) is written as the complement of its sum,
  `q.T = !(...)`. A signal whose equation uses the XOR of its cell (two
  sums joined by `$`) is declared `'xor'`: without it ispLEVER's D/T
  synthesis may merge the two sums, which can take twice the product
  terms of the map and then not fit under its pin locks. A ZE map that uses the oscillator or the timer gets an
  instance of ispLEVER's `OSCTIMER` macro (declared `external`, so that
  the linker keeps it as the primitive) with the timer divider of the
  map (`XLAT_OSCTIMER(..., 1048576)`); the equations read its `OSCOUT`
  and `TIMEROUT` and drive its `DYNOSCDIS` and `TIMERRES`, with 0 where
  the map keeps the oscillator on or the timer free running. An output
  that only repeats `OSCOUT` or `TIMEROUT` reads it through a node
  (`osc_timer_TIMEROUT`): lpf4k keeps a signal that is just the
  oscillator output in the block of its macrocell;
- `recovered.lct`, the constraint file of the project: the part
  (`[Device]`) and the parent constraint file of its family
  (`[Revision]`, such as `lc4k64v.lci`, which the fitter needs to place
  the logic as ispLEVER does), no node collapsing (the macrocells of the
  map stay nodes, so each block needs no more inputs and product terms
  than in the original placement; a map with a sum of more than 16
  product terms also lets the fitter split sums at 16 terms, so that
  part of a wide sum can move to a block with room; a map that uses the
  XOR of a cell turns D/T synthesis off, so that each register keeps
  its type and its XOR), the zero hold time and security
  (`[Global Constraints]`), a location for each used pin (a pin number,
  or a ball on the grid arrays), the power-up level of each register
  (`[Register Powerup]`), the termination (`[Pullup]`, of all pins, or
  on the ZE of each pin), the slew rate (`[SLEWRATE]`) and the input
  threshold and open drain (`[IO TYPES]`: `LVCMOS33` for the high
  threshold, `LVCMOS18` for the low one, with `_OD` for open drain).

The part (`LC4064V-75T100C`) comes from `-d` or the DEVICE NAME of the
map; without a speed grade, the project uses the slowest commercial one
(75, or 7 on the ZE; the LA automotive parts `LA4128V-75TN100E`) and
`project.json` warns about it. The speed grade and temperature range do
not change the fuses. A map whose timer divider fuses select none of
the three dividers is refused.

`validate.py` runs the steps of the ispLEVER Classic project navigator
for an ABEL source of the family: `ahdl2blf`, `mblifopt`, `mblflink`,
`impsrc` (which reads `recovered.lct`), then `abelvci` and the step it
writes options for, three times (`mblifopt`, `mdiofft`, `prefit`), and
the fitter `lpf4k` with the device template of the part (such as
`m4s_64_64` for a 64-cell V, B or C part with 64 I/O pins), which
writes `recovered.jed`. These are programs of `ispcpld\bin`. Logic
placement is not preserved. Check timing separately.

### Recovering an XACT project

```sh
jedsim --project recovered design.jed
jedsim -d xc73108pc84 --project recovered design.prg
```

XC7318, XC7336, XC7354 (PC44 and PC68), XC7372 and XC73108 maps (XACT
5.0 MAKEJED or MAKEPRG files, XACT 6.0.1 `NAME.PRG`) become XACT 6.0.1
projects. XACT 6.0.1 has no XC7354 PC84 and no XC7236A; those maps are
refused (`--equations --format=plusasm --profile=portable` still writes
PLUSASM for XACT 5.0 FITEQN). XACT runs under DOS, so the files have 8.3
names:

- `RECOVER.PLD`, the logic in PLUSASM with every used pad locked in the
  source (`INPUTPIN P79 PIN 79`, a ball on the PG144 and BG225:
  `PIN E1`). It is the portable PLUSASM of
  [the export](#xepld-readback) with output enables (`.TRST`), which the
  refit checks, and without the refusal of registers that power up
  high (see below);
- `RECOVER.VMF`, the same pin locks for XACT 5.0 (`FITEQN -f`): the part
  on the first line, then `NAME PIN79` or `NAME PINE01`, with CR LF line
  ends;
- `RECOVER.CTL`, the options of XEMAKE6: a single device, the part,
  FastCLK optimisation on, unused pads not driven, the pin locks of the
  design honoured, and pin 1 of a PLCC package (also the master reset)
  as an input (`MRINPUT: ON`) when the design uses it.

The part (`XC73108-12PC84`) comes from the MAKEJED heading. XACT 6.0.1
programming files name no part, so `-d` gives the package and the
project uses grade -5 of the XC7318 and XC7336 and -12 of the others;
`project.json` warns about it, as it does when the heading names a grade
the data sheet does not list. The fitter places the logic again: no
PARTITION statement fixes a macrocell, and buried cells and timing may
change. Check timing separately. XEMAKE6 also chooses whether a
register holds the pin level or its inverse, whatever the source says,
so a refit can power up with other output levels than the original
fit, and jedcompare then reports a difference at the first step. The
source therefore states no power-up level.

`validate.py` runs `xemake6 -r -p PART RECOVER.PLD RECOVER.PRG`, then
compares `RECOVER.PRG` with the original (read with `-d` of the
package). `xemake6` comes from `$FUSECRAFT_XEPLD`, then `PATH`.
`FUSECRAFT_XEPLD` is a directory that holds the program or a command that
runs the program named by its first argument in the current directory,
such as a DOSBox-X wrapper that mounts the XACT tree as C: and the
project as D:, sets `XACT`, `PATH` and `TEMP`, deletes the earlier
outputs of the design (XEMAKE6 rebuilds only what it thinks is stale
and ignores changes of the CTL file) and runs
`XEMAKE6 -r -p PART RECOVER.PLD RECOVER.PRG`. Without XACT, the result
is `INCONCLUSIVE: XACT 6.0.1 not available`.

### Fuzzing the readers

`tests/fuzz/jed_readers.c` passes each input to the JEDEC reader under
every policy, the jed2pld compatibility reader, the XEPLD reader and
the POF readers. An accepted map must have fuse states of 0 or 1 within
the reader limit. An ordinary build replays the seed corpus in the
`jed_readers_corpus` test. The seeds are the checked-in maps and the
images that the family tests generate. To fuzz with Clang and libFuzzer:

```sh
cmake -S . -B build-fuzz -DCMAKE_C_COMPILER=clang -DFUSECRAFT_BUILD_FUZZERS=ON \
  -DCMAKE_C_FLAGS="-fsanitize=fuzzer-no-link,address,undefined" \
  -DFUSECRAFT_BUILD_GUI=OFF -DFUSECRAFT_BUILD_MACHFITR=OFF
cmake --build build-fuzz --target jed_readers_fuzz
python3 tests/fuzz/corpus.py corpus
build-fuzz/bin/jed_readers_fuzz -max_total_time=600 -max_len=200000 corpus
```

Replay a saved input with an ordinary build:
`build/bin/jed_readers_fuzz crash-INPUT`. The CI job fuzzes for ten
minutes and keeps any failing input as an artifact. The device decoders
behind the readers are exercised separately by `tests/jedsim_mutate.py`.

## Converting a file with jed2pld

```sh
jed2pld -s -dGAL22V10 --pins board.pins -o out.pld chip.jed
jed2pld --format=opal -a -o - chip.jed
jed2pld --strict --format=galette -o chip.asm chip.jed
jed2pld --format=verilog -o chip.v chip.jed
jed2pld --format=cupl --profile=native -o recovered.pld chip.jed
```

The default output is CUPL beside the input. `-s` silences the banner,
`-e FILE` selects the error log, and `-o -` writes to standard output.
A successful file conversion replaces the destination using a sibling
temporary file. Use distinct input, pin, log and output paths.

The PAL, GAL and MAPL compatibility path includes the original programmer
variants, pin labels, OPAL page notation and checksum warnings. It works
without a device library. `--strict` turns warnings into errors. The
compatibility reader sums all eight bits of each transmission byte.
The standard FuseCraft reader sums the low seven bits. The original
CUPL restrictions apply by default. Select `--profile=native`
for the FuseCraft CUPL writer. The newer source formats use FuseCraft's
decoder. Both commands include a compact subset of the generated
models for the 80 compatibility layouts when the installed library
is absent. Other devices may need the full library. An explicit
`-u LIBRARY` must resolve. MAPL128 and MAPL144 support stepping and
equation export. Native MAPL fitting requires external software.


## Converting MAX 7000 programming files

```sh
jed2atf board.pof                         # board.atf.jed
jed2atf -o board.jed --slew slow board.pof
jed2atf --keep work --place free board.pof
```

The ATF1502, ATF1504 and ATF1508 take the place of an EPM7032, EPM7064
or EPM7128 in the same package: the pins and the macrocell behind each
pin are the same, but the fuse maps are not. `jed2atf` reads the
programming file of the EPM part and writes the fuse map of the ATF150x:

| Input | Output | Packages |
| --- | --- | --- |
| EPM7032S, EPM7032AE | ATF1502AS, ATF1502ASV | PLCC44, TQFP44 |
| EPM7064S, EPM7064AE | ATF1504AS, ATF1504ASV | PLCC44, TQFP44, PLCC84, TQFP100 |
| EPM7128S, EPM7128AE | ATF1508AS, ATF1508ASV | PLCC84, TQFP100, PQFP100, PQFP160 |

The 5 V S parts become AS parts, the 3.3 V AE parts ASV parts; the two
versions have the same fuse map, and `--tech` names the one to report.
The 2.5 V B parts have no ATF150x counterpart and are refused, as are
the larger dies and the BGA, TQFP48 and TQFP144 packages.

The conversion has three steps:
1. The [MAX 7000 reader](#altera-max-7000) of `jedsim` decodes the
   programming file. A cell mode or route it does not know stops the
   conversion with its message; nothing is guessed.
2. The logic becomes a cupl design for the ATF150x: every pin keeps its
   number, and every buried macrocell keeps its number as a `Pinnode`
   (macrocell n is `Pinnode 600+n` in both families). A cell that drives
   its own pin is written as that pin. Shared expanders become nodes
   that the fitter puts on foldback terms or folds into the sums;
   parallel expanders are part of the sums, which the fitter builds with
   cascaded product terms where they need more than five. cupl compiles
   the design and runs the ATF150x fitter. `--place free` lets the
   fitter choose the buried macrocells; with `--place auto`, the
   default, it does so only when the design does not fit with the
   macrocells of the input.
3. `jedcompare --registers` (see [Matching registers](#matching-registers))
   proves the new map equivalent to the programming file, from power-up
   on. Only a proven map is written. `--allow-unproven` writes it
   anyway, with a warning and exit status 3.

`--keep DIR` keeps the cupl design, the fit report and the cupl log.

The options of the ATF150x take defaults for a replacement:

| Option | Default | |
| --- | --- | --- |
| `--jtag auto\|on\|off` | auto | The JTAG port stays, so that the part can be programmed in the circuit, unless the design uses one of its pins: then they are I/O pins as in the input. |
| `--keeper on\|off` | on | Bus keepers hold the I/O pins, so that pins the design does not drive do not float. |
| `--power-reset on\|off` | on | The registers start at 0 after power-up, as they do in the EPM part. |
| `--slew fast\|slow` | fast | Output slew rate of all outputs. |
| `--security on\|off` | off | The security fuse. |
| `--cascade on\|off` | on | Cascaded product terms for sums of more than five products. Without the option, a design that does not fit or is not proven with them is fitted again without; the summary then says "no cascades". |
| `--unused float\|ground` | float | Unused pins that the programming file drives low: left undriven, or driven low as well. |

With the JTAG port kept, TDI and TMS get their pull-ups. Pins that the
programming file drives low only because the design does not use them
are left to the bus keepers; the summary lists them, and the proof
leaves them out unless `--unused ground` drives them low too. Open-drain
outputs stay open drain. The summary names the target, the macrocells,
product terms and foldback terms the fit takes, and the proof.

Not carried over: the timing (the ATF150x has its own delays, see the
path delays of the fit report), slew rates per pin, the bus keepers and
pull-ups of an AE part and the security setting of the programming file
(the reader refuses a programming file with security set).

### From an EPM7128S to an ATF1508AS in the circuit

An EPM7128SLC84 design on a board with a JTAG header:

```sh
jed2atf -o board.jed board.pof
jed2svf board.jed                         # board.svf
openocd -f interface/ftdi/um232h.cfg \
        -c 'transport select jtag; adapter speed 1000' \
        -c 'jtag newtap atf1508 tap -irlen 10 -expected-id 0x0150803f' \
        -c 'init; svf -tap atf1508.tap -progress board.svf; shutdown'
```

`jed2atf` prints, for example:

```text
board.jed: epm7128splcc84 -> f1508ispplcc84 (ATF1508AS), JTAG on, macrocells as in the input
  logic cells 112/128, product terms 205, foldbacks 0/128
  equivalent from power-up: 19 outputs, 34 inputs, registers 90 and 90 (90 matched)
```

Use the interface configuration of the JTAG adapter at hand. The
ATF1508ASV answers with the IDCODE `0x0151803f`. The SVF file checks the
IDCODE, erases the device, programs it and verifies it; see
[ATF150x files](#atf150x-files). The JTAG port of the EPM part and that
of the ATF150x are on the same pins, so a board that programmed the EPM
part in the circuit can program the ATF150x. This sequence has not been
tried on hardware here.

## JTAG programming files

```sh
jed2svf design.jed                        # design.svf: erase, program, verify
jed2svf -o design.xsvf design.jed         # the same as XSVF
jed2svf --mode verify -o check.svf design.jed
jed2svf --mode erase -d ATF1504AS -o erase.svf design.jed
jed2svf --to-jed -o back.jed design.svf   # the fuse map the file programs
jed2svf --trace design.xsvf               # the commands, one per line
```

`jed2svf` writes the file a JTAG player needs to program a device in
the circuit: SVF (Serial Vector Format) for players such as OpenOCD or
UrJTAG, XSVF, its compact binary form, for small players such as a
microcontroller. It does not drive any hardware itself. The extension of
`-o` (`.svf`, `.xsvf`) or `--format svf|xsvf` chooses the format; without
`-o` the file is the fuse map's name with `.svf` (or `.xsvf`).

The device comes from `-d`, else from the fuse map: an `N DEVICE` note,
a `Device` line of the design text (as cupl and the fitters write it),
an ispMACH 4000 part named in a `NOTE DEVICE NAME` field, or the fuse
count. Devices (`--list-devices`):

- the ATF1502AS, ATF1504AS and ATF1508AS in all packages, with their
  ASV and ASL versions; the BE versions program differently and are
  refused;
- the XC9500XL family (XC9536XL, XC9572XL, XC95144XL, XC95288XL) and the
  5 V XC9500 family (XC9536, XC9572, XC95108, XC95144, XC95216,
  XC95288), as `xc95fit` writes their maps. An XC95216 map and an
  XC95288XL map have the same fuse count; without an `N DEVICE` note
  name the device with `-d`;
- the ispMACH 4000 parts (LC4032 to LC4512 in the V, B, C, ZC and ZE
  versions, and the LA parts) in all packages. The fuse count tells
  only the die, not the part, so the map or `-d` must name it;
- the EPM7032S, EPM7064S and EPM7128S, from their POF (see [MAX 7000S
  files](#max-7000s-files)). The POF names the device.

| Option | Meaning |
|---|---|
| `--mode program` | (default) erase, program every word, verify |
| `--no-erase`, `--no-verify` | leave out those steps of `program` |
| `--mode verify` | compare the device with the fuse map |
| `--mode erase` | erase the device |
| `--mode blank` | check that every word of the device is erased |
| `--protect` | set the read protection after the verify; a `G1` field in the fuse map, or the security bit of a POF, does the same |
| `--any-revision` | the IDCODE check accepts every revision of the device |
| `-d DEVICE` | `ATF1504AS`, `ATF1508ASV`, `XC95144XL`, `LC4064ZE`, or a device name such as `f1504plcc84`, `xc95144xl-10-tq100` or `LC4064V-T44` |

Each file first checks the IDCODE of the device. Without a named
version the check accepts the AS and the ASV versions alike; `-d
ATF1504AS` or `-d ATF1504ASV` makes it check for that one.

### ATF150x files

The ATF150x has a 10-bit instruction register. The file enters
in-system configuration mode, erases the device (210 ms), programs the
flash words one after the other (30 ms each), reads every word back and
compares it (20 ms per read), and leaves configuration mode. The words
are those of the fuse map; flash bits that no fuse uses are programmed
as 1, the erased state.

Two words are programmed out of order. The configuration word, which
holds the arming switch that lets the outputs drive, comes after every
other word. The JTAG word comes last, after the verify: it holds the
read protection and the choice between the JTAG pins and user I/O, and
both take effect at once. A fuse map with the JTAG pins as user I/O
(cupl's default for the devices without `isp` in their name, `JTAG OFF`)
can be programmed this way once: afterwards the device no longer answers
on those pins. jed2svf says so when it writes such a file.

Waits are written as times (`RUNTEST IDLE 3.00E-02 SEC;`); in XSVF as
microseconds. The ATF1504AS and ATF1508AS files follow the documented
flash layout of these devices but have not yet been tried on hardware.

The instruction codes, the flash layout, the order of the words and the
mapping between JEDEC fuses and flash bits follow the documentation of
Project Bureau (`third_party/prjbureau/README.fusecraft.md`).

### XC9500XL and XC9500 files

These devices have an 8-bit instruction register. The file checks the
IDCODE (on the XC9500 also the die revision, 2; `--any-revision`
accepts the others too) and the instruction register, enters in-system programming mode, erases the device (200 ms
on the XC9500XL; the rows and the interconnect array, 1.3 s each, on the
XC9500), programs it, leaves and enters programming mode again and
verifies every word.

- XC9500XL: a word holds one column of one row of every function block;
  a row is loaded word by word and programmed at once (20 ms), then its
  status is read.
- XC9500: every word of every function block is programmed on its own
  (640 µs on the XC9536, 320 µs on the XC9572, 160 µs on the larger
  devices), and the next shift reads the status of the last one.

Waits are clock counts at the 1 MHz the file asks for (`FREQUENCY 1E6
HZ`), and a shift that reads a status is followed by the wait again, so
that an XSVF player that repeats it (XSVF files repeat a failed
comparison up to 32 times) waits before each try. The blank check uses
the blank check instruction on the XC9500XL and reads every word on the
XC9500.

The verify leaves out the write protection bits (row 11, column 0 on
the XC9500XL; row 68, column 0 on the XC9500): played back, a file that
only verifies leaves them unknown. `--protect` programs the read
protection of every function block after the verify; a read-protected
device cannot be verified, so `--mode verify --protect` is refused.

The instruction set, the registers and the programming times follow the
documentation of Project Combine (`third_party/prjcombine/README.fusecraft.md`).

### ispMACH 4000 files

These devices have an 8-bit instruction register and program their fuse
array a row at a time; a row is a line of the fuse map (100 rows on most
dies, 95 on the LC4064 with 32 I/O cells, the LC4256 with up to 128 I/O
cells, the LC4384 and the LC4512), shifted with column 0 first. The file:

1. checks the IDCODE. Its top four bits, the revision, are left out on
   the V, B and C parts; the check takes them in on the ZC and ZE parts
   and one of them on the LC4256V/B/C with up to 128 I/O cells, unless
   `--any-revision` is given;
2. loads the boundary scan register with zeros (`SAMPLE/PRELOAD`): the
   pins hold it while the device is in programming mode;
3. enters programming mode (20 ms), erases the device (200 ms, then 200
   ms of `ISC_DISCHARGE`), sets the address to the first row and
   programs the rows one after the other (13 ms each; the address counts
   on by itself);
4. verifies: it addresses the first row again and reads each row (1 ms
   before each shift);
5. programs the USERCODE if the map has a `U` field (`UH0000C2A5`, binary
   digits or `UA` text; 13 ms) and checks it;
6. sets the read protection with `--protect` or a `G1` field (50 ms);
7. programs the DONE bit twice (50 ms each), leaves programming mode
   (200 ms) and checks that the instruction register captures the DONE
   bit set (`1D`).

The waits are written as clocks and times (`RUNTEST IDLE 3 TCK 1.30E-02
SEC;`), in XSVF as microseconds. The end states are Pause-IR and
Pause-DR, so that the device does not pass through Run-Test/Idle, where
it acts on the instruction, before a wait; `ISC_ADDRESS_INIT` is
followed by `STATE IDLE` to take effect. `--mode verify` reads the rows
(and the USERCODE of a `U` field) and checks the DONE bit; `--mode blank`
checks that every row and the USERCODE read as erased (all 1).

Played back, the model keeps the fuse array, the address register with
its counting, the USERCODE, the read protection and the DONE bit. It
accepts an erase as short as 100 ms and a discharge as short as 10 ms.
The fuse map it writes names the part in an `N DEVICE` note and has a
`UH` field for a programmed USERCODE and `G1` when the file sets the
read protection. These files have not yet been tried on hardware.

### MAX 7000S files

```sh
jed2svf design.pof                        # design.svf: erase, program, verify
jed2svf --mode verify -o check.svf design.pof
jed2svf --protect -o secure.xsvf design.pof   # the same, then the security bit, as XSVF
jed2svf --mode blank -o blank.svf design.pof
jed2svf --to-jed -d EPM7128SLC84 -o back.pof design.svf
```

For the EPM7032S, EPM7064S and EPM7128S jed2svf reads the POF (as
`max7fit` writes it, or from another source) and writes an SVF file
in the form of the SVF and Jam files published for these devices: for
the POF of each such file, jed2svf writes the same commands. **These
files have not been tried on hardware.**

The instruction register has 10 bits. The file enters programming mode,
checks the silicon ID (the device answers "ALTERA" and its density in
two read registers; the IDCODE is not used), erases the whole device
(100 ms), then programs the rows one after the other (30 ms each): 127
rows on the EPM7032S, 143 on the EPM7064S and 163 on the EPM7128S. A row
is an address, 237 to 273 bits with one or two bits set, and two data
words of 40 bits per logic array block. The first 88 rows hold the
product terms, five bits per macrocell; the others the macrocell
settings, the pads, the interconnect selections and the global output
enables, one bit per macrocell. The verify reads each row back, one
fifth of a word at a time (five reads for a product-term row, one for
the others), and leaves programming mode. An erase and a program end
with a one-bit shift that stays in Pause-DR for 50 clocks.

The program images of the Jam files that MAX+PLUS II writes with each
fit match the rows jed2svf writes for the same POF: 96 fits of the
EPM7032S, EPM7064S and EPM7128S, with every control of the cells, all
six global output enables, the second global clock as GCLK1 inverted
and user codes. They place device bit 1, which selects GCLK1 inverted
as the second global clock, in row 113 of every density; the 16 bits
of the user code (device bits 11 to 26) in rows 107 to 122 (112 to 127
on the EPM7128S), macrocell 3 of the LAB that holds the device bits;
and the global output enables that no published file uses (all six on
the EPM7064S, the sixth on the EPM7128S) where jed2svf already put
them. The user code is programmed, verified and read back with
`--to-jed`.

Some bits of the POF have no known place in the rows. They hold the
same value in every published file; a POF that sets them otherwise is
refused.

The other modes follow the procedures of the Jam files, run the way an
SVF converter runs them (with the silicon ID compared, not read). Each
was compared, operation by operation (the erase, every row program
with its address and data, every read with its expected value and mask,
the instructions between them), with the Jam files of 94 of the fits
above and with the Jam files Quartus II wrote for four other designs.
**None of these modes has been tried on hardware either.** The sequences:

- the security bit (`--protect`, or a POF that sets it): after the
  verify, the row whose address has only bit n - 109 set (between rows
  106 and 107) is programmed with zeros, next to an `03E`: before the
  row with `--protect`, after it when the POF sets the bit (the order
  of the Jam files' `DO_SECURE`). Played back, the bit comes out as `G1`
  in a fuse map and as the POF's security field. A verify of such a POF
  reads as for any other; `--protect` with a mode that does not program
  is refused;
- `--mode erase`: the bulk erase, then rows 101 and 102 (bits 0 and 1
  of every pad) programmed with zeros, as the Jam files' `ERASE` does;
- `--mode blank`: the reads of the verify, in read mode `03A`,
  expecting ones, except rows 101 and 102 (`BLANKCHECK`);
- `--mode verify`: read mode `03A` (`VERIFY`); the verify after a
  program reads in both `036` and `032`;
- `--no-erase`: the program sequence without the bulk erase. No Jam file
  has this; it is meant for a device known to be erased.

Entering and leaving programming mode wait 1 ms, as in the published
SVF files; the Jam files (of MAX+PLUS II and of Quartus II) wait 10 ms.

XSVF files have the same commands. The waits in Pause-DR and Pause-IR
after an erase or program pulse are written as `XWAIT` (50 µs at the
1 MHz of the file; the reference player clocks TCK for each
microsecond); the others as `XRUNTEST`.

An EPM7128S on a board, with OpenOCD and an FT232H adapter (the TAP
answers IDCODE 071280DD, read here by OpenOCD, not by the file):

```sh
jed2svf -o board.svf board.pof
openocd -f interface/ftdi/um232h.cfg \
        -c 'transport select jtag; adapter speed 1000' \
        -c 'jtag newtap epm7128s tap -irlen 10 -expected-id 0x071280dd' \
        -c 'init; svf -tap epm7128s.tap -progress board.svf; shutdown'
```

`--to-jed` plays an SVF file of these devices (from jed2svf or from
other tools; the device is the one whose address register the file
shifts) and writes the bits it programs. With `-o` ending in `.pof` and
`-d` naming the part with its package (`EPM7128SLC84`), the output is a
POF, which `jedsim` reads; otherwise a fuse map with the POF's bit
numbering.

### Playing a file back

`--to-jed` reads an SVF or XSVF file, from jed2svf or from other tools,
runs it through a model of the device's TAP controller and its
programming logic, and writes the fuse map the device would hold at the
end (`-o` is required; `-o -` writes to stdout). The device is the one
whose IDCODE the file checks, or `-d`. Every file jed2svf writes is
played back this way before it is kept, and the fuses must come out as
in the map.

The model follows the TAP through the states each command passes,
including Pause-DR and Pause-IR end states, so the files of other tools
play as well: values carried over from the previous command (TDI, MASK,
SMASK), `HIR`/`TIR`/`HDR`/`TDR` for other devices in the chain (their
bits are passed by), `ENDIR`/`ENDDR`, `STATE`, `FREQUENCY`, `TRST`, and
`RUNTEST` with clock counts, times, `MAXIMUM` and `ENDSTATE`. XSVF data
shifts in parts (`XSDRB`, `XSDRC`, `XSDRE` and their TDO forms) and `XWAIT`
are understood. Refused, with a message: `PIO` and `PIOMAP`, `XSDRINC`
and the XSVF instructions after `XWAIT`. On the XC9500 families the
model does not know the per-block erase and the programming with a
counting address (`FERASE`, `FPGMI`); it reports them as problems.

What the playback reports (exit status 1):

- a TDO value that differs from what the model shifts out, e.g. an
  IDCODE of another device or a verify that would fail;
- an erase, program or read that is given less time than the device
  needs (when the file says how long: a time, or clocks after
  `FREQUENCY`);
- fuses the file neither erases, programs nor verifies; they are
  written as erased.

A file that only verifies still gives a fuse map: the model takes the
values the file expects to read where it cannot tell itself. `--trace`
prints the commands of a file with every value resolved, one per line
(`TDO` under its mask); two files that program the same way give the
same `SIR` and `SDR` lines.
