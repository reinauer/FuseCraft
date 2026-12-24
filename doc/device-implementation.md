# Device implementation and deliberate differences

## Catalogs and default library

| Sources | Entries | Behavior |
| --- | ---: | --- |
| `devices/Atmel/*.dev` | 85 | Preserve the catalog's records and order |
| `devices/cupl/*.dev` | 624 | Preserve the catalog's records, including both `p16l8` entries |
| `devices/eprom/*.dev` | 6 | 27C64, 27C128 and 27C256 EPROM entries |
| `devices/cpld/*.dev` | 111 | `f1504a`, `f1504aj`, `f1504at`, `f1504atj`, `mach211`, eleven XC9500XL, sixty ispMACH 4000, thirteen MAX 7000S and twenty-two MAX 7000AE and B entries |
| `devices/pld/*.dev` | 10 | `p7c335`, `p20cg10lcc`, `p20p10` and seven active-high PALs |
| `devices/manifest.json` | 787 selected | Atmel precedence; every entry has a family registration |
| `devices/families/*.dev` | 453 native/PROM interfaces | Hardware descriptions with the deliberate differences below |
| `devices/fitters/*.dev` | 334 external-fitter interfaces | Compiler exchange contracts; archival images are exact except `f1502plcc44` and `f1504plcc44` |

The normal build compiles and installs `fusecraft.dl` from the two complete
catalogs, the three supplementary catalogs and registered hardware and fitter
families. The format-5 manifest requires all 787 entries to come from those
family descriptions; missing registrations fail instead of falling back to archival device images.
Catalogs retain lookup order, directory flags and reviewed compatibility
metadata. Hardware models include the connection, feedback, startup and
package repairs below; ATV5000 supplies the missing internal-node records.
The default catalog has no `devices/interfaces` directory. The build
needs no binary device library or target executable, including
when cross-compiling. Source/manifests and compiler changes trigger rebuilding.
Optional supporting data cannot overwrite the generated default library.

The catalogs describe the existing compiler interface. They do not add a
fitter or simulator architecture where the tools lack one. External-fitter
entries describe invocation and input formats, not their internal fuse maps.
The 453 native/PROM interfaces include four complementary-output PALs,
two PAL10H20P8 and two PAL10H20G8 packages, four ECL PAL1016P4/P8 DIP interfaces,
one PAL1016C4, one PAL1016PE8, eight simple combinational PALs,
48 fixed PAL6/PAL8/PAL12/PAL14/PAL16/PAL18/PAL20/PAL24 combinational and registered package interfaces,
four small and ten larger programmable-polarity PAL interfaces,
four PAL16P8/RP interfaces,
16 PAL19 input-register/latch and output-register package interfaces,
14 PAL20RP ordinary/enhanced package interfaces, two PAL20P8 packages,
12 SP/RSP and 12 S/RS interfaces,
five PAL18G8/PAL20G10 package views,
one PAL16RA8 and six PAL/GAL20RA10 interfaces,
two PAL22RX8 package interfaces, nine PAL20X4/X8/X10 package interfaces,
eight PAL20XRP4/6/8/10 package interfaces,
12 GAL16VP8/GAL20VP8 interfaces, 14 standard GAL16V8 interfaces, 20 GAL20V8
DIP/PLCC and CP interfaces, eight PALCE16V8HD interfaces (`g16v8h*`), eight
ATF750C package/options, four ATV750/750B package interfaces, seven 22V10
interfaces, four ATF2500C package/keeper combinations and four ATV2500/2500B
package interfaces, plus six PLC16V8/PLC20V8 and three PLC18V8Z compiler
views, five PEEL CV/CG package views, six GAL20XV10 routing/package views and
four GAL24V10 compiler-map views.
The ATV5000 adds one PLCC68 quadrant-based model. GAL26CV12 and PAL26V12
add two PLCC28 configurable-register models. PAL18V8 adds a DIP20 model.
PAL18P8 and PAL18U8 add two DIP20 models.

PAL18N8 adds a DIP20 NAND decoder.

PAL22VP10 adds a shared configurable-cell model for DIP24 and PLCC28.

Eight ispGAL16Z8 package/mode views use the V8 hardware model.

PLS161 and PLS173 add three shared-array DIP24/PLCC28 interfaces.

PAL1016RD8/RM4/RD4/LD8/LD4/LM4 and PLSI1016LD4 add ten ECL storage package
models.

PLS103, PLS162 and PLS163 add three single-product gate models.

PAL32VX10 adds two packages; PAL23S8 adds one observation-register model;
PLS151 adds one bidirectional gate model.
PLS155 adds one shared-array sequencer model with four JK registers.
PLS157 adds one mixed-control sequencer model with six JK registers.
PLS159 adds one shared-array sequencer model with eight JK registers.
The final native migration covers all 101 previously separate interfaces:
two PAL12P10 packages reuse the large-polarity PAL backend, and 34 PAL,
32 IFL and 33 special-logic interfaces use named native graphs. These include
the special 22V10 modes. Their graph descriptions preserve every archival
image byte while deriving resource identities from named declarations.
Explicit compiler address contracts retain unresolved placement operands;
catalog coverage does not assert a complete physical interpretation of them.
`devcompile.py devices --catalog-only` builds the combined archival catalog
without family replacements. The individual source catalogs are retained
in full and still compile independently.

## External-fitter family contracts

All 334 external-fitter entries are supplied by 69 source families in
`devices/fitters`. Reusable terminal capabilities produce the ordinary,
registered, latched and bidirectional input views; explicit pin and internal
node maps place those capabilities. Shared exchange settings retain extension
aliases, fitter names, device arguments and PLA options for every package,
speed and programming variant. Compiler IDs and repeated records are generated
from those declarations rather than separately listed for every view.

The six MACH110/120/130/210/215/220 contracts also include named product and
mode resources and grouped control routes. Their cell and routing templates
retain the compiler's original selection graph, address fields and metadata.
A route's source kind is explicit; `compiler_link` does not identify whether
its source is a signal or product resource. These graphs preserve fitting
contracts and do not add a native fitter or establish a complete silicon
fuse map for those devices.

Every emitted image except `f1502plcc44`, `f1504plcc44`, the nine
entries of "Node numbers past 255", the eight entries of "XC9500
package pins" and the ten entries of "XC9500 internal nodes" is byte-identical to its selected archival image; "ATF1504 PLCC44 nodes and pin-4 views" and "ATF1502 PLCC44
nodes and pin-4 views" describe the pin records added to the first two.
Identity includes inactive address markers,
spare capacities, sequence descriptors,
compatibility bytes, empty argument records and unusual terminal mappings.
For example, F1504 PLCC68 retains compiler signal 33 at terminal 32, and
several XC package contracts retain signal 130 at terminal 140. Repeated
terminal views are explicit exact repeats; conflicting views are rejected.
These retained mappings are compatibility data, not corrections to package
pinouts. Archival descriptions remain unchanged.

`devfitters` compares 282 complete images with their archival images,
audits the 66 pin records added to `f1504plcc44`, the 34 added to
`f1502plcc44` and the 877 node lines past 255, requires the archival
image of each entry with corrected XC9500 pins or internal nodes once the
corrections are undone, and checks default and selected catalogs,
all native-reader results and fitter exchange output for both data polarities.
The generic interfaces also exercise caller-assigned terminal numbers. It
rejects malformed capabilities, selectors, resource references, repetitions,
registrations and instance bindings. The tests use `cupl -b`; they do not
invoke proprietary fitting executables or establish physical-device behavior.

## PROM output enables

ABS simulation combines every declared PROM chip-enable input in its
connection group. All must be high at the physical pin for the output to
drive; a low enable dominates an unknown one. Undeclared enables retain
the compiler interface's always-enabled convention. This changes no memory
words or device records. `csim_prom_enables` covers the 13 targets with enable
connections, input phases, omitted pins, unknown levels and reordered links.

## Generic PROM memory targets

`families/prom.dev` supplies all fourteen 4-bit, 8-bit and 16-bit targets,
from 32 to 8192 words. The sources give address and data buses in bit-zero-first
order, power pins and active-high compiler enable inputs. These are generic
compiler interfaces, not named vendor devices or programmer algorithms.
Their enable convention must not be mistaken for a manufacturer's chip-select
polarity. The backend derives address widths, word counts, data-bit operands,
input line IDs and enable connections; the inactive configuration-fuse marker
stays in the binary backend.

Eleven compiled images retain every catalog record byte, including plots,
empty fitter arguments and inactive metadata. `ra13p8` changes only its
input-line slot count from 16 to 17, matching its sixteen pin records plus
the reserved line. The native reader allocates an additional slot, so the
old count did not lose a pin. Initial equation capacity remains unchanged. The two 16-bit targets use
revision 4 and generated pin IDs in physical order. All archival sources
remain unchanged.

`devprom` checks the complete emitted images, rejects overlapping or incomplete
pin maps, and compares every HEX word and plot word with independent Boolean
truth tables. It exercises every address/data bit, signal polarity and
all three library paths, with ABS simulation as an additional check.
PROM output uses `cupl -h` ASCII hex; these targets do not add a JEDEC decoder.
`ra5p16` removes a connection destination for pin 6, which has no output
node; pin 6 remains its enable input. `ra6p16` uses all six address pins and
sixteen data outputs, with no enable input. Its duplicate pin-6 enable
record has no connection and loses lookup precedence to address bit 5;
the generated image omits it and reduces input slots from 10 to 9. Its
array count becomes 64 instead of 32, matching the header's word count.
The PROM writer uses that header count, and PROM capacity checks do not
consume the array's term limit. Independent 63-term compilation confirms
that the correction preserves the complete 64-word image. The exact audit
retains every remaining record byte, including inactive operands.

## 27C64, 27C128 and 27C256 EPROMs

`families/prom.dev` also supplies the six EPROM targets `27c64dip`,
`27c128dip`, `27c256dip` and their `plcc` packages. Their JEDEC
DIP28 and PLCC32 pinouts agree with the archival entries. Address and data
buses are listed A0 and D0 first; ground, supply, CE and OE complete the
map, and VPP, PGM and unused pins are unconnected. CE and OE are control
inputs (pin kind 15): designs may declare and simulate them, but as in the
archival entries they have no enable connections, so outputs stay driven.
Revision 1 and an initial equation capacity of 140 are retained.

The generated images correct four archival defects:

- All six entries record 13 address bits. The 27C128 and 27C256 images use
  14 and 15, so their HEX files cover all 16384 and 32768 words. With 13
  bits, every word with A13 or A14 set was wrong.
- The archival fuse count is zero, which cannot hold the two OR arrays;
  `cupl` rejects those entries as a bad library file. The generated count is
  words times data width, as for the other PROM targets.
- The PLCC32 entries kept the DIP's 21 input-line slots for 24 pin records.
  The generated count is 25.
- Pin and node records use the family's 131072 inactive-fuse marker instead
  of zero.

The archival descriptions remain unchanged. `devprom` asserts each archival
value before applying these corrections and requires every other record
byte to match. It checks every HEX word of both phases against an
independent truth table through the default and standalone libraries, with
the control inputs declared, and verifies that `cupl` rejects the archival
entries.

## XC9500XL entries

`xc9536xlpc44`, `xc9536xlvq44`, `xc9536xlvq64`, `xc9572xlpc44`,
`xc9572xlvq44`, `xc9572xlvq64`, `xc9572xltq100`, `xc95144xltq100`,
`xc95144xltq144`, `xc95288xltq144` and `xc95288xlpq208` name the 3.3 V
XC9500XL devices in their numbered packages. `fitters/xc9536xl.dev`,
`xc9572xl.dev`, `xc95144xl.dev` and `xc95288xl.dev` describe them like the
5 V XC9500 entries: the fitting program `xc95fit`, the same compiler,
simulation, extension alias and PLA settings. Every I/O pin has the
combinational, registered, buried-register and `.io` views, and the three
global clock pins also the clock view. Ground, supply and the four JTAG pins
have no logic views. Buried nodes are numbered from the pin after the last
package pin, one per macrocell: 145–288 on `xc95144xltq144`, 145–432 on
`xc95288xltq144` and 209–496 on `xc95288xlpq208`. The header counts the
device's macrocells as internal nodes. Ball-grid packages have no entries:
CUPL pins are numbers.

These entries have no archival images; the catalog descriptions are the
compiled fitter images. `cupl` compiles designs for them, writes the PLA
file and starts `xc95fit`, which writes the fuse map (`.jed`) and a fit
report (`.fit`) next to the design; a design that does not fit makes
`cupl` report that the fitter could not fit it. `xc95fit` is described in
[the JEDEC tools](jed-tools.md#xc9500xl-configurations):
[mapping](jed-tools.md#mapping-xc9500xl-designs) and
[fitting XC9500XL designs](jed-tools.md#fitting-xc9500xl-designs).

## XC9500 package pins

The 5 V XC9500 entries record every package pin with its role. An I/O pin
has the combinational, registered, buried-register (`.int`) and `.io`
views. The global clock, set/reset and output-enable pins (GCK, GSR and
GTS) also have the clock view. Ground and supply pins have one view of
their role, the four JTAG pins (TDI, TMS, TCK and TDO) are recorded as
ground, and unconnected pins as not connected. `xc95180pq160` and
`xc95180hq208` keep their records unchanged. `cupl` starts `xc95fit` for
these entries ([fitting XC9500 designs](jed-tools.md#fitting-xc9500-designs)),
which refuses the two `xc95180` entries and a signal on an unconnected
pin.

The archival records of 33 pins in eight entries do not match their
packages. The generated images record these pins as follows:

| Entry | Pins | Archival record | Package pin |
|---|---|---|---|
| `xc9536pc44` | 39, 40, 42 | I/O | I/O and GSR, GTS2, GTS1 |
| `xc9536vq44` | 26 | ground | supply (VCCIO) |
| `xc9536vq44` | 33, 34, 36 | I/O | I/O and GSR, GTS2, GTS1 |
| `xc9572pq100` | 3, 8 | I/O and global pin | I/O |
| `xc9572pq100` | 4, 9, 21, 26, 36, 45, 48, 75, 82 | ground | not connected |
| `xc95108pq160` | 3, 67 | ground | not connected |
| `xc95144pq160` | 2, 4 | I/O | I/O and GTS3, GTS4 |
| `xc95144pq160` | 38, 39 | not connected | I/O |
| `xc95216pq160` | 46 | I/O | supply (VCCINT) |
| `xc95216hq208` | 13 | not connected | ground |
| `xc95216hq208` | 66, 69 | I/O | ground |
| `xc95216hq208` | 105 | ground | supply (VCCIO) |
| `xc95216hq208` | 134 | ground | I/O |
| `xc95288hq208` | 13 | not connected | ground |
| `xc95288hq208` | 105 | ground | supply (VCCIO) |
| `xc95288hq208` | 134 | ground | I/O |

Each corrected pin has the records of another pin of its role in the same
entry; every other pin record and the node records keep their archival
bytes, and so does the header apart from the internal nodes ("XC9500
internal nodes"). The archival descriptions remain unchanged.

`cupl` rejects a signal on a ground or supply pin and accepts it on an I/O
pin. It now accepts one on pin 134 of `xc95216hq208` and `xc95288hq208`
and rejects one on pin 46 of `xc95216pq160` and pins 66 and 69 of
`xc95216hq208`. On an unconnected pin of an external-fitter entry `cupl`
binds the signal to record zero and leaves it to the fitter to reject.
That now includes the unconnected pins of `xc9572pq100` and pins 3 and 67
of `xc95108pq160`, which `cupl` rejected as ground, and no longer pin 13 of
`xc95216hq208` and `xc95288hq208`, which are ground. Pins 38 and 39 of
`xc95144pq160` were accepted through record zero and now have their own
I/O records. The clock view, and the supply record of a former ground pin,
do not change compiled designs.

`devxc95_pins` checks the role of every pin of the twelve entries, that
the archival records differ from the packages on exactly the corrected
pins and that undoing the corrections gives the archival image. It
compiles a signal as input, output, register and `.io` feedback on every
corrected pin through the generated and the archival records and requires
`cupl` to accept or reject it by the pin's role. `devdefault` undoes the
corrections and requires the archival images byte for byte.

## Node numbers past 255

Pin and node numbers are 16-bit values in the catalog and in the compiler.
The compiler compares them whole when it looks up the record of a pin or
node; it does not reduce them to their low eight bits, which would bind
node 300 to the record of pin 44 and node 256 to that of pin 0. A number
without a record of its own binds to record zero on an external-fitter
entry, as before.

The external-fitter entries number one node per macrocell after the last
package pin. Where a package has more pins and macrocells together than 255,
the node lines continue past 255:

| Entry | Pins | Macrocells | Nodes |
|---|---:|---:|---|
| `xc95108pq160` | 160 | 108 | 161–268 |
| `xc95144pq160` | 160 | 144 | 161–304 |
| `xc95180pq160` | 160 | 180 | 161–340 |
| `xc95180hq208` | 208 | 180 | 209–388 |
| `xc95216pq160` | 160 | 216 | 161–376 |
| `xc95216hq208` | 208 | 216 | 209–424 |
| `xc95288hq208` | 208 | 288 | 209–496 |
| `f1508pqfp160`, `f1508isppqfp160` | 160 | 128 | 161–288 |

The archival images of these nine entries end at node 255. The generated
images repeat the register-feedback record of node 255 on its own line for
each further node, 877 records in all, after every archival record; every
other record keeps its archival bytes, and so does the header apart from
the internal nodes of the XC9500 entries ("XC9500 internal nodes"). The XC9500XL
entries `xc95144xltq144`, `xc95288xltq144` and `xc95288xlpq208` have the
same node lines in their catalog descriptions ("XC9500XL entries").

A node past 255 names its own record, so it compiles like the nodes below
it. The PLA and TT2 files carry the node numbers unchanged: `xc95fit`
places buried nodes by name; the ATF150x fitters report a node number below
300 as a bad pin assignment in their first pass and place the node
themselves in the second, as for nodes 161–255. ATF150x designs that number nodes from 301 or 601 by macrocell are
not affected by the node lines; with the whole comparison those numbers
have no record, and their symbols in the absolute file name none.

`devfitters` checks that each added record repeats the node-255 record on
its own line and that the node lines of all twelve entries end at the
package pins plus the macrocells. `devdefault` removes the added records
again and requires the archival image byte for byte. `cupl_node_numbers`
compiles 120 unnumbered buried nodes on `xc95288xlpq208` and on
`f1508pqfp160` and the numbered nodes 256, 300 and 496 on `xc95288xlpq208`,
fits them with `xc95fit` and `fit1508`, and steps the fuse maps with
`jedsim` against a model of each design.

## XC9500 internal nodes

The header of a device counts its internal nodes. `cupl` takes the pin and
node numbers of a device to run up to the package pins plus the internal
nodes: the EDIF netlist (`-t`) lists the pins and buried nodes up to that
number, and a numbered `PIN` declaration is accepted up to it plus the
device's extra nodes.

The 5 V XC9500 entries of the XC95108 and larger count their macrocells as
internal nodes, as the XC9500XL entries do, so that every macrocell node
lies within that range:

| Entries | Macrocells | Internal nodes |
|---|---:|---:|
| `xc95108pc84`, `xc95108pq100`, `xc95108pq160` | 108 | 108 |
| `xc95144pq100`, `xc95144pq160` | 144 | 144 |
| `xc95180pq160`, `xc95180hq208` | 180 | 180 |
| `xc95216pq160`, `xc95216hq208` | 216 | 216 |
| `xc95288hq208` | 288 | 288 |

Their archival headers count 100 internal nodes. On `xc95288hq208` the
EDIF netlist therefore ended at node 308 and left out nodes 309–496, those
of 188 macrocells; on `xc95108pc84` it ended at node 184 of 85–192. The
`xc9536` and `xc9572` entries keep 100, more than their 36 and 72
macrocells. Only the 16-bit count at header offset 12 changes; the
compiled equations, PLA files and fuse maps of a design do not.

`devxc95_pins` checks the count of every 5 V entry with a known pinout and
`devfitters` that of all ten; both restore the archival count and
`devdefault` then requires the archival image byte for byte.
`cupl_node_numbers` compiles 287 unnumbered buried nodes on
`xc95288hq208` (209–495) and 107 on `xc95108pc84` (85–191) with
`cupl -jxt`, requires every node in the PLA file and the EDIF netlist,
fits them with `xc95fit` and steps the fuse maps with `jedsim`.

## ispMACH 4000 entries

The Lattice ispMACH 4000 parts in TQFP packages have entries named by
device and package in lower case: `lc4064ze-tq100` is the LC4064ZE in the
100-pin TQFP, LC4064ZE-xTN100C, where x is the speed grade. One entry
serves all speed grades, the commercial (C) and industrial (I) parts and
the lead-free versions (TN); the LA automotive parts end in E.

| Device | Entries | Parts |
| --- | --- | --- |
| LC4032V | `lc4032v-tq44`, `lc4032v-tq48` | LC4032V-xT44C, LC4032V-xT48C |
| LC4032B | `lc4032b-tq44`, `lc4032b-tq48` | LC4032B-xT44C, LC4032B-xT48C |
| LC4032C | `lc4032c-tq44`, `lc4032c-tq48` | LC4032C-xT44C, LC4032C-xT48C |
| LC4032ZC | `lc4032zc-tq48` | LC4032ZC-xT48C |
| LC4032ZE | `lc4032ze-tq48` | LC4032ZE-xTN48C |
| LA4032V | `la4032v-tq44`, `la4032v-tq48` | LA4032V-xT44E, LA4032V-xT48E |
| LA4032ZC | `la4032zc-tq48` | LA4032ZC-xT48E |
| LC4064V | `lc4064v-tq44`, `lc4064v-tq48`, `lc4064v-tq100` | LC4064V-xT44C, LC4064V-xT48C, LC4064V-xT100C |
| LC4064B | `lc4064b-tq44`, `lc4064b-tq48`, `lc4064b-tq100` | LC4064B-xT44C, LC4064B-xT48C, LC4064B-xT100C |
| LC4064C | `lc4064c-tq44`, `lc4064c-tq48`, `lc4064c-tq100` | LC4064C-xT44C, LC4064C-xT48C, LC4064C-xT100C |
| LC4064ZC | `lc4064zc-tq48`, `lc4064zc-tq100` | LC4064ZC-xT48C, LC4064ZC-xT100C |
| LC4064ZE | `lc4064ze-tq48`, `lc4064ze-tq100` | LC4064ZE-xTN48C, LC4064ZE-xTN100C |
| LA4064V | `la4064v-tq44`, `la4064v-tq48`, `la4064v-tq100` | LA4064V-xT44E, LA4064V-xT48E, LA4064V-xT100E |
| LA4064ZC | `la4064zc-tq48`, `la4064zc-tq100` | LA4064ZC-xT48E, LA4064ZC-xT100E |
| LC4128V | `lc4128v-tq100`, `lc4128v-tq128`, `lc4128v-tq144` | LC4128V-xT100C, LC4128V-xT128C, LC4128V-xT144C |
| LC4128B | `lc4128b-tq100`, `lc4128b-tq128` | LC4128B-xT100C, LC4128B-xT128C |
| LC4128C | `lc4128c-tq100`, `lc4128c-tq128` | LC4128C-xT100C, LC4128C-xT128C |
| LC4128ZC | `lc4128zc-tq100` | LC4128ZC-xT100C |
| LC4128ZE | `lc4128ze-tq100`, `lc4128ze-tq144` | LC4128ZE-xTN100C, LC4128ZE-xTN144C |
| LA4128V | `la4128v-tq100`, `la4128v-tq128`, `la4128v-tq144` | LA4128V-xT100E, LA4128V-xT128E, LA4128V-xT144E |
| LA4128ZC | `la4128zc-tq100` | LA4128ZC-xT100E |
| LC4256V | `lc4256v-tq100`, `lc4256v-tq144`, `lc4256v-tq176` | LC4256V-xT100C, LC4256V-xT144C, LC4256V-xT176C |
| LC4256B | `lc4256b-tq100`, `lc4256b-tq176` | LC4256B-xT100C, LC4256B-xT176C |
| LC4256C | `lc4256c-tq100`, `lc4256c-tq176` | LC4256C-xT100C, LC4256C-xT176C |
| LC4256ZC | `lc4256zc-tq100`, `lc4256zc-tq176` | LC4256ZC-xT100C, LC4256ZC-xT176C |
| LC4256ZE | `lc4256ze-tq100`, `lc4256ze-tq144` | LC4256ZE-xTN100C, LC4256ZE-xTN144C |
| LC4384V | `lc4384v-tq176` | LC4384V-xT176C |
| LC4384B | `lc4384b-tq176` | LC4384B-xT176C |
| LC4384C | `lc4384c-tq176` | LC4384C-xT176C |
| LC4512V | `lc4512v-tq176` | LC4512V-xT176C |
| LC4512B | `lc4512b-tq176` | LC4512B-xT176C |
| LC4512C | `lc4512c-tq176` | LC4512C-xT176C |

`fitters/lc4032.dev`, `lc4064.dev`, `lc4128.dev`, `lc4256.dev`,
`lc4384.dev` and `lc4512.dev` describe them, one family per macrocell
count. They name the fitting program `machfitr` and the fitter PLA of the
MACH entries (`#AMD` keywords). The extensions reach the fitter as `.d`
REG, `.t` T, `.l` G, `.ck` and `.le` C, `.ce` CE, `.ar` RE, `.ap` PR,
`.oe` OE, `.io` PIN and `.reg` FB. Every I/O pin has the combinational, registered and
buried-register views. The I/O pins that the LC4128 and LC4256 in the
100-pin TQFP and the LC4256 in the 144-pin TQFP bond as inputs only, and
the dedicated input pins of the LC4064 in the 100-pin TQFP, have the input
view; the clock pins have the input and clock views. Ground, supply and
the four JTAG pins have no logic views. Buried nodes are numbered from the
pin after the last package pin, one per macrocell, and the header counts
the macrocells as internal nodes. The fuse count is that of the die: the
LC4064 in the 44- and 48-pin TQFP of the V, B and C series and the LA4064V
has 32 I/O cells and 33,440 fuses, the other LC4064 parts 35,600.
Ball-grid packages have no entries: CUPL pins are numbers.

These entries have no archival images; the catalog descriptions are the
compiled fitter images. `cupl -j` compiles a design, writes the PLA file
and starts `machfitr`, which writes the fuse map (`.jed`) next to it; a
design that does not fit, or that `machfitr` refuses, makes `cupl` report
that the fitter could not fit it. `machfitr` fits every part, from the
LC4032 to the LC4512. Buried nodes (`NODE`, `PINNODE`) take macrocells
that the fitter chooses. A register or latch on a pin declared active low
shows the complement of its signal at the pin: a reset sets the signal
low and the pin high, and the pin is high at power-up. Every other
register and latch powers up low, also one with only a preset. csim
simulates the equations of a design the same way: the vectors give
signal values, a register on a pin declared active low powers up and
resets with its signal low and presets with it high, and a preload sets
the values given. The four
global output enables go to the enables that the most outputs share: an
enable that is one input takes a GOE pin where it can, any other enable
a line of the OE bus. An output with an output enable can be read at
its pin and at its macrocell, which are separate sources of the switch
matrix: `x.io` reads the pin, which follows what drives it from outside
while the output is disabled, and the bare name `x` reads the pin too,
unless the design also reads `x.io`, in which case cupl writes `x.reg`
for it and it reads the macrocell. A pin declared active low reads as
the complement of its level either way. The
[JEDEC tools](jed-tools.md#ispmach-4000-fuse-maps) read, step and compare
the fuse maps.

The ZE parts have an oscillator and a timer that divides it by 128, 1024
or 1048576. A design uses them through four buried nodes with reserved
names: `OSCOUT` and `TIMEROUT`, the outputs, which have no equations and
are read like other signals (as a clock, for example), and `DYNOSCDIS`
and `TIMERRES`, the inputs, which have equations: while `DYNOSCDIS` is
high the oscillator stops and the timer is reset, while `TIMERRES` is
high the timer is reset. A property sets the divider; without it the
timer divides by 128:

```
PROPERTY LATTICE { TIMER_DIV = 1024 };
PINNODE = TIMEROUT;
PINNODE = TIMERRES;
led.d = !led;
led.ck = TIMEROUT;
TIMERRES = !run;
```

The fitter puts `DYNOSCDIS` and `TIMERRES` in the macrocells whose
feedback the oscillator and the timer outputs replace, and refuses the
names on parts without an oscillator.

`devlc4k_pins` holds every entry to the package tables of `src/lc4k`:
the pins, the views of every pin, the nodes, the fuse count and the
fitter. `machfitr_lc4k` fits designs through `cupl -j`: six of them
`jedcompare --sequential` proves equal to fuse maps written by hand as
configurations, among them buried nodes, registers and a latch on
active-low pins, a register and a latch with only a preset, and outputs
that share enables, which must use the global output enables. A counter
with reset, preset, clock enable, a tristate output and a bidirectional
pin is stepped with `jedsim` on eight parts from the LC4032 to the
LC4512, including two ZE parts, with the pins the design gives and with
pins the fitter places; written with D flip-flops instead, it is proved
equivalent from power-up on the LC4064ZE and the LC4512V.

### ispMACH 4000 path delays and timing simulation

Every fit writes a fit report beside the design, `design.fit`: the
macrocells, terms and GLB inputs used, the pin and macrocell of every
signal, the global output enables and, at the end, the path delays of
the fit at its speed grade (*Path Delays*): for each output tPD, tCO,
tR, tOE and tOD with the input of the worst path, for each register its
clock and the setup and hold times of its data and clock enable, for
each clock pin the longest register to register path and fMAX, and the
worst tPD, tCO, tSU and fMAX of the design.

Timing options are set in the design with a PROPERTY statement of class
`lattice`. `machfitr` takes them on its command line: cupl reads them
from the PLA, where fusemap copies them, and starts `machfitr` with
`-str name value` for each:

```
property lattice { tPD = 5; timing_netlist = on };
```

| Option | Values (default first) | Effect |
|---|---|---|
| `timing_report` | `on`, `off`, `all` | The path delays in the `.fit` report; `all` adds every path. |
| `tPD` | the fastest grade of the device | Speed grade of the delays: `tPD = 5` for `-5`, `tPD = 7.5` for `-75`. |
| `timing_netlist` | `off`, `on` | The same as `Verilog_sim = sdf`. |
| `Verilog_sim` | `off`, `verilog`, `sdf` | Write a Verilog netlist of the fitted device, with `sdf` also an SDF file of its delays. |
| `tpd_target`, `tco_target`, `tsu_target` | none | A timing target in ns for all tPD, tCO or tSU paths. |
| `fmax_target` | none | A timing target in MHz for the fMAX of all clocks. |
| `timing_driven` | `on`, `off`, `speed` | `on`: also fit for speed, kept when it is faster and takes no more macrocells, product terms or GLB inputs; `speed`: the fit for speed may also spread the logic over more GLBs, with more GLB inputs; `off`: fit for density only. A missed timing target spreads the logic as with `speed`. |

The timing targets steer the timing-driven fit: of its fits for speed it
keeps the one that misses its targets by least, and the report lists each
target with its limit, the longest path it bounds and the slack. A target
missed is a warning; the fit is written all the same. Targets for single
signals go into the `[Timing Constraints]` section of a `.lci` file given
to `machfitr` (`tPD_0 = 7.5, a, y;`, `fMAX_0 = 100, clk, clk;`).

Other names of class `lattice`, such as `TIMER_DIV`, are not passed as
options; a value `machfitr` does not take stops the fit with its message. With
`timing_netlist = on` (or `Verilog_sim = sdf`) the fit also writes
`design.vo`, a structural Verilog netlist of the device as programmed,
and `design.sdo`, the delay of every instance in SDF 3.0, so that the
delays along a path add up to the path delays of the report. The cells
of the netlist are in `share/fusecraft/verilog/lc4k_cells.v`, installed
beside `atf150x_cells.v` and `xc95xl_cells.v`; they have no delays of
their own, so without the SDF file the netlist simulates the logic
only. The netlist compiled with `FUSECRAFT_SDF_ANNOTATE` annotates itself
from `design.sdo`; with `FUSECRAFT_TIMING_CHECKS` the registers and
latches also check their setup and hold times and print each violation:

```sh
iverilog -g2012 -gspecify -DFUSECRAFT_SDF_ANNOTATE -DFUSECRAFT_TIMING_CHECKS \
  -o sim design_tb.v design.vo /usr/local/share/fusecraft/verilog/lc4k_cells.v
vvp sim
```

`machfitr_lc4k` checks the reads of the pin and the macrocell with
`jedsim` on the `lc4032v-tq48` and the `lc4256v-tq100`: a combinational
and a registered output with an output enable, read at the pin and by
its bare name, while enabled, disabled and driven from outside, on pins
declared active high and active low, and pins read only with `.io`. A
fit at a given speed grade gives the path delays of its report, and the
netlist with its SDF file, compiled with Icarus Verilog where installed,
shows those delays in a timed simulation.

## MAX 7000S entries

The EPM7032S, EPM7064S, EPM7128S and EPM7160S have entries named by
device and package in lower case, as the MAX 7000 reader of `jedsim`
names them:

| Device | Entries | Parts |
| --- | --- | --- |
| EPM7032S | `epm7032splcc44`, `epm7032stqfp44` | EPM7032SLC44, EPM7032STC44 |
| EPM7064S | `epm7064splcc44`, `epm7064splcc84`, `epm7064stqfp44`, `epm7064stqfp100` | EPM7064SLC44, EPM7064SLC84, EPM7064STC44, EPM7064STC100 |
| EPM7128S | `epm7128splcc84`, `epm7128spqfp100`, `epm7128spqfp160`, `epm7128stqfp100` | EPM7128SLC84, EPM7128SQC100, EPM7128SQC160, EPM7128STC100 |
| EPM7160S | `epm7160splcc84`, `epm7160spqfp160`, `epm7160stqfp100` | EPM7160SLC84, EPM7160SQC160, EPM7160STC100 |

One entry serves all speed grades. `fitters/epm7032s.dev`,
`epm7064s.dev`, `epm7128s.dev` and `epm7160s.dev` describe them, one
family per macrocell count, with the fitting program `max7fit`, which reads the
PLA file, registers that power up low and the extension aliases of the
other PLA fitters.
Every I/O pin has the combinational, registered, buried-register and
`.io` views, the pins of the JTAG port too: they carry signals when the
design turns the port off. The two dedicated inputs that can be global
clocks (GCLK1, and OE2/GCLK2) have the input and clock views, the global
clear and OE1 inputs the input view. Ground and supply pins have no
logic views. Buried nodes are numbered from the pin after the last
package pin, one per macrocell, and the header counts the macrocells as
internal nodes.

The I/O and dedicated input pins of the EPM7160S entries are those of
the reader's pad tables: 60, 80 and 100 I/O pins and four dedicated
inputs, as MAX+PLUS II counts them for these packages. Their supply,
ground and no-connect pins were taken from MAX+PLUS II 10.2 fits that
drive an output from every I/O pin and use the four dedicated inputs as
the global clocks, clear and output enable, with JTAG on and off; both
fits of a package give the same pins. The PLCC 84 has the supply and
ground pins of the EPM7128S PLCC 84 and leaves pins 6, 39, 46 and 79
unconnected; the TQFP 100 has the pins of the EPM7128S TQFP 100; the
PQFP 160 has 40 unconnected pins. The PQFP 160 bonds a pad to every cell
that has one, 100 of the 160.

These entries have no archival images; the catalog descriptions are the
compiled fitter images. `cupl -j` compiles a design, writes the PLA file
and starts `max7fit`, which writes the programming file (`.pof`) and the
fit report next to it, with the path delays of the data sheet's timing
model (see the help page of the fitters). The bare name
of a combinational output with an output enable reads its pin, as on the
ATF150x; `x.io` reads the pin of any output.

## MAX 7000AE and B entries

The AE and B parts of 32, 64 and 128 macrocells have entries in the
packages they share with an S part, and in the FineLine BGA (FBGA),
Ultra FineLine BGA (UBGA), 48-pin TQFP and 144-pin TQFP packages, named
as the MAX 7000 reader names them:

| Device | Entries | Parts |
| --- | --- | --- |
| EPM7032AE | `epm7032aeplcc44`, `epm7032aetqfp44` | EPM7032AELC44, EPM7032AETC44 |
| EPM7032B | `epm7032btqfp44` | EPM7032BTC44 |
| EPM7064AE | `epm7064aeplcc44`, `epm7064aetqfp44`, `epm7064aetqfp100`, `epm7064aefbga100`, `epm7064aeubga49` | EPM7064AELC44, EPM7064AETC44, EPM7064AETC100, EPM7064AEFC100, EPM7064AEUC49 |
| EPM7064B | `epm7064btqfp44`, `epm7064btqfp48`, `epm7064btqfp100`, `epm7064bfbga100`, `epm7064bubga49` | EPM7064BTC44, EPM7064BTC48, EPM7064BTC100, EPM7064BFC100, EPM7064BUC49 |
| EPM7128AE | `epm7128aetqfp100`, `epm7128aetqfp144`, `epm7128aefbga100`, `epm7128aeubga169` | EPM7128AETC100, EPM7128AETC144, EPM7128AEFC100, EPM7128AEUC169 |
| EPM7128B | `epm7128btqfp100`, `epm7128btqfp144`, `epm7128bfbga100`, `epm7128bubga49`, `epm7128bubga169` | EPM7128BTC100, EPM7128BTC144, EPM7128BFC100, EPM7128BUC49, EPM7128BUC169 |

`fitters/epm7032ae.dev`, `epm7032b.dev`, `epm7064ae.dev`, `epm7064b.dev`,
`epm7128ae.dev` and `epm7128b.dev` describe them, one family per die. The
entries in the S packages have the pins of the S entry of the same
package. The MAX 7000A data sheet (version 4.5, September 2003) and the
MAX 7000B data sheet (version 3.5, September 2005) give these parts as
pin-compatible with the MAX 7000S, and their 44-pin diagrams show the
same supply, ground, dedicated input and JTAG pins. The I/O and dedicated
input pins of every entry are those of the reader's pad table for the
package. Registers start low, as the design reads them: max7fit makes an
AE or B register that holds the complement of its signal power up high,
so these entries, unlike the S entries, need no power-up warning.

The other packages have no S twin, and the data sheets give only their
I/O pin counts (Tables 3 and 4 of the MAX 7000A data sheet, Table 3 of
the MAX 7000B data sheet) and, of their diagrams, only the 48-pin TQFP
one with pin names. Their supply, ground, no-connect, JTAG and dedicated
input pins were taken from MAX+PLUS II 10.2 fits that drive an output
from every I/O pin and use the four dedicated inputs as the global
clocks, clear and output enable, with JTAG on and off; reading those
fits back gives the reader's pad tables of the new packages, and the
FBGA 100 and TQFP 144 tables it already had. The packages of one die
size have the same pins on AE and B, and the 48- and 49-pin packages
the same on the EPM7064 and EPM7128. On the 48-pin TQFP these fits
agree with the I/O count of the data sheet's table (36 I/O and four
dedicated input pins on the EPM7064B) and with every pin of its diagram
but five: the diagram, drawn for the EPM7032B and EPM7064B, shows pins
1, 13, 24 and 37 as not connected and pin 46 as ground, which leaves
fewer I/O pins than the table gives either part; the entry makes them
I/O pins as the fits do.

Pin numbers of the BGA entries count the balls in row order from A1: in
`epm7064aefbga100` pin 1 is A1, 10 is A10, 11 is B1 and 100 is K10 (the
rows skip I); `epm7128bubga169` has 13 balls a row, `epm7064bubga49` 7.

Three packages have no entry. The FBGA 256 of the EPM7128AE and B has
256 pins, one more than a device description can hold; the reader reads
it, and `max7fit -p EPM7128BFC256` fits a PLA compiled for another
entry. MAX+PLUS II also offers an EPM7128BTC48, which the B data sheet
does not list; its fits contradict themselves (the report gives two pins
to the cells next to those whose pads the programming file drives), so
neither the reader nor cupl has it. The EPM7256 parts have no entries;
the reader reads the EPM7256B UBGA 169 as well. Nor do the EPM7512AE and
B; the reader reads all their packages, the BGA 256 with pin numbers up
to 400 (its balls sit on a 20 by 20 grid), past the 255 pins a device
description can hold. `max7fit -p EPM7512AETC144-7` (and the other
packages the reader reads) fits a PLA compiled for another entry.

## ATF1504 44-pin aliases

`f1504a`, `f1504aj`, `f1504at` and `f1504atj` are further names for the
44-pin ATF1504 packages: PLCC44 and TQFP44, each with JTAG off and on
(`-str JTAG OFF/ON`). `fitters/f1504.dev` describes them through
`FITTER_F1504_LEGACY`, which differs from `FITTER_F1504` only in the older
inactive-address marker `unused17`. Their images match the archival entries
byte for byte. The JTAG-on and TQFP44 views equal the entries
`f1504ispplcc44`, `f1504tqfp44` and `f1504isptqfp44` apart from that marker.

`f1504a` equals `f1504ispplcc44` with the four JTAG pins as ordinary I/O. It
has that entry's 64 buried register nodes 45–108 and pin-4 clock views, and
so does the generated `f1504plcc44` image described below. A design fits to
identical fuses through both names.

## ATF1504 PLCC44 nodes and pin-4 views

`f1504plcc44` is the PLCC44 package with the four JTAG pins as ordinary
I/O. Its archival image counts 64 internal nodes and 109 input lines in its
header, but its 177 pin records end at pin 44. It has no register-feedback
record for any buried node 45–108, and pin 4 lacks two further `.iod`
views, one in the clock role and one unspecified. `f1504ispplcc44` and
`f1504a` carry all 66 records; the two TQFP44 entries carry the 64 node
records, and their pin 4 is ground.

The generated image adds exactly these 66 records. The two pin-4 views
follow the pin's `.iol` view and the node records follow pin 44, each
repeating the register-feedback record of an I/O pin on its own line. The
header, the 177 archival pin records and their order, the node record,
extensions, aliases and fitter arguments keep their archival bytes. The
image then equals `f1504a` apart from the inactive-address marker and the
`-i ` argument text. The archival description remains unchanged.

The added records complete the description; they do not change what a
design compiles to. For an external-fitter entry the compiler binds a pin
or node without a record to record zero, so the archival image already
accepts `PINNODE 45` to `108` and unnumbered `NODE` declarations. It also
selects the first `.iod` view of a pin, so neither added pin-4 view is ever
chosen. PLA and TT2 files, fit reports, JEDEC files and simulation listings
are identical with either image, for designs with and without buried nodes.
Only the absolute file differs. Its symbols name pin records by position: a
buried node now names its own record instead of none, and symbols on pins 5
to 44 name records two positions later. A node number is not a placement
either way: the fitter reports it as a bad pin assignment in its first pass
and places the node itself in the second.

`devfitters` asserts the archival header and pin records, requires every
other record to match, constructs the 66 additions from the archival pin-4
records and compares the result with `f1504a`. It compiles designs with
numbered and unnumbered buried nodes, pin 4 as a clock and the pin's `.iod`
view as data and as a clock through the archival image, the generated image
and `f1504a` and requires identical PLA and TT2 files. `devdefault` removes
the 66 records again and requires the archival image byte for byte.

## ATF1502 PLCC44 nodes and pin-4 views

`f1502plcc44` has the same gap. Its 177 archival pin records are those of
the archival `f1504plcc44` byte for byte: they end at pin 44, with no
register-feedback record for a buried node and without the two further
`.iod` views of pin 4. Its header counts 109 input lines and 32 internal
nodes.

The ATF1502 has 32 macrocells, so the generated image adds the two pin-4
views and one node line for each of them, 45–76: 34 records, in the places
the ATF1504 has them. Its pin records equal those of the generated
`f1504plcc44` up to node 76. Every other record keeps its archival bytes.
The archival description remains unchanged.

The other ATF1502 entries keep their archival records, which carry 64 node
lines, 45–108, those of the ATF1504; `f1502tqfp44` also counts 64
internal nodes in its header. Outside its JTAG pins `f1502ispplcc44` equals
the generated `f1502plcc44` up to node 76.

As for `f1504plcc44`, a design compiles to the same PLA, TT2, fit report,
JEDEC file and simulation listing with either image, and only the absolute
file differs. The node lines are compiler slots, not placements: the fitter
places a numbered node itself, and nodes on lines 45, 60 and 108 land on
macrocells 2, 5 and 32. For a fitter entry the compiler binds a node
without a record to record zero, so a line above 76 still compiles, as it
did with the archival image.

`devfitters` audits the additions as for `f1504plcc44`, requires the pin
records of the generated `f1502plcc44` to equal those of the generated
`f1504plcc44` up to node 76 and compares them with `f1502ispplcc44`
outside its JTAG pins and up to node 76. It compiles the same five designs
through the archival image, the generated image and `f1502ispplcc44`.
`devdefault` removes the 34 records again and requires the archival image
byte for byte.

## MACH211

`fitters/mach210.dev` derives `FITTER_MACH211` from `FITTER_MACH210`. The
two images differ only in compiler revision 2 instead of 4 and output
polarity mode 1: as in the MACH3/4 contracts, the simulator inverts the
register input of a cell with an inverted output, whereas MACH210 uses mode
0. Pins, nodes, extensions and the `machfitr` exchange are MACH210's. The
image matches the archival entry byte for byte. `machfitr` fits the PLA that
`cupl` writes for it.

## CY7C335

`families/native_pal_p7.dev` describes `p7c335` beside `p7c330`. The entry
has the array and configuration layout of `p7c330`: 28 pins, a 258 × 66
product array and 54 configuration fuses, 17082 fuses in all. A design that
both names accept compiles to the same fuse file. The generated image
matches the archival image apart from one added record, the `.iockmux`
view of pin 16.

The images of the two names differ in these records only. `p7c335` carries
compiler revision 1 instead of 5 and a table of 32 fitter extension aliases.
The clock select of an I/O macrocell's input register is named `.iockmux`
instead of `.iock`. As a select extension it programs the macrocell's
clock fuse, like `.ckmux`: naming pin 3 programs the fuse, and pin 2 is the
default. The cell of pin 27 has no combinational views, which changes
the diagnostic for a combinational equation on that pin; both names refuse
it. The signal and cell tables each begin with an empty view.

The archival image has no `.iockmux` view on pin 16, alone among the
twelve I/O macrocells. Through it the compiler refuses `.iockmux` on pin 16
as an invalid usage, as WinCUPL does, while `.ckmux` reaches the cell's
fuse 17065. The generated image adds the missing record before the cell's
`.ckmux` view. It equals that view apart from the function, and it equals
the `.iock` record of the same cell in `p7c330` apart from the function,
as the other eleven `.iockmux` records do. `.iockmux` on pin 16 is then
accepted and gives the fuse file that `.ckmux` gives there under either
name. This is a deliberate difference from the archival image. The archival
description is retained unchanged and keeps this and the other omissions.

The CY7C335 data sheet lists more configuration than this layout holds: a
twelfth registered input, register bypasses, and state and input clock
selects beyond the 54 configuration fuses. A fuse file for `p7c335` is
therefore not checked against a device.

`csim` treats the name like `p7c330`: a state register is clocked from
pin 1, and `.ckmux` on an I/O macrocell selects the clock of its input
register. This is a deliberate difference from WinCUPL. There the name is
not recognised, the simulator takes the clock of the state register from
the `.ckmux` term, and the register keeps its power-up state through every
clock pulse. Listings and JEDEC test vectors differ only for designs with
`.ckmux` on an I/O macrocell; fuses are the same.

`devp7c335` states the image as `p7c330` with exactly these record
differences, and as the archival image with exactly the one added record.
It freezes 19 fuse maps, five refusals with their diagnostics and twelve
simulations, and requires the same map and simulation from `p7c330`
wherever that name accepts the design. For the two designs with `.iockmux`
on pin 16 it requires the map of the same design with `.ckmux` there.
`devdefault` removes the added record again and requires the archival
image byte for byte.

## PEEL20CG10 PLCC package

`families/peel.dev` derives `PEEL20CG10_PLCC` from `PEEL20CG10` for
`p20cg10lcc`: the same 92 × 44 array, ten macrocells and 4088 fuses in the
28-pin PLCC. Pins 1, 8, 15 and 22 are not connected and the 24 signals
follow in DIP order, so DIP pins 1–6, 7–12, 13–18 and 19–24 are PLCC pins
2–7, 9–14, 16–21 and 23–28. Ground is pin 14 and supply pin 28. Figure 1
of the data sheet, page 5-14 of the ICT
[1990 CMOS Programmable Products Data Book](https://bitsavers.org/components/ict/1990_ICT_CMOS_Programmable_Products.pdf),
shows this package: I/CLK on pin 2, inputs on 3–7, 9–13 and 16, I/O on
17–21 and 23–27. It labels each pin by function; within a group the
signals are taken in DIP order, as in `p22cv10lcc`.

The archival entry is the DIP entry with the PLCC drawing style. It differs
from the archival `p20cg10` in that byte only and keeps 24 pins, ground 12,
supply 24 and pin records 1 to 24. A design written with PLCC pin numbers
cannot use it: pins 25 to 28 are refused as an invalid usage and lower
numbers are taken as DIP pins. WinCUPL does the same with that entry.

The generated image is `p20cg10` in the PLCC numbering, a deliberate
difference from the archival image. It differs from the generated `p20cg10`
image in these records only:

- the header has 28 pins, ground 14, supply 28, drawing style 4 and 29
  input-line slots;
- every pin, node and connection record names the PLCC pin of its signal;
- four not-connected pin records for pins 1, 8, 15 and 22 follow the others;
- the fuse plot labels each macrocell with its PLCC pin.

Lines, columns, product rows and configuration fuses are those of `p20cg10`.
A design gives the same fuses under both names once its pin numbers are
translated; the JEDEC file states `QP28`, and its test vectors carry `N` on
the unconnected pins. An unconnected pin takes no signal: an equation that
uses one as an input or an output is refused. Catalog compatibility
metadata is attached by signal, the archival DIP number of a node matched to
its PLCC pin. Against the archival image the generated one also has the
changes common to the PEEL entries: revision, inactive PROM width, the empty
fitter argument and the complete fuse plot. The archival description
remains unchanged.

Without a device name, `csim` and `jedcompare` take a 4088-fuse map with
`QP28` as `p20cg10lcc` and any other as `p20cg10`. They refuse the archival
image under this name, since its records are not those of the PLCC model.

`devp20cg10lcc` states the image as `p20cg10` with exactly these record
differences, and the archival image as the archival `p20cg10` apart from the
drawing style. It compiles eight designs and 32 single-signal placements,
every signal pin as an input and every macrocell as an output, three ways:
with PLCC numbers, with DIP numbers for `p20cg10`, and with DIP numbers
through the archival image. All three fuse maps must be equal, and each
placement must sit at its array coordinates. It freezes the refusal of every
unconnected pin as an input and as an output and of pins 25 to 28 by the
archival image, and requires six simulations, which together use every
signal pin, to agree in their listings and, pin for pin, in their JEDEC test
vectors. `devpeel` audits the generated records against the archival ones,
`csim_peel` simulates raw maps with `QP28`, and `devdecoders_feedback` holds
the refusal of the archival image.

## PLS161 and PLS173 shared arrays

`pla24.dev` describes PLS161's 48 shared products, twelve dedicated inputs,
eight programmable sums, output-polarity bits and active-low chip enable.
PLS173 has 32 shared products, twelve dedicated inputs, ten physical-pad
feedback paths, ten independent output-enable products and ten programmable
sums. The PLCC28 description reuses the DIP24 architecture through an
explicit pin map, including all four unconnected pins.

Each logic row interleaves its AND literals and OR links. Connected links
encode zero; polarity zero selects the active-high output. The PLS161
stride is 32 fuses and its polarity bits start at 1536. PLS173 uses a
54-fuse stride, 440 enable fuses starting at 1728 and polarity bits starting
at 2168. The Signetics 1989 Programmable Logic Devices data book, pages
4-46/4-47 and 4-64/4-65, specifies the logic and package wiring. The complete
address pattern agrees with the manufacturer's documented standard-table
conversion in both directions.

The lowering generates table IDs, connections and full H/L and fuse plots.
Raw-record audits retain every compatibility and hardware byte except
revision 14 to 1 for PLS161, generated initial capacities of 48/42 terms,
unused PROM width, empty fitter records and the regenerated plot program.
The archival files remain intact. The regressions freeze each old plot
program and check every generated plotted bit and physical address.

`devpla24` checks compiled maps against independently calculated literals,
polarity and enables, all three libraries, ABS and JEDEC simulation, shared
product capacity and overflow. `csim_pla24` exercises every input literal
in every shared row, OR links, empty sums, physical feedback, global and
per-output enables, physical fault addresses and equivalence counterexamples.
These are software checks, not physical-device validation.

## PAL20RA10 and GAL20RA10 hardware

`ra10.dev` supplies all six RA10 interfaces with one asynchronous-cell
family and package maps. Each eight-row cell assigns OE, clock, reset,
preset and four data terms. The polarity XOR precedes D; output is Q-bar,
while array feedback reads the physical pad, including external drive when
the output is disabled. Simultaneous AR/AP selects the data bypass and
leaves raw Q unknown. Active-low preload captures the inverse pad value
while the global output-disable pin is high. GAL parts retain their 64-bit
signature at fuse 3210.

The generated records retain every node function, physical fuse address,
control connection and extension. They incorporate the existing PAL startup
and SLCC ground corrections. New descriptions use revision 1, 80 initial
term slots and 51 array slots derived from the five resources per cell
plus the sentinel. The GAL and SLCC archival entries had one spare array
slot. SLCC now derives 29 input-line slots from its 28 package pins,
rather than the archival value 24. Its ten input records use the same
ordinary-input class as the other five interfaces, instead of their old
clock-input class; per-cell clock products are unchanged.

The complete archival descriptions remain unchanged. Default assembly
attaches compatibility attributes and node metadata by exact identity.
New plots include all 80 product rows, ten polarity bits, signature bits
where present, and actual package labels. The comparison regression checks
all other record bytes and freezes the original plot programs by hash.

`devra10` compares 360 independently encoded native designs across the
default, standalone and archival libraries, both simulation paths, every
plotted fuse and all 60 output-capacity boundaries. Existing RA10 suites
exercise physical feedback, preload, startup, asynchronous controls,
bypass and sequential equivalence using independent maps. These checks
establish software behavior; they do not constitute physical-device tests.

## GAL16VP8 and GAL20VP8 hardware families

The twelve VP8 interfaces share the V8 array, register and mode model, with
explicit power pins, feedback routes, AC2 buffer selectors and a PLCC28 map.
The lowering generates resource IDs, control links and complete fuse plots.
All 144 per-output compile checks produce the same fuses as their catalog
counterparts and pass ABS and JEDEC simulation. Independent hand-built maps
exercise all rows, input literals, buffer choices and feedback paths.

Deliberate image differences are checked record by record in `devvp8`:

- The GAL16VP8 automatic entry locates its signature after the eight XOR
  bits and links its four resources per cell using generated VP8 IDs.
- The registered GAL16VP8 enable link uses pin 10, matching the existing
  native-reader correction. GAL20VP8 registered connection groups are
  numbered from zero without changing group membership.
- GAL20VP8 automatic entries contain the complete registered resource model
  instead of zero-address selection placeholders. Mode selection is retained.
- PLCC28 endpoints retain the reviewed package rotation. Archival metadata
  is matched using that same rotation; no legacy-width byte is inferred.
- Generated plots cover all 64 rows and label every cell using its package
  pin, including the gap occupied by ground. Reviewed original plot programs
  are frozen in the regression; every emitted row and control is checked by
  running the native plot interpreter.

Unused-cell AC1 defaults are retained. In simple mode, a center cell with
AC1=1 has its output off and no array column; the JEDEC decoder treats it
as an undriven pin when every product row of the cell is disabled or
contradictory (as for an unused output). AC1=1 with live rows remains
unverified and is rejected. The family conversion
does not establish additional silicon encodings or change the archival files.

## PAL10H20P8 shared product banks

The DIP24 and PLCC28 interfaces come from one hardware family. Four banks
share eight products between two always-driven outputs apiece. The model
spells out the 32-by-40 logic array, 32-by-2 exclusive steering array,
individual polarity selectors, physical feedback and all ECL supply pins.
Resource IDs, counts and steering offsets are generated from those banks.

The compiler revision becomes 1 and initial product workspace becomes 32,
matching the total physical rows. Workspace growth remains dynamic and
per-bank capacity remains eight; neither change discards hardware resources.
The generated fuse plot uses the actual package pins and prints all 32
logic rows, 64 routing bits and eight polarity bits. Apart from those
reviewed header fields, generated plots, inactive PROM operands and existing
compatibility rules, every hardware record matches its archival counterpart.
`devpal_ecl` checks those changes explicitly, retains the reviewed original
plot hashes, executes every generated plot field and compares compiled maps
and both simulation paths. Eight-product and overflow cases check exclusive
allocation across each pair. The independent ECL map regression checks
routing, output polarity and physical feedback. Archival files are unchanged.

## PAL1016C4 complementary ECL sums

`pal_ecl_complementary.dev` models four eight-product sums, each driving
one true and one complementary output in the PLCC28 package. The sixteen
inputs, 32-by-32 array beginning at fuse 512, paired outputs and ECL supply
pins follow the numbered diagram in the National 1990 Programmable Logic
Databook, pages 2-257 and 2-261. Each pair has one product owner. There are
no output polarity selectors, output enables, registers or feedback paths.
Unused positions in the 2056-bit compatible map are explicit and default
to zero; they do not create additional hardware resources.

All pin and node records retain their archival values, including the
compatibility metadata. The initial product workspace changes from 40 to
the 32 physical rows; the existing dynamically growing workspace and the
eight-product limit per sum are unchanged. Inactive PROM data width becomes
zero, an empty fitter argument is omitted, and the generated plot covers
every map bit while labeling both outputs of each shared sum.
`devecl16c4` checks every other byte, metadata donor identity, full emitted
maps, native reader idempotence, plots and capacity boundaries. Independent
numbered raw maps exercise every product row and input phase against both
complementary outputs and check combinational equivalence. The archival
files remain unchanged. The older PAL1012C4 interface uses the separate
`native_pal_p1012.dev` graph description.

## PAL1016PE8 expanded ECL sums

`pal_ecl_expanded.dev` describes the PLCC28 PAL1016PE8: sixteen dedicated
inputs and eight independent eight-product sums, each with programmable
output polarity. The numbered diagram in the National 1990 Programmable
Logic Databook, pages 2-242 and 2-246, supplies the 64-by-32 array, output
order and selectors 2048 through 2055. A zero selector gives the true sum;
one gives its complement. All outputs are always driven. This expanded
package has no output feedback, output enables or registers.

The ECL sum backend generates product resources, polarity records, supply
pins and complete fuse plots. Every archival pin and node byte is retained.
The initial workspace changes from 40 to the 64 physical product rows;
dynamic growth and each output's eight-product limit are unchanged.
Inactive PROM data width becomes zero, an empty fitter argument is omitted,
and each generated plot label identifies the physical PLCC28 output.
`devecl16pe8` audits every other byte, compatibility metadata, all compiled
fuse positions, plot output and capacity limits. Independent raw maps test
every product row, input phase and polarity, with combinational equivalence
and negative controls. Archival source files remain unchanged.

## PAL1016RD8 split-clock registers

`pal_ecl_register.dev` supplies the DIP24 PAL1016RD8. Eight sums occupy
the 64-by-32 array; selectors 2048 through 2055 choose polarity before D.
The left and right register banks use rising edges on pins 9 and 16.
Pin 1 asynchronously clears Q, and pin 13 forces physical outputs low
without changing Q or the array feedback. Startup remains unknown.
The geometry and controls follow the PAL1016RD8 diagram on pages 2-262
and 2-266 of the [National 1990 Programmable Logic Databook](https://bitsavers.computerhistory.org/components/national/_dataBooks/1990_National_Programmable_Logic_Devices_Data_Book_and_Design_Guide.pdf).
The related package and latch profiles are described below.

The compiler revision becomes 1 and initial product workspace becomes 64
instead of 70. Workspace still grows dynamically; each sum retains eight
products. Inactive PROM width becomes zero, the empty argument record is
omitted and generated plots show all 2056 fuses with physical output labels.
Every pin, node, extension and control-link byte otherwise matches the
archival image, including attached compatibility metadata. The archival
source remains unchanged.

`devecl16rd8` audits those exact differences, reordered metadata donors,
native-reader idempotence, capacity and complete compiled maps against
independent coordinates. Both ABS and JEDEC paths check split clocks,
reset, output gating and register feedback while outputs are disabled.
`csim_ecl16rd8` exercises every row, dedicated input and polarity plus all
distinct register-feedback pairs. Sequential comparison includes reset
among the inputs and proves row permutations from explicit register seeds,
including all 256 symbolic starting assignments. Unspecified startup alone
remains inconclusive; no physical initialization state is assumed.

## ECL mixed-output and latch packages

The shared `pal_ecl_register.dev` family also supplies DIP24 PAL1016RD4
and PAL1016LD8, and LCC28 PAL1016RD4/RD8/LD4/LD8. The catalog's DIP24
`plsi1016ld4` interface has the LD4 fuse layout, controls and storage
selection, and is described as the DIP24 LD4 view of the same family. Their 64-by-32 arrays,
selector positions and logical column assignments reuse the RD8 geometry.
RD4 and LD4 store only the four central outputs; the other four sums drive
combinational pads with physical-pad feedback. LD8 and LD4 latches follow D
while their bank's enable is low and retain Q while it is high. RD outputs
capture on rising clock edges. Reset clears physical Q; the output mask
forces stored outputs low without changing Q or its feedback. Neither
control changes the combinational pads. Startup is unknown.

The package map converts the 24 reference pins to 28 physical pins and
explicitly marks pins 1, 8, 15 and 22 unconnected. The LCC reset is pin 2,
bank controls are pins 11 and 19, and the output mask is pin 16. Geometry,
controls and pin maps follow pages 465, 469-470 and the numbered diagrams
on pages 473, 475, 477 and 479 of the [National 1986 Programmable Logic
Design Guide](https://bitsavers.trailing-edge.com/components/national/_dataBooks/1986_National_Programmable_Logic_Design_Guide.pdf).
LM4 uses the separate multiple-gate model; ET6 uses its own native graph.

Generated records include the separately reviewed reset, selector and
pre-storage polarity corrections described below. Additional differences
are revision 1 for DIP profiles, zero inactive PROM width, 64 initial
product slots instead of 70, omission of an empty argument record, and
complete plots with physical package labels. LD4 LCC uses the same gate-pin
kind and clock-link role as LD8; both bind the dedicated transparent-low
latch enables. Its two original kind-20 pins become kind 5 and the two
role-29 links become role 15. `plsi1016ld4`, formerly a native graph, has
the same gate-pin and link changes on DIP pins 9 and 16; its catalog entry
already had the corrected selector operands. Its revision changes from 3 to
1 like the other DIP profiles, which is the only change in its compiled
JEDEC files (the library revision in the header and the checksum).
All other bytes match their archival records,
including compatibility metadata attached by resource identity. Archives
remain unchanged, and the existing RD8 and RM4 generated images are
byte-identical to their prior versions.

`devecl_packages` audits every deliberate record change, shuffled metadata
donors, native-reader idempotence, package maps, malformed models, all-output
capacity boundaries, complete fuse plots and independently predicted
compiled maps across default, standalone and archival libraries. The ABS
and JEDEC paths exercise both storage kinds and combinational feedback.
`csim_ecl_packages` checks every row, dedicated input, literal phase and
selector with independent raw maps. It also checks feedback across banks,
reset and masking, exact package admission, negative vectors and sequential
comparison from explicit symbolic states in both banks. Latches are listed
as `L<pin>` state elements; registers use `R<pin>`. These are software
checks, not physical-device measurements.

## PAL1016RM4 combined-clock registers

`pal_ecl_multiple_clock.dev` supplies the DIP24 PAL1016RM4 using the shared
ECL register backend. Four eight-product sums occupy the 32-by-32 array
at fuse 512; selectors 2050 through 2053 invert the sum before D when set.
Pins 5 and 7 use the rising edge of pin 9 OR pin 13; pins 18 and 20 use
pin 16 OR pin 13. Pin 1 asynchronously clears Q. All four outputs always
drive Q and feed it back to the array. Startup remains unknown. These
coordinates, pin assignments and controls follow pages 2-268 and 2-272
of the [National 1990 Programmable Logic Databook](https://bitsavers.computerhistory.org/components/national/_dataBooks/1990_National_Programmable_Logic_Devices_Data_Book_and_Design_Guide.pdf).
Its RM4A description specifies compatibility with the earlier pinout and
JEDEC map. The model qualifies only the named DIP24 interface.

The compiler revision becomes 1, inactive PROM width becomes zero and
initial product workspace becomes 32 instead of 70; each sum retains
eight products. Array storage slots become five instead of nine, matching
the four generated resources plus the reserved slot. Common-clock members
are ordered by array identity; all four original member records remain.
The empty argument record is omitted. Generated plots show all 2056 fuse
positions, including the explicitly unused compatible-map ranges. Every
other pin, node, extension and link byte matches the archival image, with
compatibility metadata attached by identity. Archival files are unchanged.

`devecl16rm4` checks the exact record changes, shuffled metadata donors,
native-reader idempotence, term capacity and 432 complete compiled maps
across default, standalone and archival libraries. ABS and JEDEC vectors
independently exercise all dedicated inputs, feedback pairs and clock
controls. `csim_ecl16rm4` checks 1712 raw-map cases, including every product row,
input phase, polarity and product faults. Sequential comparison includes all three clock
inputs and reset, and proves row permutations across all 16 corresponding
symbolic starting states. Unused fuse values do not affect these circuits.
These checks establish software behavior, not physical-device validation.

## Multiple-gate ECL latches

`pal_ecl_multiple_gate.dev` supplies the DIP24 PAL1016LM4. Its four
8-product sums occupy AND fuses 512 through 1535, with polarity
selectors 2050 through 2053 before the latch data inputs. Outputs 5
and 7 are transparent only while pins 9 and 13 are both low; outputs
20 and 18 require pins 16 and 13 low. Pin 1 asynchronously resets Q.
Outputs always drive their stored value and feed it back to the array;
power-up state remains unknown. Numbered connections follow EC16LM4N,
page 28 of the [Data I/O Logic Diagram Package, September 1990](https://ftpmirror.your.org/pub/misc/bitsavers/pdf/dataIO/981-0251_ProgrammableLogicDiagramPackage_Sep90.pdf).
Only the named DIP24 interface is qualified.

The model changes compiler revision 2 to 1, clears inactive PROM width
4, reduces initial product workspace from 70 to 32 and array slots
from nine to five, and omits the empty argument record. Generated plots
cover all 2056 addresses, including unused compatible-map positions.
Every other pin, node, extension and connection byte matches the archive;
compatibility metadata remains attached by record identity. Archival
sources and all previously modeled device images remain unchanged.

`devecl16lm4` audits these exact differences and checks full compiled
maps, all plot positions, term capacity, invalid descriptions and
native-reader idempotence. Independent raw maps cover every product
row, dedicated input, literal phase, polarity and feedback pair.
Simulation checks defined gate levels and reset; sequential comparison
uses corresponding concrete and symbolic latch states. These are
software checks. With unknown or omitted control inputs, the simulator
retains Q according to its existing latch convention; this does not
model every possible hardware outcome when the latch data differs.

## TIEPAL10H16ET6 ECL latches

`native_pal_p1016.dev` describes the TI TIEPAL10H16ET6 in DIP24
(`p1016et6`) and LCC28 (`p1016et6lcc`) packages. Six latches each store
an OR of eight products (rows from fuses 0, 256, ..., 1280 drive outputs
22, 21, 20, 17, 16 and 15). They follow their sums while /LE (pin 23,
LCC pin 27) is low and hold them while it is high. A polarity XNOR after
each latch is set by fuses 1536-1541, and /OE (pin 14, LCC pin 17)
releases all TTL outputs. The latch Q-bar feeds the array also while the
outputs are released: the true column of each output carries Q-bar and
the complement column carries Q. Power-up is not specified and starts
unknown. Pages 2-445 through 2-447 of the [TI 1990 Programmable Logic Data Book](https://bitsavers.trailing-edge.com/components/ti/_dataBooks/1990_TI_Programmable_Logic_Data_Book.pdf)
give the pinout, fuse numbers and logic diagram.

The catalog entry, which WinCUPL uses, gives each output an active-high
latch function with an intact (0) polarity fuse and an active-low one
with a blown (1) fuse, and takes the true feedback column for an
active-high output. TI specifies the opposite polarity sense: "with the
fuse blown the output is high when the equation is satisfied"; the XNOR
input grounded through an intact fuse is an ECL high, which gives an
active-low output (page 2-445 and the diagram on page 2-446). A WinCUPL
map therefore programs every output with the inverse of its declared
polarity. FuseCraft swaps the two selector values, so active-high outputs
blow their fuse, and marks the active-high function's feedback as
inverted, so that the compiler takes the complement column (Q) for it.
Active-low outputs keep the true column (Q-bar), as in WinCUPL. Designs
using only active-low outputs compile to the same map as before; others
differ in their polarity fuses and in the feedback columns of active-high
outputs. No other record changes.

The fuse-map decoder is generated from the native description into the
ECL table, with the latch gate, enable, polarity fuses and feedback
columns of each package; ABS simulation takes the same gate from that
table. `csim_ecl_et6` audits the record changes against the archive and
checks independently constructed raw maps of both packages: every product
row, dedicated input, literal phase and polarity, the gate and enable,
and the feedback of every latch in both phases, also while the outputs
are released. It compiles a design with both polarities and feedback of
each and simulates it from the ABS and JEDEC files, and checks sequential
comparison with and without latch preloads and the fuse-count and
package guards.

## Intel 85C508 decoder latches

`native_logic_pc508.dev` describes the Intel 85C508 (`pc508`). Each of
its eight output latches is fed by a single NAND product term over the
sixteen dedicated inputs: "a true condition on a p-term drives the output
low". The latches follow their data while ALE (pin 15) is high and hold
it after ALE falls. Outputs 18-25 (O8-O1) are always driven and do not
feed the array; pin 1 is the programming supply. Row k of the 256-fuse
map drives pin 18 + k. The data sheet gives no JEDEC column order; the
catalog's, which pairs the true and complement literals of each input,
matches WinCUPL for designs using every input in both phases and every
output. Pages 3-38 through 3-44 of the Intel 1989 Microcomputer
Programmable Logic Handbook give the pinout and logic diagram.

The catalog entry, which WinCUPL uses, starts the latches low in
simulation. The data sheet states that "no logic high/low state is
guaranteed at power up". FuseCraft marks the power-up state unknown, so
simulation shows X until ALE first opens the latches and sequential
comparison needs latch preloads. This header byte is the only record
change, and compiled maps are unchanged.

A small generated table (`devdecode_latch.h`) supplies the fuse-map
decoder: fuse and pin counts, the latch gate, each latch's fixed polarity
and product row, and the input columns, all taken from the native
description, whose live records must match its signature. `csim_pc508`
checks independently constructed raw maps for every row, input and
literal phase, the erased-row and AND cases, a compiled design through
ABS and JEDEC simulation with the unknown start, sequential comparison
with latch preloads and the fuse-count and package guards.

## MMI MegaPAL banks, preload and reset

`native_logic_mode1.dev` describes the MMI PAL32R16 (`p32r16`,
`p32r16lcc`) and PAL64R32 (`p64r32`, `p64r32pga`). Pages 2-4 and 2-119
to 2-125 of the MMI 1986 PAL/PLE Handbook describe them. Each output pair
shares sixteen product terms. Each term has two steering fuses, one per
OR gate, and "it is possible to blow both of the steering fuses thereby
completely disabling that product term". The sum passes a polarity fuse
("the unprogrammed state is active low") into a D flip-flop. Registers
"can be bypassed in banks of eight". The output buffer inverts and the
array reads Q-bar, so a registered output feeds back its own pin level.
Each bank of eight has a clock, an active-low output enable and an
active-low preload pin (/PL). The PAL64R32 adds an active-low reset per
bank (/PS), which "sets a bank of eight registers to a logic LOW".

The data sheet gives no JEDEC addresses for the polarity, steering and
bypass fuses. The catalog's addresses, which WinCUPL also writes, are:
rows of 64 (128) fuses with sixteen rows per output pair; polarity fuses
from 8192 (32768), two per pair and blown for active high; two steering
fuses per row from 8208 (32800), intact to connect; and one bypass fuse
per bank at 8464-8465 (33312-33315), blown for a bypassed bank. The lower
steering and polarity fuse of a pair belong to the pin the catalog lists
first. WinCUPL and FuseCraft compile identical maps for probe designs on
`p32r16`, `p64r32` and `p64r32pga`, and `jedsim --equations` reads the
source equations back from the WinCUPL maps.

A generated plane table (`devdecode_plane.h`) supplies the fuse-map
decoder from the native description: product groups, steering, polarity,
the bypass fuse and each bank's clock, enable, preload and reset pins. It
is admitted only when the live records match their signature. Simulation
follows the data sheet where it is explicit and these assumptions where
it is not:

- Assumption A1: "Bypassing a bank of registers eliminates the feedback
  lines for those outputs" (p. 2-4). A product term that reads the
  feedback column of a bypassed output is unknown, unless another literal
  of the term is false.
- Assumption A2: the data sheet says that a high level on a bank's output
  enable disables its outputs, "the data to be loaded is presented at the
  output pins" and a low level on /PL loads it, asynchronously to the
  clock (p. 2-4). While /PL is low, each register of a disabled bank
  takes the level driven onto its pin, so that the pin shows that level
  once enabled. The register holds the complement, because the output
  buffer inverts. Preload overrides the clock, and the value is held
  after /PL rises. The registers of an enabled bank are unchanged; their
  own output would load the value they already hold. An output pin that
  is not driven to 0 or 1 loads an unknown level.
- Assumption A3: /PS is asynchronous ("asynchronous reset", p. 2-119)
  and holds its bank's registers low while it is low. It wins over the
  clock and over /PL. An unknown /PS makes every register that is not
  already low unknown.
- Assumption A4: the data sheet calls product-term sharing mutually
  exclusive, but this is how the compilers place terms. It does not say
  what a term does with both steering fuses intact, as in an unprogrammed
  device. FuseCraft lets such a term feed both OR gates. A term with both
  fuses blown feeds neither.
- A5, from the data sheet rather than an assumption: "the registers power
  up to a logic LOW" (p. 2-119), so every output starts high in either
  polarity.

An undriven /PL or /PS is inactive. `csim -f` reads preload data from
the vector's columns for the output pins of the disabled bank. Driving an
enabled output is reported as a conflict, as for other outputs. The
registers of a bypassed bank are not simulated. `jedcompare` explores /PS
as an input but holds /PL inactive. Sequential comparison starts from
power-up; `--preload-left` and `--preload-right` set other starting
states instead. `--list-state` names the storage `R<pin>`. Its values are
raw Q, so `R4=0` means that pin 4 is high.

ABS simulation (`csim` without `-f`) follows the same rules. This is a
deliberate difference from WinCUPL. There a vector with /PL low is a
preload of every register from its output column, regardless of bank
and output enable, and the registers start unknown. That happens because
the catalog headers say `power_up = unknown`, and because CUPL treats
the preload pin kind as a global preload. The native descriptions now
say `power_up = low`. That header byte is the only record change, and
compiled maps and absolute files are unchanged. `devnative_logic` and
`devdefault` accept exactly that byte, and the decoder generator
requires it. The ABS banks come from the connection table of the
library: a group whose head is a pin in the role of output enable
(`oe_term`), preload (`extension_25`) or reset (`extension_26`), with D
registers as members. Only registers with both a preload and an
output-enable pin take part, which leaves the PAL20RA10 preload alone.
In such a design the preload pin no longer turns a vector into a
preload. The vector is simulated normally, and its 0 and 1 values on
the outputs of a bank only drive the pads. After the clock, each bank
register takes the level that A2 and A3 give. Vector values are
logical, so a 1 on an active-low output drives its pad low. In both
simulations, an asynchronous /PS already holds the registers low before
the clock edge, so other banks clock in the reset levels. /PL acts after
the clock. The explicit `P` preload vector of the
simulation language is unchanged. Assumption A1 cannot arise in a
compiled design: the compiler refuses an equation that reads a bypassed
output (`[0014cb]`).

The PGA pinout of the PAL64R32 is not in the handbook. The catalog gives
inputs 29-32 (array columns 112-126) the PGA pins 81-84 of inputs 25-28.
`p64r32pga` maps are therefore decoded only while no live product term
reads those columns. Otherwise they are refused, with a message that the
pins are not documented. The catalog pin numbers are unchanged.

`csim_megapal` checks independently constructed raw maps of all four
devices against a model of this circuit. It covers every row, steering
choice, input column and phase, and register feedback, also while
outputs are disabled. It checks each assumption and the PGA refusal. It
runs compiled designs per device through ABS and JEDEC simulation of the
same vectors and the independent model of their maps. These designs
cover power-up, clocks, output enables, /PL, /PS and active-low names in
every bank. It also covers sequential comparison with seeded
preloads, combinational comparison of bypassed maps and the fuse-count
and package guards. `jedsim_equations` round-trips `p32r16` and
`p32r16lcc` maps. For the PAL64R32, the bank clocks, enables and resets
are too many inputs for a sequential proof within the `jedcompare`
limits. There the dumped design must compile to a map with the same
equations.

## LCC ECL latch master reset

The native reader corrects the master-reset pin and connection polarity
for `p1016ld4lcc` and `p1016ld8lcc`: pin 2 resets the latches when high.
The correction requires the documented 28-pin, 2056-fuse profile and its
four- or eight-latch resource counts. It changes only the original reset
pin kind and reset connection role, and is idempotent. The pin assignment
and reset behavior follow pages 469-470 of the [National 1986 Programmable
Logic Design Guide](https://bitsavers.trailing-edge.com/components/national/_dataBooks/1986_National_Programmable_Logic_Design_Guide.pdf).
Archival source records remain unchanged. Native byte tests cover malformed
profile headers, and ABS tests exercise every latch with reset asserted
across both banks' gate levels.

## PAL10H20G8 shared latches and bypass

`pal_ecl_g8.dev` supplies the DIP24 and PLCC28 descriptions through the
shared `pal_steering` backend. Four eight-term banks share rows between
adjacent outputs. Every row selects at most one of the pair; sharing the
same equation across both outputs requires separate rows. The 32-by-40
AND plane occupies fuses 0–1279, the eight bypass selectors occupy
1280–1287, and the 32-by-2 steering plane occupies 1288–1351.

Each output has a true-polarity latch, a bypass mux and physical-pad
feedback. DIP gate 1 controls outputs 4/5/7/8; gate 13 controls
17/18/20/21. Gates are transparent low, and startup state is unknown.
The package map moves these controls to PLCC pins 2 and 16 and preserves
the four NC pads. Mode 0 selects latch Q; mode 1 selects the direct sum,
using the manufacturer convention documented below. The models make no
physical programming/readback claim.

The exact record audit permits revision 2→1, initial capacity 40→32,
clearing the unused PROM width, the separately reviewed pin/mode repairs,
PLCC gate roles aligned with the DIP latch-input role, complete generated
plots and omission of the empty fitter argument. Compatibility attributes
are retained in the assembled catalog. Each old selector's compatibility
byte follows its specific latch or bypass function; the attachment rule
checks complete source and target graphs, including distinct old polarity
classes. No unexplained record data is discarded from the archive.

`devecl_g8` checks every record byte, metadata donors, malformed models,
complete compiled maps, capacity limits and all plotted fuse addresses.
`csim_ecl_g8` constructs raw maps independently for every AND coordinate,
both routing choices, all bypass combinations, gate behavior and physical
feedback, then checks combinational and sequential equivalence. Sequential
proofs include explicit and symbolic initial states; a missing initial
state remains inconclusive when required by the proof.

## PAL10H20G8 PLCC latch gate

The `p1020g8lcc` interface places its first latch gate at physical pin 2,
matching the AMD 1988 PAL data book, pages 5-382 and 5-384. The archived
input record and latch-control connection both incorrectly name NC pin 1.
The interface changes only those two pin fields. The native reader applies
the same atomic correction to the matching 28-pin, 1,352-fuse description;
it preserves the separate NC record, all selectors and compatibility data.
Already corrected or structurally different records remain untouched.

`ecl_g8_plcc_gate` audits every emitted byte, checks the reader's identity
guards and idempotence, and compares complete DIP/PLCC compiled maps for
all dedicated inputs and outputs. It also exercises both gates as array
inputs and rejects all four physical no-connect pins.

## PAL10H20G8 latch gates

The two PAL10H20G8 latch banks are transparent when their physical gate
is low and retain data when it is high, as specified in the AMD 1988 PAL
data book, pages 5-384 and 5-385. ABS simulation applies that polarity to
`p1020g8` and `p1020g8lcc` with their matching package and fuse counts.
Gate declaration polarity does not change the physical control level.

`csim_ecl_g8_gate` checks all eight outputs, both banks, inverted gate
and output declarations, data and feedback complements, missing gates
and negative expected vectors. These ABS checks do not validate the
separate JEDEC bypass selector encoding. Unknown gates retain the
simulator's existing hold convention, which does not model all possible
physical outcomes of an uncertain gate level.

## PAL10H20G8 output modes

Each PAL10H20G8 output has a true-polarity latch and a bypass selector,
not a programmable output inverter. Selector 0 uses the latch; selector 1
connects the product sum directly to the output. The interface now exposes
both functions as fixed-positive outputs. Inverted declarations are
implemented in the product equations, leaving the selected storage mode
unchanged. The native reader repairs only the complete original four-bank,
sixteen-selector graph for the named DIP and PLCC descriptions. All other
bytes, including each node's compatibility byte, remain unchanged.

The mode encoding follows the manufacturer diagram in the AMD 1988 PAL
data book, page 5-384. The numbered Data I/O September 1990 diagrams on
pages 40 and 41 establish the array and selector coordinates, but reverse
the mux labels relative to AMD. This implementation uses the manufacturer's
explicit selector diagram; physical programming/readback has not been
performed. The discrepancy is not hidden by comparison exclusions.

`ecl_g8_output_modes` audits every record byte, exercises malformed and
reordered records, and checks complete emitted maps plus ABS behavior for
both modes, every output and dedicated input, and both data/output
polarities. Archival descriptions retain their original records.

## ECL stored-output polarity selectors

The native reader corrects the eight output-selector pairs in
`p1016ld8`, `p1016ld8lcc`, `p1016ld4lcc`, `p1016rd8lcc` and
`p1016rd4lcc`. An intact selector fuse (0)
selects true polarity, and a programmed fuse (1) selects inverted polarity,
as specified on page 465 and the numbered diagrams on pages 473, 475, 477 and 479
of the [National 1986 Programmable Logic Design Guide](https://bitsavers.trailing-edge.com/components/national/_dataBooks/1986_National_Programmable_Logic_Design_Guide.pdf).
This includes the four combinational cells in the mixed RD4/LD4 interfaces.

The repair requires all eight array records and all sixteen original
selector records to match their package pins, functions, row geometry,
addresses and old encodings. It changes only the selector operands,
preserves every other record byte and is idempotent. Partial or custom
profiles remain unchanged. `devecl_output_selectors` checks complete maps
for every dedicated input, output and polarity, shuffled records and
malformed profiles. Archival source files retain the original operands.

## ECL storage simulation data path

For `p1016ld8`, `p1016ld8lcc`, `p1016ld4lcc`, `plsi1016ld4`, `p1016rd4`,
`p1016rd4lcc` and `p1016rd8lcc`, the native reader changes
simulation output-polarity mode from 0 to 1 when the original package,
fuse geometry and storage counts match. The polarity selector precedes
the register or latch D input. Master reset therefore clears physical Q regardless
of the output declaration's polarity; declaring an active-low signal
changes its logical interpretation, not the physical reset level.
This follows the numbered circuits on pages 473, 475, 477 and 479 of the [National
1986 Programmable Logic Design Guide](https://bitsavers.trailing-edge.com/components/national/_dataBooks/1986_National_Programmable_Logic_Design_Guide.pdf).

Only the simulation-mode byte changes; selector encodings and source
archives are retained by this correction. Native tests cover all thirty-six
registers and latches in both declaration polarities and libraries, plus idempotence,
exact one-byte changes and malformed-profile guards.

## Shared and steered PAL hardware

`pal_shared.dev` supplies PAL16/20 SP8/RSP4/RSP6/RSP8 and PAL20
S10/RS4/RS8/RS10, including their supported LCC and MLCC packages. The
64-row SP/RSP arrays allow each pair to share a product; the 80-row S/RS
arrays steer products exclusively and include two fixed end sums. An
unregistered output consumes one edge row for OE. RSP6 pairs can mix a
register and combinational output. Polarity is before D; registered output
and feedback use Q-bar independently of the global active-low output enable.

Resource IDs, D/OE extensions, connection groups and capacities are generated
from the banks and cells. Default assembly retains archival compatibility
attributes and node metadata. Deliberate record differences are:

- New descriptions use revision 1 and initially allocate one term slot per
  physical product row. RS4 uses 13 array slots, including the sentinel,
  instead of the archival spare slot.
- PAL20RSP8 generates the already-reviewed clock/OE endpoint for the eighth
  register. MLCC power attributes use ground 15, matching the pin table.
- RS8's plain-output rejection guard for pin 21 names that pin instead of
  pin 22. RS10's guard for pin 18 names that pin, and the pin 16 guard belongs
  to bank 5. The same changes use each package's physical pins; the RS10 MLCC
  pin 18 guard was already correct. Both versions reject plain equations on
  these registered outputs. A restricted identity map carries the original
  metadata to the corrected guards; active D functions are unchanged.
- Generated fuse plots show every logic, routing and polarity bit with
  physical output labels and separate OE rows. RS4 MLCC retains its eight
  trailing zero-default fuses and its 3338-bit catalog length. Those bits
  have no assigned circuit function; the JEDEC reader also accepts the
  3330-bit map.

RS raw-Q startup is low in JEDEC simulation, as specified in the device
model; SP/RSP startup is unknown. The legacy ABS header's unknown startup
convention is retained. Native ABS/JEDEC comparisons initialize registers
before checking outputs, while the independent raw-map suites explicitly
check initial state and preload behavior.

`devpal_shared` checks every active record against reviewed deltas, exact
metadata attachment, bank ownership, malformed models, native readers,
standalone/default/archive fuse equality, all bank-capacity boundaries,
complete native fuse plots and register-use rejection. `csim_pal_sharing` and `csim_pal_steering` exercise
independently assembled maps for every product, route, input, polarity,
register control and feedback path. These are software validation results,
not physical-device measurements.

## Family coverage and legacy inputs

Hardware families derive compiler resources from arrays, cells and routing.
Templates share complete product/control groups and ordered signal views;
inheritance shares declarations across package and option variants.
Workspace sizes follow the generated resources where that matches the
native ABI. Explicit capacity overrides retain other allocation conventions.

The `native_graph` families cover 99 PAL, IFL and special-logic
entries. They retain programmable OR planes, register and latch functions,
feedback links, selector encodings, initialization and plot programs. Existing
compiler-family codes 1, 2, 7 and 255 remain explicit ABI settings. These graphs
preserve the archival images, including discrepancies between pin annotations,
workspace capacities and physical counts. Unresolved physical interpretations
remain explicit compiler contracts rather than being discarded or assigned
invented fuse ownership.

PROM hardware descriptions cover all fourteen address/data-width combinations,
with the reviewed generic-memory differences above. The fixed value 131072
in inactive fuse-address fields remains a binary-interface marker, not a
physical memory address.

Every family source compiles independently. `devdefault` checks complete
family registration, lookup order, metadata and default selection.
`devpal_graph`, `devifl_graph` and `devnative_logic` check every native graph
image byte and native-reader output against the archival descriptions, plus
complete compiler outputs. These checks establish compiler compatibility;
simulation and physical-device validation retain their stated per-family
boundaries.

The `representation = interface` parser remains available for existing
input files. Catalog-set formats 3 and 4 can still register those inputs;
the format-5 default manifest uses only hardware and fitter families.

External-fitter descriptions cover all 334 selected interfaces. They retain
ports, internal resource declarations, extension aliases, option lists,
argument ordering and part names. The MACH110/120/130/210/215/220 entries also
contain native product and connection graphs; those graphs remain intact.
Declaring an external interface does not supply its external fitter or add
fuse-level simulation. ATF150x devices use the existing built-in fitter path.

The shared library reader also corrects the registered `g24v10ms` output
on pin 26 to join the global output-enable group through its D array (3),
rather than the combinational OE array (1). This makes the registered output
follow pin 15 like the other nine cells. Archival descriptions retain the
stored connection; the correction applies when tools load the device.

For `p18v8`, the stored pad-feedback selectors point outside the declared
2752-fuse map. The shared reader takes each replacement from the high bit
of the same pin's valid two-bit macrocell selector. S1 selects register
feedback when clear and pad feedback when set, as specified by the
TICPAL18V8 macrocell table in the
[TI Programmable Logic Data Book, pages 2-260 through 2-262](https://bitsavers.trailing-edge.com/components/ti/_dataBooks/1988_TI_Programmable_Logic_Data_Book.pdf).
This permits ordinary input-pin configuration to replace the compiler's
special case for input-only macrocells. The archival images are retained.

TI specifies a 72-bit electronic signature word for the TICPAL18V8 in
[data sheet D3087, page 2-269](https://datasheet.datasheetarchive.com/originals/scans/Scans-001/Scans-0022965.pdf).
The catalog's 36-by-74 array and sixteen selector bits occupy addresses 0
through 2679; its 2752-bit map leaves 72 trailing bits. This supports
identifying their purpose as signature storage, but does not establish the
JEDEC address or character/bit ordering independently. The archival and
generated native interfaces retain zero signature length, so compilation
does not write text into that range. The hardware model explicitly owns the
remaining 72 raw bits with unresolved encoding. The decoder excludes it from
logic; inspection still compares every bit. Signature emission awaits
verified encoding information.

## ATV5000 internal nodes

The default `v5000` interface completes all 24 buried cells. Its catalog
node table ended after the data records for node 85: that node lacked
clock, asynchronous preset and reset records, and nodes 81–84 and 87–92
lacked all function/product records. The pin and connection tables already
assigned their resources. In particular, compiling a register on node 85
could leave its clock product disabled.

Add the missing 43 product groups using the same D/T, clock-enable,
reset/preset and combinational-feedback descriptions as the existing cells.
The regional data banks and universal control banks follow the same layout
in all four quadrants. Existing records, identifiers, connection groups and
archival descriptions are retained.

The same interface also defines all 52 primary-register aliases (nodes
145–196) and all 52 universal-feedback sums (nodes 197–248). Primary
aliases expose Q1 independently of a combinational physical output. Their
A sums contain three regional terms and one universal term. Universal
aliases expose sum B independently of Q1: B contains three regional and
two universal terms. Clock, clock-enable, asynchronous preset and reset
controls belong to Q1, whether addressed by the pin or its numbered alias.

The fitter reserves each shared sum before placing the physical output.
With a primary alias allocated, the output uses B, optionally combined
with C when Q2 is unused. With a universal alias allocated, the output
uses Q1 and A only. Conflicting assignments and physical-pad feedback
paths that the independent B bus replaces are rejected. Declaring the
same Q1 register through both names is also rejected.

Comparison tests allow exactly 741 added records: 117 for the missing
buried cells, 520 for primary aliases and 104 for universal aliases. All
824 product groups are now defined; every other image byte is checked.
Regressions cover D/T registers, physical fuse addresses, clock gating,
asynchronous controls, cross-quadrant universal feedback and product-term
capacity boundaries. ABS and JEDEC traces include deliberately wrong
vectors to verify failure reporting.

## Storage and comparison rules

Generated headers contain name `FuseCraft`, revision `v1.0` and description
`FuseCraft device descriptions`. Directory names, active flags and lookup
order are retained. Image lengths, record counts, widths and offsets are
calculated; section capacities equal counts and stored process pointers
are zero. Unreferenced image gaps are not emitted. Text fields retain all
bytes before their first NUL; bytes after it are zero.

Current readers locate records by count, width and offset, and allocate
images by image length. Descriptor capacity is not a silicon resource or
an allocation size in these readers: changing 5,000 to 94 saves no memory
by itself. Attribute resource limits are separate and remain intact.

| Section | Bytes | Disposition and established meaning |
| --- | --- | --- |
| Attributes (3) | 4 | Retained as `compatibility.attribute_4`; nonzero only in `f506`, `f506lcc` and `mapl144` |
| Attributes (3) | 5, 7, 20 | Retained as `compatibility.attribute_5`, `attribute_7` and `attribute_20`; no circuit meaning established |
| Attributes (3) | 6, 31–36, 50, 57–60 | Reserved zero regions; zero in all 836 entries, emitted as zero and compared |
| Pin functions (6) | 9 | Reserved zero byte; zero in every source record, emitted as zero and compared |
| Node functions (7) | 26 | Retained as `legacy_width`; the historical field label is `width`, distinct from the next byte's `jwidth` |
| Connections (10) | 4 | Reserved zero byte; zero in every source record, emitted as zero and compared |

No current native computation reads the five compatibility fields. The
node diagnostic labels establish that `legacy_width` and `row_width` are
separate quantities, not that one can be derived from the other. For example,
`p10l8` array records have legacy width 32 and fuse row width 20. The exact
values remain in every catalog description; compilation no longer discards
them. Assigning circuit names to the four attributes would imply knowledge
that the reader audit and controlled tests do not establish.

`audit.py` requires each record byte to belong to a named field or an
explicit reserved zero region, rejecting gaps and overlaps. Reserved regions
are not comparison exclusions. A nonzero value on either side differs from
the catalog's zero, so extending the supported format requires reviewing
that field. Zero-only observations are not proof that the bytes are unused
in every library tool.

Connection byte 12 is a configuration value and is retained and compared.
Attribute bytes 51–56 describe generic `SEQUENCE` expansion and are also
retained and compared, including alternate function codes when the count
selects only the primary function.

Controlled compilations preserved JEDEC, ABS and normalized documentation
when the compatibility fields, section capacities or stored pointers were
changed in selected devices. Generic state-machine count changes supplied
positive failure controls. These results support the tested reader behavior;
they do not justify deleting compatibility data or assigning it new meaning.

Separate reference simulations cover `p10l8`, `g20v8`, `v750c` and `f506`.
For each, independently setting each of the four attributes and every legacy
width to a nonzero sentinel, or clearing all five fields, preserved the
waveform and listing apart from its creation time. Wrong expected outputs
failed in all four cases. Changing the power-up attribute changed both
registered-device waveforms, confirming that the selected library affects
simulation. These are bounded behavioral checks, not a claim that every
possible historical consumer ignores the compatibility fields.
The rebuilt default library also reproduces all four reference simulations,
including the regenerated header, capacities, pointers and image layout.

Catalog comparison checks every record byte, including reserved bytes,
record order, inactive operands and empty records. Only bytes after a text
terminator are normalized. This is record equality, not whole-file identity:
headers, section capacities, stored pointers and image layout follow the
storage rules above. The native reader applies its existing repairs to both
reference and catalog-compiled images, and tests compare those results too.

For `g24v10ms`, pin 19's combinational enable array is limited to its
single product row at fuse 2304. Its stored count of eight incorrectly
includes the seven data rows. The reader corrects the enable count while
preserving the registered data array's eight rows and the archival record.
Designs needing more than one enable product term are rejected before
those terms can overlap the data equation.

For `p18cv8`, register feedback uses Q-bar before the output multiplexer.
The reader sets the register inversion flag from the selected output
polarity so both plain feedback and `.dfb` emit the correct array column.
Combinational records and stored library images are unchanged.

The GAL20XV10 input and feedback interfaces select simulation polarity mode 2
when loaded. Their programmable XOR is before D and their output buffer
inverts Q, so every registered output starts high after Q resets to zero.
The stored interface records remain unchanged. `csim_gal20x_powerup` checks
both packages, both global modes, all ten outputs and both declared polarities,
including clocked data and output-enable behavior.

For `g16v8hslcc`, the reader corrects the simple-mode unlatched input
from pin 20 to pin 12 when its matching `.lq` record confirms the route.
Both use line 16, columns 30/31 and selector fuse 2209; pin 20 is ground.
The catalog record is retained. Tests compare the DIP pin-10 and PLCC
pin-12 fuse maps, simulate both output polarities, and reject pin 20
as a logic input.

The `g16v8h*` interfaces describe the PALCE16V8HD architecture: its DIP24
and PLCC28 pin maps, 32-column array, D/T registers, input latches and
output-driver controls match the
[AMD PAL Device Handbook](https://bitsavers.trailing-edge.com/components/amd/programmable_logic/1993_AMD_PAL_Device_Handbook.pdf),
pages 2-135 through 2-143. The legacy mnemonics remain available.
The complex-mode views `g16v8hma` and `g16v8hmalcc` require SG0/SG1 = 1/1;
the reader corrects their SG1 initializer at fuse 2193. The catalog's 1/0
encoding selects simple mode and, with SL0 = 1, disables the output driver
instead of using its output-enable product term.

The same documentation establishes the additional controls. Input latches
are transparent while LE is high and hold while LE is low; LE is DIP pin 4
or PLCC pin 5. SL2 and SL3 select direct versus latched input and feedback
paths. SL4 selects totem-pole versus open-drain output, exposed by `.tec`;
SL5 selects D versus T registers. The catalog places these four eight-bit
banks at 2194, 2202, 2210 and 2218, respectively. A set bit selects direct
input, direct feedback, totem-pole output or a D register. These addresses
come from the catalog's selectors; the handbook establishes their circuit
meaning. Both packages reset the register state low at power-up.

The field-preservation audit is complete: every byte has an explicit
retention or normalization rule, and unexplained nonzero fields are retained.
The four attribute meanings and the numerical interpretation of legacy
width remain unspecified. They are compatibility data, not prerequisites
for describing the hardware resources used by the compiler and simulator.

## Deliberate hardware-model differences

The 750 and 2500 families share array geometry and macrocell placement across
their original, B and C revisions. Original revisions have fixed D registers
and individual product-term clocks. B revisions add D/T and global-clock
selection; the 2500B also adds secondary feedback bypass. These distinctions
follow the manufacturer application notes
[Using ATV750/750B/ATF750C](https://www.microchip.com/content/dam/mchp/documents/OTH/ApplicationNotes/ApplicationNotes/Atmel-0459-PLD-Using-ATV750-750B-ATF750C-ApplicationNote.pdf)
and [Using ATV2500 and ATV2500B](https://ww1.microchip.com/downloads/en/Appnotes/DOC0458.PDF).
The original ATV2500 PLCC interface retains NC pins 4 and 26, unlike the B/C
ground declarations. Package positions and all archival entries remain explicit.

The default library now uses these models. Assembly copies the four
compatibility attributes from each selected catalog entry and retains node
`legacy_width` by array, pin and function, rather than by record position.
Array declarations are matched by array and function alone. Missing matches
or conflicting catalog values fail the build. The unsupported ATF2500C
records intentionally omitted below remain in the archival catalog sources.
This metadata transfer changes no modeled hardware field and does not infer
legacy width from the fuse-row width.

The family files generate table IDs, connection groups and plotting programs
from hardware resources. Their generated images must need no native reader
repairs. Reviewed hardware comparison applies the documented
reader repairs to references, clears inactive PROM operands, and omits empty
fitter-argument records. The five compatibility fields are reported separately
as `compatibility_equal` and `compatibility_differences`, with per-field counts
and examples. They are normalized only for the hardware record comparison;
`canonical_equal` alone does not claim preservation of that metadata.
Reserved bytes remain part of both comparisons. All remaining differences
are reported.

Reports identify that mode as `normalized_hardware`. Mnemonics without a
reviewed rule use `strict_records`, also used for catalog comparisons.
Strict comparison retains compatibility metadata, inactive PROM operands and
all records in equality, including empty fitter arguments. It excludes
only section storage metadata and bytes after text terminators; it does
not infer native reader repairs. The console also names the comparison
mode. `devcompare` checks self-comparison for every registered hardware
family and independently changes hardware, reserved and compatibility
bytes to check strict mismatch reports and the existing reference lookup.

| Family / interface | Deliberate difference |
| --- | --- |
| PAL16RA8 startup | Reset raw Q low before the fixed output inverter, so enabled physical outputs initially read high for either programmed polarity. Apply the same bounded correction in the archival reader; fuse maps and other image bytes are unchanged. |
| PAL20RA10 startup | Set all four package interfaces to raw-register reset low. The polarity XOR precedes the register, so enabled physical outputs initially read high for either programmed polarity. The reader applies the same startup correction to archival libraries. |
| PAL20RP hardware models | Use revision 1 and derive term-workspace capacity from populated rows, with physical-order pin IDs and complete generated plots. Order registered polarity choices consistently before the inactive combinational alias. Remove unused `io` names from DIP RP4A/RP6A and unused `oe` names from RP10A packages; neither has matching function resources. Their equations are rejected through both library paths. Preserve every other normalized record, including the reviewed startup and pin corrections. |
| Enhanced PAL20RP4/6/8/10 A variants | Model the polarity XOR before D and reset raw Q low, so all registered pins start high. The reader applies the same two simulation attributes to archival libraries; fuse maps are unchanged. |
| PAL20XRP4/6/8/10 DIP/LCC | Apply the polarity XOR before D and reset raw Q low, so registered pins initially drive high for both programmed polarities. Correct only these two simulation attributes in the family descriptions and archival reader; fuse maps are unchanged. |
| PAL20XRP4 DIP/LCC | Connect the third combinational output, DIP pin 21 or LCC pin 25, to its own enable array 5 and data array 6. The previous connections incorrectly selected the preceding output's data array and this output's enable array, also leaving the enable fuse row disabled when no OE equation was supplied. Repair these exact endpoints in both family descriptions and the archival reader. |
| PAL20G10 28-pin packages | Connect the clock group to the ten D arrays, not their adjacent OE arrays. The reader applies the same endpoint correction to archival libraries. |
| PLC16V8/PLC20V8 hardware descriptions | Generate all six views from one shared family, retaining the automatic mode-selection policies. Emit revision 1, clear inactive PROM width and omit the empty fitter argument. The automatic PLC20V8 body uses the fixed view's AC2 input selector. Generate all 72 rows at width 36/44 and print each polarity, two-bit mode and shared control fuse in the plot. |
| PLC16V8/PLC20V8 startup | Model the XOR before D and raw-Q reset to zero. All registered outputs start high regardless of their programmed polarity. The reader applies these simulation settings to archival libraries too. |
| PLC16V8/PLC20V8 | Register feedback uses Q-bar in the physical pad columns. Remove the extra node inversion in `f16v8d` and the reversed register columns in `f16v8`, `f20v8`, `f20v8d` and `f20v8s`. The reader applies the same repairs to archival libraries. |
| PAL20RP4/RP8 LCC | Map feedback columns 30/31 to output pin 19, replacing pin 16. PAL20RP8 also maps columns 34/35 to output pin 18, replacing pin 15. The reader applies these bounded pin-number corrections to archival libraries. |
| Enhanced PAL20RP8 LCC | Map dedicated input columns 20/21 to pin 9 instead of the unconnected pin 8. The reader applies the same bounded pin-number correction to archival libraries. |
| GAL20VP8 PLCC | Rotate all physical pin endpoints by seven positions to match the package mark: clock 2, output enable 14, ground 21 and supply 7. Correct pin records, nodes, connection endpoints and fuse-plot labels in all four views. The reader applies the same repair to archival entries identified by their old power pins. Fuse coordinates and compatibility bytes are retained. |
| PAL19 R/T hardware models | Use revision 1 and 64 initial term slots; derive array/input capacities and line IDs from the model. PAL19L8 uses seventeen array slots instead of eighteen, and its input-storage connection follows the eight OE groups without an unused group number. Sort physical pin aliases consistently and generate complete array and input-selector plots. Every remaining normalized record matches the catalogs. |
| PAL19 R/T LCC | Connect the first input register or latch to pin 3 instead of pin 2. The reader applies the same single-endpoint correction to archival libraries. |
| Older LCC ground attributes | Set ground to pin 15 in the 17 PAL interfaces listed by `devmlcc_ground.py`, matching their pin-function records. Pin 14 remains an exported input in PALASM netlists. The reader applies the same one-byte correction to archival libraries. |
| PAL20L10 MLCC | Set ground to pin 15 in both the attributes and pin-function record; retain pin 14 as an array input. The reader applies the same bounded correction after checking the two adjacent input-column pairs and power-pin records. |
| PAL12L10 LCC | Move the ninth output and its product array from pin 16 to pin 18; pin 16 remains a dedicated input. The reader applies this bounded correction to archival libraries. |
| PAL20X8 first output enable | In DIP, LCC and MLCC entries, mark the first output-enable array as a control with one product row. Its former three-row allocation overlapped two of the adjacent output's data rows. The native reader repairs only the matching array and leaves all three data rows unchanged. |
| PAL20L2 MLCC | Move the second output and its product array from pin 21 to pin 22; pin 21 remains an input. The reader applies the same bounded correction to archival libraries. |
| PAL24L10 and PAL24R10 | Correct the swapped power pins: VCC is pin 7 and ground is pin 21. Update both attributes and pin-function records; the reader applies the same correction to archival libraries. |
| PAL20RSP8 DIP and LCC | Replace the duplicated penultimate-register endpoint in both clock and output-enable groups with the last register (DIP pin 15, LCC pin 18). The reader applies the same correction to archival libraries; all other connection bytes are retained. |
| Simple PAL, all eight L/H interfaces | Use revision 1, clear the inactive PROM width and omit empty fitter arguments. Generate line IDs in package order and initialize the expandable term workspace with 16 entries instead of 40. Fuse columns, output polarity and product allocations are unchanged. |
| Large polarity PALs, ten DIP/LCC interfaces | Generate package-order pin IDs and complete plots. Use revision 1, remove inactive PROM width and empty fitter arguments, and size the initial workspace to 20 rows or PAL20P2's 16 rows. PAL18P4's four negative output views use the generated active-output marker; their previous zero markers have no feedback or extension-pair consumer. All other record bytes retain their catalog values. |
| PAL16L2/H2 | Remove the unused line-ID gap; input slots become 19 instead of 20, including the sentinel and both power pins. |
| PAL14H4 | Set the array polarity annotation to positive, matching its output record. Only the output record controls the physical polarity. |
| Programmable-polarity PAL, four ordinary P interfaces | Use revision 1 and sixteen term-workspace entries, assign input IDs in package order and omit empty fitter arguments. PAL16P2 uses nineteen input slots including the sentinel and power pins. Generate both polarity choices from one selector per output and print every array and polarity fuse. All other normalized records match the catalogs. |
| Simple PAL plots | Generate one group per output sum, labeling its first JEDEC row and printing each populated fuse exactly once. |
| Standard V8, all | Use revision 1, clear inactive PROM operands and configuration addresses, and omit empty fitter-argument records. Fixed-mode initialization ranges and plot instructions match the catalogs. |
| PALCE16V8HD, all | Use revision 1, clear the inactive PROM width and omit empty fitter arguments. Generate all six power pins, the latch aliases, eight output-buffer arrays, D/T controls and complete connection groups from one family. Preserve compatibility fields and all archival descriptions. |
| PALCE16V8HD automatic views | Populate pin operands, initialization, connections and plots from the registered view; keep the three original selection rules. The PLCC view uses signature fuse 2056, 33 array slots and the registered polarity/reset attributes. |
| PALCE16V8HD fixed views | Encode the existing complex-mode SG1, PLCC pin-12 and registered PLCC reset corrections directly. Clear the inactive reset attribute in the two DIP combinational views; output registers are absent in those modes. |
| PALCE16V8HD latch connections | Use the actual LE line in each mode. Add the missing clock/OE input-latch connections in complex mode, eight output-latch connections in registered PLCC, six in complex PLCC, and all 14 missing aliases in simple PLCC. Use the DIP registered I/O-feedback kind in both packages. |
| PALCE16V8HD plots | Emit every array row and all six control banks with physical package labels. The PLCC catalog plot skips the wrong pins after the fourth output; the generated plot names all eight outputs correctly. |
| GAL16V8 automatic views | Describe the signature at 2056 rather than 2048, consistent with the fixed modes. Derive eight registers and 25 array slots for the registered body in A/C/CP entries. Automatic compilation selects a fixed view. |
| `g16v8s`, `g20v8s`, `g20v8slcc` | Describe the six feedback-capable pads as feedback sources without an input-mode configuration write. AC1 defaults to input mode; an output equation selects output mode. Reading that output in another equation no longer overwrites AC1 and disables its driver. |
| GAL20V8 automatic views | Populate the placeholder pin/node operands, initialization ranges, plot and connection records from the registered view. Selection rules and priorities remain unchanged. Preserve the original `legacy_width` values through default assembly. |
| `g20v8as`, `g20v8cps`, and their PLCC views | Combine each duplicate input/feedback pair into one feedback record with the same line and columns. |
| `g20v8cpms`, `g20v8cps` | Reserve DIP pin 4 for power-down. The catalog incorrectly reserves pin 3 in registered mode and pin 23 in simple mode. Restore those pins as ordinary logic inputs. |
| `g20v8alcc`, `g20v8cplcc`, `g20v8aslcc`, `g20v8cpslcc` | Use the four-sided package drawing instead of the DIP style. |
| `g20v8aslcc`, `g20v8cpslcc` | Assign distinct NC line IDs 23–26 instead of repeating 25. Automatic GAL20V8 PLCC views likewise use IDs 25–28. |
| 750, all revisions and packages | Set each physical D/T record's feedback inversion to the inverse of output polarity. Q feeds the array before the programmable output inverter. The native reader applies the same rule to archival libraries. |
| ATF750C, all | Encode the existing `.tfb`, register-alias column and buried-D polarity repairs directly. Clear inactive pin configuration operands and the inconsistent pin-22 OE array annotation. |
| `v750c`, `v750cext`, `v750cextppk` | Canonical records match the corrected reference. |
| `v750cppk` | Use the base device's pin-16 D/T feedback columns and alias columns. |
| ATF750C PLCC variants | Apply DIP silicon behavior through the package map: normalize register feedback polarity, correct two reversed pairs in the base entry, and use the modeled kind for 30 clock-selector array records. |
| ATV750, both packages | Emit the existing buried-D polarity correction directly, clear inactive pin operands and generate the fuse plot from geometry. Use revision 3 for both packages (the PLCC catalog says 7). |
| ATV750B, both packages | Make `.tfb` a read-only feedback path: reading it cannot select T mode for a D register. Emit fixed positive polarity for buried D aliases. |
| `v750b` | Use column 55 for complemented pin-20 T feedback; the catalog repeats true column 54. |
| `v750blcc` | Use the shared DIP feedback behavior and the modeled kind for thirty clock-selector arrays. Primary aliases keep their raw-Q column pairs. |
| `g22v10`, `g22v10cp` | Canonical records match the reference. |
| `p16ra8` | Pin 1 is active-low register preload: use pin kind 17 and preload link function 25 instead of the alternate preset mapping. |
| `g22v10cplcc` | Enable power-down at fuse 5892, remove the reserved PD input's logic columns and clear unused NC function extensions. Generate shared reset/preset groups and accurate plot row labels from the base family. |
| Other modeled 22V10 interfaces | Use a common reset connection group and consistent revision markers. |
| `g22v10lcc`, `g22v10i` | Generate plot labels at the actual product-row boundaries for the first five outputs. |
| ATF2500C, all | Omit 24 unsupported buried combinational-assignment records, matching the native reader correction, including keeper variants. Retain the physical feedback bypass in the mux model. |
| ATF2500C, all | Order shared-preset records by macrocell. The reviewed records match as a multiset. |
| ATF2500C PLCC | Order four additional power-pin records by physical pin and use the four-sided package diagram style. |
| ATF2500C, all | Generate a compact fuse plot covering every address once; its grouping differs from the catalog plot. |
| ATV2500/2500B, both packages | Use the same preset-record ordering and compact plot as the C model. Inactive zero-width configuration addresses may differ; active selectors, initialization and connection records agree with the catalog. |
| ATV2500B, both packages | Omit the same 24 unsupported buried combinational-assignment records as the C model, matching the native reader. |
| `v2500lcc` | Emit the native buried-D polarity repair directly. Use revision 7, the four-sided drawing style and 96 compiler helper slots derived from 24 macrocells, instead of revision 8, style 2 and 30 slots. Retain all four extra package positions and 93 line slots. |
| `v2500blcc` | Sort the four extra power-pin records by physical pin and use the four-sided drawing style. |
| `p7c335` | Add the `.iockmux` view of pin 16, which the archival entry lacks for this one I/O macrocell. It programs fuse 17065, as `.ckmux` on that pin does. |

ATF750C power-down and keeper options do not alter register feedback paths.
The asserted power-down behavior is an assumption taken from sibling parts
(see [ATF750C EXT power-down](#atf750c-ext-power-down)).
The variant tests check that only their option bits differ for equivalent
designs. The ATF2500C user row retains its initialized-one behavior; it is
not exposed as the compiler's part-number signature. Undocumented compatibility
fuses keep explicit defaults without an inferred circuit function.

### Shared PAL feedback and control generation

The five PAL18G8/PAL20G10 interfaces, PAL26V12, PAL18N8 and PAL18P8/U8 emit
decoder controls alongside their unchanged library images. The generated cells
carry physical output and clock pins, data and enable products, selector
positions and encodings, feedback columns and feedback-source choices.
Register and mux objects determine those choices. G-series reconstruction
uses these product spans directly; 26V12 clock selection and hidden
feedback state no longer derive addresses from fixed configuration offsets.
N8 keeps the raw product observable independently of the output inverter
and enable. Generated data is used while loading; runtime state contains
only the resulting simulator signals, terms and connections.

PAL18U8 selects product or global-pin output enable from its generated
mux and resolves output mode and polarity without fixed configuration
banks in the C loader. PAL18P8 uses the same generated polarity path.

All nine archival interfaces remain admitted after the existing reader
repairs. Inactive PROM address metadata does not constrain PAL18P8/U8.
The N8 interface has no connection groups: its compiler line IDs
and ordering of distinct pin/extension views do not bind runtime signals.
Its signature therefore orders those views by physical pin and extension
and replaces compiler IDs with the pin number. Duplicate or changed views,
live columns, selectors and product geometry still fail admission. Other
interfaces retain reader order. Metadata-only custom libraries remain
accepted; a changed hardware contract requires rebuilding matching decoder
tables. `devdecode_pal_controls` checks paired generation, actual clock-pin
and feedback-column source changes, malformed models, archival libraries
and nearby structural mutations. Existing raw-map and state tests remain
independent geometry and behavior oracles.
### Library-driven decoder capabilities

The 22V10, 26CV12, 24V10, PAL18V8, PAL22RX8, fixed/polarity PAL and
single-product PLS models emit a 150-entry capability table. It replaces
handwritten name, package and
fuse-count lists for those interfaces. The same model supplies optional
signature boundaries, 22V10 CP pin/column coordinates and PAL19 input-storage
control pins. PAL22RX8 supplies the split-XOR and asynchronous-preset
capabilities; PLS103/162/163 supply their declared shared enable pins.
Opaque PAL18V8 signature storage remains mandatory.

Ordinary products, selectors, feedback and control links for these families
already come from `.dl`; they do not need a second hardware graph or a whole
image binding. Custom libraries may change those directly consumed fields.
Generated package/control metadata must still agree: an older ordinary CP
input role can be reserved only if its physical columns match the model.
`devdecode_generic` checks all entries, paired CP package remapping, custom
input-column behavior and the pre-existing catalog admission cases. This
refactor does not extend the scope of physical-device validation.

### Shared PAL XOR and asynchronous storage generation

The two PAL32VX10 and seven RA8/RA10 interfaces generate decoder controls
from their register, product, feedback and package objects. PAL32VX10
register aliases name their physical owner explicitly; the loader no
longer infers that ownership by searching column pairs. RA permanent
bypass detection reads the generated asynchronous reset and preset
products. Dynamic controls retain their existing register semantics.
The generated polarity selector chooses the bound output record, and
product spans and feedback pairs are checked during reconstruction.

All nine archival interfaces remain admitted after existing reader
repairs. Unconnected-pin compiler IDs and the inactive PROM address-width
byte are excluded from these PAL signatures. Only RA10 SLCC additionally
accepts its archival dedicated-input class 12 in place of class 22; its
register clocks are separate product terms, and both classes receive the
same native input levels. Every other field in each input record remains
checked. Changed pin roles, selectors, columns and control connections
are rejected. Loaded records themselves are not rewritten by this check.

`devdecode_pal_async` checks independent coordinates for every cell,
paired generation, complete feedback-bank and package-map changes,
invalid-source output preservation, load-only simulation, sequential
comparison, metadata compatibility and near-miss archival mutations.
Existing full-map, physical-feedback, preload, bypass and startup suites
remain the independent behavior oracles.

### Shared 750 and 2500 decoder generation

The twelve 750 and eight 2500 package/options interfaces now emit compact
decoder tables from the same validated hardware objects used to emit `.dl`.
The default build produces both artifacts in one compiler invocation; the
library images are unchanged. The generated tables supply product geometry,
routing masks, feedback columns, register types, global/product clock
selection, package pins and keeper/power-down encodings. Both JEDEC simulation
and equivalence use the same loader. This removes the separate C routing
tables without adding runtime Python or persistent decoder state.

Admission checks live library fields in reader order, including selector
operands and startup/preload attributes. It omits reviewed inactive operands,
unused width annotations and array pin annotations. Power/NC rows retain
their physical roles but need not retain compiler line IDs or ordering.
Shared preset rows may be reordered because their array/pin/function keys
are unique; regression tests check that premise. Read-only `.tfb` operands
are ignored, as is the duplicated complemented column in the unused T-view
of DIP `v750b` pin 20: its preceding D-view supplies the feedback binding.
No other live feedback-column changes are excluded.

Eighteen of the twenty archival interfaces are admitted after those rules
and existing reader repairs. Archival `v750cppk` and `v750clcc` are rejected
because their live feedback columns contain the reversals described above.
Their generated interfaces work normally. All eight 2500 archival variants
are admitted; both C keeper packages receive the same buried-function repair
as the other enhanced interfaces.
Metadata-only custom libraries remain accepted; a changed hardware contract
requires regenerating both the library and the decoder and rebuilding tools.

The ATF750C EXT control is DIP pin 4 or PLCC pin 5. Its option encoding and
low active level follow the
[ATF750C compiler release notes](https://www.mikrocontroller.net/attachment/596806/Release_Notes2.pdf#page=3).
The available description does not define asserted sleep/wake state changes;
JEDEC simulation and sequential equivalence assume the ATF16V8C/22V10C
behavior (see [ATF750C EXT power-down](#atf750c-ext-power-down)). An omitted
control is low, including exported JEDEC test vectors; the older ABS path has
no corresponding reserved pin symbol.
The ATF2500 registered routing table lists `00`, `10` and `11`, but no `01`
source ([device data sheet, page 10](https://ww1.microchip.com/downloads/en/DeviceDoc/doc0777.pdf#page=10)).
The generated decoder rejects that undefined encoding instead of assuming
a four-term source. Independent raw-fuse tests cover the admitted routes.

`devdecoders` checks paired generation, package/cell coordinates, legal input
and feedback changes reaching both artifacts, malformed model rejection and
output preservation on failure. It exercises default, standalone and archival
libraries, metadata-only edits and rejected live-geometry edits through both
consumers. Existing raw-JEDEC, D/T, feedback, clock and sequential suites remain
independent checks of the model and its generated representation.

### Shared GAL16V8 and GAL20V8 decoder generation

The 34 GAL16V8/GAL20V8 interfaces share 24 generated fixed-mode decoder
entries. Automatic interfaces resolve their registered, complex or simple
entry first. The model supplies mode and AC1 selections, polarity, product
geometry, product-disable bits, package column routing, clock/OE controls,
registered feedback inversion and CP pin reservation. Decoder tables reuse
identical cell and route arrays across package options. Default `.dl` images
remain unchanged.

All 24 fixed-mode archival interfaces remain accepted. Their compatibility
rules are separate from the ATF rules and preserve live columns and ordered
function choices. In simple mode, an exact input-write record for a routed
output pin can be represented by its feedback record: the pin selector is a
compiler write, unused by JEDEC simulation, and a simple-mode output always
drives its pad. The selector must have value 1, width 1 and the modeled AC1
address. Exact duplicate input/feedback records collapse to one view; no
other record is removed. NC line IDs are unused by the decoder.

The DIP `g20v8cpms` and `g20v8cps` archival interfaces reserve pin 3 or pin 23
instead of pin 4. The existing simulator repair is retained, with restored
input columns taken from the generated mode routing. Both the misplaced
reserved record and the ordinary pin-4 record must match before repair.
Other pin, selector, connection or geometry changes fail admission. The
canonical files already describe the correct reservation.

`devdecode_v8` checks independently specified mode/package coordinates,
input-column and package-map mutations affecting both generated artifacts,
malformed repair candidates, archive/custom-library admission, registered
feedback with OE disabled, CP behavior and alternating sequential model
contexts. Existing compiler, complete fuse-map and raw-JEDEC regressions
continue to check all three modes. Explicitly forcing a different fixed
mode now fails before producing vectors, instead of reporting misleading
results after a mode warning.

### Shared GAL20XV10 decoder generation

Four generated fixed-view descriptors serve the six GAL20XV10 interfaces.
The compiler evaluates the model's split-XOR and polarity/sum expressions
into product slices, retaining the split boundary and selector encodings.
Nested feedback muxes supply the selected package's array columns, including
the outer clock/disable replacements in input mode. The decoder consumes
these products, selectors and routes for array selection, output/register
selection, feedback inversion and global output-enable terms. Array labels
remain compiler annotations; live function endpoints identify their cells.

Both fixed views in both packages accept the installed and archival
libraries after the existing reader polarity correction. Automatic views
resolve the matching fixed interface first. Live routing, split boundaries,
selectors, clock links and product geometry must match; changed annotations
alone remain accepted. Both full 1671-fuse maps and maps ending after the
1630 routing fuse remain supported. The complete default library is
unchanged.

`devdecode_xv` checks independent coordinates, all public and archival
views, renamed interfaces, malformed live bindings, and a valid package-map
change that moves the declared clock in both decoder data and DL links.
The independent raw-map and power-up suites retain their complete XOR/sum,
output/feedback, register-preload and signature-truncation checks.

### Shared PLC decoder generation

The six PLC16V8/PLC20V8 interfaces and three PLC18V8Z interfaces generate
six fixed-mode decoder entries from the same validated objects as their
DL records. The decoder uses the declared pin columns, four cell-mode
encodings, polarity selectors, sum/OE products, global clock/OE selection,
and register-feedback polarity. PLC18V8Z reset and preset addresses come
from its register product objects. These values replace the independent C
geometry, mode offsets and feedback routing. Legacy execution arrays and
connections are allocated from the selected products.

All nine public interfaces accept the installed and archival libraries.
Automatic views select their fixed compiler interface before admission.
The PLC18 automatic/combinational archive omits register-reset/polarity
attributes that the complete JEDEC execution view has always supplied;
the exact zero pair is normalized to that execution convention. The
combinational archive also retains redundant OE compiler writes to each
cell-mode bit, with the second cell naming its adjacent bit. Only those
exact writes are omitted for comparison; the real OE product geometry,
cell selectors and links remain checked. Metadata changes do not bypass
live structural admission.

`devdecode_plc` checks independent numeric geometry and encodings, legal
literal permutations that change both lowerings and the emitted fuse map,
all public library variants, renamed compatible interfaces, and negative
geometry/selector/link cases. The existing independent PLC16/20/18 raw-map,
register-preload, sequential-equivalence, startup, I/O and feedback suites
retain their expected traces. All default library images remain unchanged.

### Shared VP8 and PALCE16V8HD decoder generation

The 12 VP8 and eight HD interfaces add 15 fixed-mode entries to the shared
V8 decoder. Their validated models supply mode-dependent physical routes,
product-disable positions, buffer selectors and D/T selections. HD latch
objects also supply bypass selectors, gate pins and transparency levels.
The native loader uses these values when selecting cell functions, building
buffer terms, binding stored inputs and identifying sequential control pins.
No descriptor pointer is added to persistent simulation state.

VP8 source descriptions now state that complex mode ignores AC1 and name
the two center cells whose simple-input encoding remains unresolved. These
rules replace fixed C fuse offsets without changing accepted fuse maps.
The complete default DL library remains byte-for-byte unchanged.

All nine fixed VP8 archival interfaces remain accepted. `g20vp8ms` uses
the same ordered connection groups numbered from one instead of zero;
the loader recognizes that exact 34-record group sequence before shifting
it. Group equality and every endpoint remain checked. A nonuniform change
fails admission. No general connection sorting or exclusion is applied.

The registered DIP HD archive (`g16v8hms`) also remains accepted. Five older
HD views fail admission because their latch wiring differs from the model:

| Interface | Live difference |
|---|---|
| `g16v8hma` | Stale latch-enable/input lines; missing clock/OE latch endpoints. |
| `g16v8hs` | The latch-enable link names the registered-mode line rather than the simple-mode line. |
| `g16v8hmslcc` | Eight missing output-latch endpoints and a different registered I/O-feedback kind. |
| `g16v8hmalcc` | Stale latch-enable/input lines and eight missing latch endpoints. |
| `g16v8hslcc` | Stale latch-enable/input lines and 14 missing latch endpoints. |

The two DIP combinational archives also retain an inactive register-reset
attribute. These records stay available in the archival catalogs, while all
six corrected fixed views and both automatic views are supported by the
installed hardware library. Missing live latch bindings are not normalized
as metadata.

`devdecode_buffered` checks independent numeric cell and latch coordinates,
package-map changes reflected in both DL connections and C latch gates,
canonical/default/archive admission, renamed interfaces, inactive metadata,
and malformed live selectors or endpoints. Existing raw-JEDEC suites cover
every cell, buffer state, mode, D/T choice and latch route, including mixed
saved sequential contexts and unknown-control behavior.

The GAL20VP8 PLCC package mapping follows the manufacturer's
[GAL20VP8 data sheet](https://www.latticesemi.com/api/document/download?id=116),
pages 1, 5, 7 and 9. `gal20vp8_pins` compares every generated record with
its reviewed archival transformation, checks reader idempotence, and
compares DIP/PLCC fuse maps for every dedicated input and output across
all three modes and automatic selection. ABS vectors and incorrect
expectations check both the installed and archival libraries; fuse plots
must identify the physical PLCC output pins.

GAL16VP8 and GAL20VP8 output buffers follow AC2 as specified in the
[Lattice GAL16VP8](https://www.latticesemi.com/api/document/download?id=109)
and [GAL20VP8](https://www.latticesemi.com/api/document/download?id=116)
data sheets, pages 4, 6 and 8. In ABS simulation, `q.tec='b'0` releases a
high output and `q.tec='b'1` drives it. A released combinational pad reads
an explicitly supplied external level; register feedback remains available
with its output disabled. `csim_vp8_buffers` covers both buffer settings,
both declared pin polarities, every output, all modes and automatic mode
selection, including compiler fuse values and incorrect-vector rejection.

PAL20RP hardware models cover all fourteen ordinary and enhanced DIP/LCC
interfaces. The ordinary eight-output plane has 64 rows of 40 columns;
each combinational output uses one of its eight rows for enable. The
enhanced ten-output plane provides eight data terms per output plus one
enable row for each combinational cell. Its polarity XOR precedes D and
raw Q resets low, so the Q-bar output starts high for either polarity
selection. Ordinary registers retain unknown startup and post-register
polarity. All polarity fuses and feedback paths are explicit in the model.
`devpal20rp` checks exact record deltas, selector ownership, 608 independently
predicted compiled maps, all plot bits, full-capacity sums and overflow
rejection. The existing PAL20RP suites cover every data/OE row, input literal,
polarity selection, physical feedback endpoint, startup and sequential
comparison through the generated and archival library paths.

PAL19 models describe the 64 by 38 array, eight output macrocells,
eleven input-storage bypass selectors and separate input/output clocks.
The R input registers capture on a rising edge; the T latches are
transparent with low enable. Input storage and output registers retain
unknown startup. DIP24 and LCC28 share the silicon description and map all
clock, enable, power and storage endpoints through the package wiring.
`devpal19` audits every normalized record and checks 720 independently
predicted compiled maps, all plotted fuse bits, selector ownership,
full-capacity sums and overflow rejection. The existing `csim_pal19`,
`csim_pal19_latches` and `csim_pal19_connections` suites exercise independent
maps, every data and OE row, stored/bypassed inputs, pad/register feedback,
unknown state, latch transparency, physical clock endpoints and sequential
comparisons through both library paths.

The simple PAL models follow the input and sum connections in the
[MMI PAL Handbook](https://bitsavers.trailing-edge.com/components/mmi/_dataBooks/1981_MMI_PAL_Handbook_2ed.pdf),
logic diagrams on printed pages 2-8 through 2-11. Their sixteen populated
rows use 20, 24, 28 or 32 input columns, giving 320, 384, 448 or 512 JEDEC
fuses. The 12-input parts allocate four terms to each outside output and
two to each inner output. The other parts allocate two, four or eight
terms per output. Active-high and active-low variants share the routing.

`devpal_simple` audits every record against the archival descriptions with
only the reviewed changes above. It checks all input literals and outputs
in 208 compiled designs, compares their fuse maps with catalog compilation,
and runs expected ABS and JEDEC vectors. Another 128 independently written
maps exercise every product row. Full-capacity sums, overflow rejection,
constant outputs, complete fuse-plot contents, unnamed-map rejection and
equivalence/counterexample checks cover the fixed-polarity decoder. A
JEDEC heading or explicit device name is required because L/H polarity
is not stored in the fuse map. The decoder shares the existing simulation
and equivalence engines; no physical programming claim is made.

The fixed PAL family adds 47 interfaces: PAL16L8/R4/R6/R8 in DIP20 and
ALCC28, PAL16H8/HD8/LD8 in DIP20, and PAL18L4/PAL20L2/PAL20L10/PAL20L8/R4/R6/R8
in DIP24, LCC28 and MLCC28, plus PAL24L10/R4/R8/R10 in DIP28.
PAL6L16/PAL8L14 add DIP24 decoders, PAL12L10 adds DIP24, LCC28 and MLCC28,
and PAL14L8/PAL16L6 add DIP24, LCC28 and MLCC28 packages.
The L8/R4/R6/R8 devices have 64 product rows. Combinational cells assign one row to OE
and seven to data; registered cells assign eight to data and use the common
rising clock and active-low enable. Registered feedback is Q-bar, while
combinational feedback reads the physical pad. The ALCC map includes its
additional ground and supply pins. The published geometry is independently
encoded in `csim_fixed_pal`; `devpal_fixed` uses that geometry to check all
columns, physical output rows and package mappings against the new models.

Deliberate fixed-PAL differences are limited to revision 1, initial term
capacity 64, array capacity derived from the used product resources, input
line IDs assigned in physical pin order, global control links pointing to
those actual lines, and generated fuse-plot programs. The existing MLCC
ground correction remains in effect. PAL16R4 ALCC pin 10 is classified as
combinational feedback instead of register feedback: its cell has a
product OE and seven data terms, and the pin can serve as a plain input.
Node identities remain stable except for the reviewed PAL20L2 MLCC pin
21-to-22 correction. That exact endpoint has an explicit metadata identity
alias; a sentinel test checks preservation of its archival byte 26. The original catalog descriptions remain unchanged.

The smaller wide parts share the same always-driven sum template.
PAL6L16 and PAL8L14 give each output one product; their arrays have 12
and 16 columns and 16 and 14 rows. PAL12L10 gives each of its ten outputs
two products. PAL14L8 assigns four products to the end outputs and two
to the six middle outputs; PAL16L6 assigns four to the outer four outputs
and two to the middle pair. Both have 20 rows, with 28 and 32 columns.
The numbered drawings in the [AMD 1988 PAL Device Data Book](https://bitsavers.org/components/amd/_dataBooks/1988_AMD_PAL_Device_Data_Book.pdf#page=615),
pages 5-145/146 and 5-152 through 5-154, supply their input pairs and
output order. Dense fuse addresses omit unused columns and rows.

PAL8L14's generated product-row count is 14 instead of the archival 16.
This field sizes JEDEC row tracking and supplies the displayed term count;
all 14 physical rows are retained. PAL12L10 MLCC already names ground 15,
so its power attributes do not change. These eleven interfaces have no
registers, enables, feedback paths or configuration fuses. Their raw-record
audit permits only revision 1, exact row allocations, the existing MLCC
ground correction, sorted input IDs, zero inactive PROM width, removal of
the empty fitter record, and regenerated plots. Compatibility bytes remain
attached by node identity. PAL14L8 LCC/MLCC formerly reused line 18 for
two unconnected pins; generated physical-order IDs are unique. PAL12L10
LCC uses output 18 for its ninth sum and keeps pin 16 as an input. A
metadata identity alias applies only to that named package and exact
480-fuse, 24-column, two-term endpoint. Its archival compatibility byte
is retained; mismatched geometry or input wiring is rejected.

Wide fixed sums use 20 rows for PAL18L4 (six, four, four and six terms),
16 for PAL20L2 (eight terms each), and 40 for PAL20L10 (one OE and three
data terms per cell). Always-enabled sums emit no OE resources. Allocation
counts follow these rows; PAL18L4 LCC input capacity includes its four
unconnected pins. PAL20L10 MLCC ground is pin 15 in both its header and
pin table, replacing the conflicting pin-14 ground records. Pin 14 remains
a dedicated input. Package and row maps are independently checked by the
6,304 `csim_pal_wide` simulation/equivalence cases.

PAL24 uses the same row, feedback and package validation with 80 rows of
48 columns and ten cells. Its D registers reset raw Q low; output inversion
therefore produces high startup levels. The lowering keeps its distinct
compiler resource convention: L10 arrays begin at zero, and registered
functions are direct default equation targets. Resource IDs stay compatible
with the archival metadata. PAL24R4/R8 array and input-line capacities are
recomputed from the generated records, correcting their interchanged
values; the unused all-zero final PAL24R8 connection slot is omitted.
The reviewed PAL24L10/R10 power-pin correction remains in effect.
`csim_pal24` independently exercises startup, all rows and columns, feedback,
compiled polarities and sequential comparisons.

PAL16LD8/HD8 continuously drive all eight outputs and assign all eight rows
per cell to data. Six outputs feed their pad level back to the array; these
dedicated feedback pins retain their compiler role and cannot be declared
as primary inputs. No clock, register or OE resources are emitted. The two
polarities share one family, and `csim_dedicated_pal` independently checks
every data row, input literal, output feedback path and declared polarity.

`devpal_fixed` audits every remaining record byte, reads every installed
entry through the native reader, and checks 1,192 independently predicted
compiled fuse maps against archival compilation. Its plot checks cover every
physical row address, fuse bit and cell label. Full-capacity designs and one-term
overflows test the generated allocation counts. The existing 7,900 fixed-PAL checks
exercise hand-written maps, every product row and literal polarity, pad and
register feedback, global controls, all cells' compiled ABS/JEDEC behavior,
and equivalence results. The pin-10 role correction has an additional CUPL
input-use regression. These are software checks, not hardware programming
validation.

The programmable-polarity `p10p8`, `p12p6`, `p14p4` and `p16p2` interfaces
share these pin maps and product allocations. The
[MMI LSI Databook](https://bitsavers.trailing-edge.com/components/mmi/_dataBooks/1985_MMI_LSI_Databook_6ed.pdf),
printed pages 15-9 and 15-10, describes their independent output-polarity
selection and absence of feedback. The retained catalog encoding appends
one bit per output, with one selecting positive polarity. The hardware
models declare this selector explicitly. `devpal_polarity` checks every
remaining record against the catalogs, all fuse ownership, 208 independently
predicted compiled maps, ABS/JEDEC vectors, all printed fuse bits, full-capacity
sums and overflow rejection. The `v` views
have 32 product rows and three bits per output: fixed mode bits `1,0`, then
the polarity selector. Only that catalog mode is decoded; undocumented
mode encodings are rejected. Data-plane initialization remains writable.
`csim_pal_polarity` exercises every row and input literal, all polarity
combinations, compiled ABS/JEDEC behavior, constants, mode rejection and
equivalence counterexamples. These checks establish consistency with the
catalog encoding; they are not physical programming validation.

The larger PAL12P10, PAL14P8, PAL16P6, PAL18P4 and PAL20P2 descriptions
share DIP24 and LCC28 package maps. Their dedicated sums and pin maps follow the same
MMI databook, printed pages 15-11 and 15-12. Rows occupy the packed AND
plane, followed by one polarity bit per output. Lattice's PALTOGAL 3.12
conversion preserves those bits and their output order in GAL20V8 maps;
zero selects an inverted sum and one selects a noninverted sum. This
programming-format check covers zero, all-one and individual selector
masks. PAL12P10 uses the same family backend, with its complete map and
package validation described under PAL12P10 dedicated sums below.

`devpal_large_p` audits every raw record byte after exact compatibility
metadata transfer. It checks complete fuse ownership, package wiring,
independently predicted literal maps for all ten packages, full-capacity sums, overflow
rejection and every plotted address, label and bit. Both library paths
produce the same compiled maps and ABS/JEDEC behavior. For PAL18P4,
expansion binds the first positive view, whose activity marker is already
set. Later negative-view marker consumers index feedback or paired
extensions, neither of which these dedicated outputs provide. Both
DeMorgan paths and rejected feedback uses verify this narrow normalization.
`csim_pal_large_p` checks hand-written maps, every row and input literal,
all selector combinations, constant sums and equivalence counterexamples.
These are software and programming-format checks, not silicon validation.

The GAL16V8 model covers the base, A, C and CP interfaces.
Its three operating modes follow the register, output-enable and feedback
paths in [ATF16V8B data sheet 0364K](https://ww1.microchip.com/downloads/en/DeviceDoc/Atmel-0364-PLD-ATF16V8B-8BQ-8BQL-Datasheet.pdf),
section 10. Registers reset low before the inverting pad driver, so their
physical outputs start high. The existing GAL16V8 fuse coordinates are
retained, including the 64-bit signature and product-disable positions.
The simple-mode feedback correction changes exactly one AC1 bit for each
affected output in the regression cases; the array and polarity bits match.
The GAL20V8 model uses the same macrocell lowering with a 40-column array,
four additional column pairs across its input routes, and its own fuse
coordinates. The [ATF20V8C data sheet 0408H](https://datasheets.pl/elementy_czynne/IC/ATF/ATF20V8C.pdf),
page 1, specifies power-down on DIP pin 4 and PLCC pin 5. All CP descriptions
reserve that input and emit the extra option fuse; other logic inputs remain
available.

V8 CP fuse maps have 2195 or 2707 bits. `csim -f` reads their extra option bit:
one reserves the power-down input, while zero leaves it available for logic.
The decoder also corrects the two catalog pin reservations listed above in
its private library image. An active product referencing a reserved
power-down literal is rejected; disabled products are ignored.

Power-down follows [ATF16V8C data sheet 0425I](https://ww1.microchip.com/downloads/en/DeviceDoc/Atmel-0425-PLD-ATF16V8C-Datasheet.pdf),
section 3.7: a high control holds logic, registers and buffered outputs,
including high impedance. Clock transitions while asleep are ignored.
On waking, the current inputs reach the logic; a clock now high after its
last active low level produces an edge. Timing constraints and electrical
pin keepers are outside the functional model.

Use physical alias `P4` (DIP) or `P5` (PLCC) in JEDEC simulation vectors.
An omitted control defaults low. A high control in the first vector has no
sampled output to hold and produces unknown outputs. An unknown control
makes the held state unknown. Power-down regressions use JEDEC vectors;
the reserved input cannot be declared as an ordinary CUPL logic pin.

Power-down adds storage even to combinational designs, so `jedcompare`
requires `--sequential`. For V8 maps, unconstrained initial inputs include
power-down high before any active vector; that case returns an indeterminate result
rather than an equivalence proof. The sequential API can retain and restore
power-down states after an initial awake transition.

The 22V10 CP interfaces inherit the same arrays, registers and package map
as standard 22V10, adding a `power_down` selector at fuse 5892. The
[ATF22V10C data sheet](https://www.microchip.com/content/dam/mchp/documents/OTH/ProductDocuments/DataSheets/doc0735.pdf),
sections 9 and 10, specifies the control pin and 5893-fuse map. The DIP
catalog emits the enabling bit; the PLCC catalog omits it. Both generated
interfaces enable it. With that bit clear, JEDEC decoding selects the normal
22V10 input view, including when an archival CP entry lacks its initializer.
The 22V10 geometry reserves columns 12/13 for the disabled PD logic input.

`dev22v10_power` audits every changed record byte and the emitted plot labels.
It compares 80 macrocell designs with the catalogs, checks awake ABS behavior,
and verifies held data, output enables, clocks, reset and preset with JEDEC
vectors. Eight handwritten maps check the physical fuse coordinates. Cleared
option bits restore ordinary pin-4/pin-5 input behavior. Sequential checks
prove matching maps, reject opposite output polarity, and retain independent
saved model states. Power-down stimulation uses JEDEC physical pin names;
the reserved control has no ordinary source symbol in ABS files.

### ATF750C EXT power-down

The `v750cext`, `v750cextppk`, `v750cextlcc` and `v750cextppklcc`
interfaces set fuse 14499, which reserves DIP pin 4 (PLCC pin 5) as a
pin-controlled power-down input. The ATF750C data sheet (0776L) does not
describe this option. The
[WinCUPL 5.216 release notes](https://www.mikrocontroller.net/attachment/596806/Release_Notes2.pdf#page=3)
list `v750cext` as "pin-controlled power down" on the same pins, together
with, and worded like, the ATF16V8C/20V8C/22V10C power-down types.

**Assumption:** the ATF750C EXT power-down behaves like that of its
siblings. JEDEC simulation and sequential comparison therefore apply the
CP model above, from ATF16V8C data sheet 0425I, section 3.7: a high control
holds outputs, output enables (including high impedance) and the state of
both registers of every macrocell. Inputs, clocks and asynchronous resets
are ignored while asleep. On waking, the current inputs reach the logic,
and a clock now high after its last active low level produces an edge.
The same rules apply as for the CP interfaces: an omitted control defaults
low, a high control in the first vector produces unknown outputs, and an
unknown or high-impedance control makes the held state unknown. The model
has not been confirmed on ATF750C hardware; timing and keeper behavior while
asleep are outside it.

With the option bit clear (`v750c`, `v750cppk` and their PLCC packages),
the pad remains an ordinary logic input. An active product that uses the
reserved control as logic is rejected. `csim_750_power` checks held
outputs, registers, enables and ignored clocks and resets with JEDEC
vectors for all four interfaces, together with unknown controls,
polarity aliases and sequential comparison.

## Validation

The PALCE16V8HD JEDEC decoder uses the selected mode's pin columns and
product-term arrays. SL0 selects register bypass independently of SL5's
D/T choice; SL2/SL3 select the input paths and SL4 the output buffers.
One-bit buffer descriptors become constant simulation terms. The same
buffer model also handles `.tec` in compiled ABS designs.

Transparent input and feedback latches settle before clock capture and
between combinational stages. Register feedback samples the internal
inverted register output before OE and the buffer; combinational feedback
samples the physical pad. A released pad requires an explicit external
drive to have a known feedback value. The published reset guarantee covers
output flip-flops; the simulator conservatively starts input and feedback
latches unknown. Unknown LE merges capture and hold outcomes.

`csim_v8h_jed` constructs independent 2226-fuse maps for both packages,
every macrocell, all three modes, both polarities, D/T selection, every
SL2/SL3 input path, product-term disable and open-drain outputs. It checks
transparent latch chains, clock capture, disabled register feedback,
external pad drive, invalid mode/package maps and equivalence results.
`csim_v8h_latch` runs its compiler-generated traces through both ABS and
JEDEC simulation, with deliberately wrong expectations as negative controls.

The `g16v8hmslcc` reader replaces an unknown power-up state with the low
register reset specified for PALCE16V8HD in the AMD PAL Device Handbook,
page 2-143. `csim_v8h_reset` checks all eight D/T registers in both packages
and output polarities in ABS and JEDEC modes before any clock edge, including
output-disable and re-enable transitions. The archival PLCC attribute remains
unchanged.

`devcatalog_sources` compiles all 836 descriptions and the combined 787-entry
catalog without reference binaries. `devdecompile` decompiles the compiled
catalogs and reproduces all 810 first-occurrence descriptions byte for byte.
Independent mutation checks cover all 19 formerly excluded byte offsets in
both comparison directions, including compatibility differences and
reserved-byte failures. `devcatalog_libraries` compares the entries of the two
complete catalogs against optional reference libraries through every record
byte and the native C reader, then checks clock-selection fuses and fitter input output.
The combined archival catalog is also compared with a library built by the
native merger. `devdefault` checks all 453 native/PROM descriptions against
their family models and compatibility values against their catalogs. Fitter
coverage compares all 334 contracts byte for byte. Complete registration,
lookup order and default selection cover all 787 entries without archival
fallback. Tests reject missing or malformed registrations and verify that a
family-source edit changes the default image. Native graph regressions audit
all 99 complete images and compare compiler output through standalone,
default and archival libraries. Per-family tests also check ABS vectors and
JEDEC vectors where a decoder is implemented; catalog coverage alone does
not extend simulation support.

`devsequence` checks generic state-machine declarations against explicit
register-type declarations, registered `OUT` clauses, and expected simulation
vectors. It exercises both source catalogs and its 48 registered-device
interfaces without requiring reference binaries.

Family tests check complete fuse ownership, selector encodings, package
maps, reader stability, emitted JEDEC maps and expected ABS/JEDEC simulation
vectors. They cover the original 111 GAL16V8 designs, all 34 standard V8
interfaces,
160 ATF750C package pairs, 250 22V10 designs and 576 ATF2500C designs, plus
independent handwritten maps. These are software checks, not physical
programming measurements.

`devatfrevisions` checks all eight original/B package interfaces. It compares
1,632 native compilation cases with archival JEDEC maps and checks expected
ABS and JEDEC vectors for every macrocell, both polarities, D/T types where
available, clock choices, both register aliases, reset, preset and output
enable. Separate 750B tests cover complemented feedback at positive output
polarity, JEDEC `.tfb` reads and primary aliases with both output polarities.
The test audits every changed record byte, rejects invalid fixed-register
and inheritance descriptions,
checks reader stability and verifies fuse-plot coverage.

`csim_750_feedback` checks direct and complemented register feedback,
raw-Q aliases, JEDEC `.dfb`/`.tfb` reads and clocked feedback loops at both
output polarities. It covers
all original/B/C interfaces and macrocells with expected ABS/JEDEC vectors,
explicit fuse-column checks and independent handwritten maps. Output-enable
changes cannot alter register feedback. The decoder resolves a primary alias
to the same Q state without replacing that state's array-column mapping.
The `.tfb` programming checks separately verify that a read leaves the D/T
fuse unchanged.

`devgal16v8` checks automatic mode selection, both polarities on every
output, global and product output enables, registered feedback while the
pad is disabled, every available pad feedback path, and simple-mode inputs.
It checks signature placement and mode fuses, rejects unavailable feedback
paths and malformed models, and requires wrong expectations to fail in ABS
and JEDEC simulation. The six catalog simple-mode feedback cases retain
their known failing JEDEC result as a negative control; the generated maps
must pass and differ only in the affected AC1 bit.

`devv8` compares every record byte under the rules above, validates complete
fuse ownership, and rejects malformed package maps, mode choices and option
encodings. Native cases exercise every output polarity and mode, pad inputs
and feedback, automatic selection preferences, reserved power-down pins,
signatures, and all fuse-plot rows and package labels. Wrong expectations
must fail. Catalog comparisons permit only the documented AC1 correction
in emitted maps; corrected power-down inputs are tested separately.

`csim_v8_power` checks all 12 CP interfaces in each supported mode and both
output polarities. It covers data and enable retention, sleeping clock
pulses, wake-up edges, high-impedance outputs, unknown controls, anonymous
JEDEC maps, cleared options and invalid power-down literals. Independent
expected traces and deliberately wrong expectations test the simulation;
interleaved sequential models test state restoration after awake inputs.

`csim_v8h_latch` checks 240 traces in ABS and JEDEC modes for `.lq` and `.iol`
across the DIP24 and PLCC28 interfaces, all fixed modes, available input
paths and both output polarities. Each trace checks transparent capture,
held data and a deliberately wrong expectation. Latches update even when
the selected output mode has no registers. Their shared enable uses the
physical LE pin (4 in DIP24, 5 in PLCC28), including when that pin also
has a latched input alias. This resolves missing or mismatched catalog
connection rows without altering the archival descriptions.
The JEDEC and open-drain simulation checks are covered separately by
`csim_v8h_jed`, including independent maps and external pad drive.

`devpalce16v8hd` compares every generated record against the archival entry
using the specific rules above, checks complete fuse ownership and rejects
invalid bank, selector, package and array definitions. Native cases compare
catalog and family fuse maps for both packages, every output polarity,
fixed and automatic modes, D/T registers, pad inputs, latch and feedback
routes, and both output-buffer encodings. ABS traces use independent
expected values and deliberately wrong controls. The native plot interpreter
must print all 64 rows with the emitted bits, every selector address/value,
and all eight physical output labels. Unsupported feedback paths must fail
compilation. Open-drain checks cover fuse emission only.

```sh
cmake --build build
ctest --test-dir build --output-on-failure
```

Reference comparisons skip when reference data is absent. Configure with
`-DFUSECRAFT_REQUIRE_TEST_DATA=ON` to require that additional data.

## Retained field consumers

Offsets are decimal and relative to each record. The schemas live in
`tools/devlang/catalog.py`; reserved regions and compatibility fields are
listed in `tools/devlang/audit.py`.
These names describe the interface consumed by the native compiler and
simulator, not necessarily a physical silicon property.

### Attributes, section 3, 152 bytes

| Bytes | Retained field | Consumer and established interpretation |
| --- | --- | --- |
| 0–1 | `compiler.revision` | `expand_load_device()` rejects zero support; `banner_lines()` prints the revision |
| 2 | `power.ground` | `src/cupl/netlist.c` uses the ground pin in generated device netlists |
| 3 | `power.supply` | `src/cupl/netlist.c` uses the supply pin in generated device netlists |
| 8 | `package.pins` | Symbol bounds in expansion, fuse mapper, package diagrams and simulator |
| 9 | `prom.address_bits` | `src/cupl/prom.c:build_prom_map()` uses PROM address width |
| 10 | `prom.data_width` | `build_prom_map()` computes data width modulo 17 |
| 11 | `package.drawing_style` | `src/cupl/doc.c:write_chip_diagram()` selects DIP versus LCC drawing |
| 12–13 | `package.internal_nodes` | Expansion and netlists size the additional node namespace |
| 14 | `compiler.extra_nodes_a` | `expand_load_device()` adds this count to the internal-node limit |
| 15 | `compiler.extra_nodes_b` | Same allocation path |
| 16 | `compiler.extra_nodes_c` | Same allocation path |
| 17 | `compiler.family` | Compiler/simulator family dispatch; numeric modes without established names remain numeric |
| 18 | `fitter.input_format` | `src/cupl/fusemap.c` selects native mapping or fitter input; simulator also checks supported classes |
| 19 | `fuses.default` | `src/cupl/jedec.c` initializes/compacts fuse data against this default |
| 21–24 | `fuses.count` | Fuse-buffer size and output boundaries; `src/sim/jedload.c` checks the JEDEC size |
| 25–26 | `compiler.register_resources` | MAX expander allocation in `src/cupl/fusemap.c`; simulator tests register availability |
| 27 | `compiler.clocked_resources` | `src/sim/core.c:init_levels()` selects register initialization behavior |
| 28 | `compiler.default_extension` | `src/cupl/expand_device.c:mark_usage()` activates the default function |
| 29–30 | `compiler.product_rows` | PROM word count and product-term resources; interpretation is family dependent |
| 37–38 | `compiler.initial_term_capacity` | `src/cupl/expand_frame.c` sizes initial term frames; not a uniform physical limit |
| 39–40 | `compiler.array_slots` | Expansion bitmaps, fuse mapper OR-array table and simulator term table |
| 41–42 | `compiler.input_line_slots` | `expand_alloc_usage_maps()` allocates line ownership |
| 43 | `compiler.download` | `src/cupl/fusemap.c` selects JEDEC/hex/HL output |
| 44–45 | `compiler.extra_symbols` | `add_linked_functions()` sizes generated default/control symbols |
| 46 | `simulation.output_enable_mode` | `src/sim/eval.c` combines output-enable conditions |
| 47 | `simulation.output_polarity_mode` | `src/sim/eval.c` and `src/sim/core.c` select output/register polarity behavior |
| 48 | `simulation.internal_polarity_mode` | `src/sim/eval.c` and compiler polarity handling select internal-feedback conventions |
| 49 | `simulation.power_up` | `src/sim/core.c:init_levels()` selects unknown/low/high initial register state |
| 51 | `sequence.next_function` | Declared as `ARCH_SEQ_NEXT_1` in `src/cupl/parse_int.h`; primary next-state function descriptor, retained even though the parser currently uses byte 54 for both next-state and registered-output expansion |
| 52 | `sequence.next_alternate` | Declared as `ARCH_SEQ_NEXT_2`; alternate next-state function descriptor, with the same consumer limitation as byte 51 |
| 53 | `sequence.next_count` | `src/cupl/parse_sequence.c:act_sequence_begin()` sets the number of next-state equations; zero rejects generic `SEQUENCE` |
| 54 | `sequence.input_function` | `act_sequence_begin()` resolves the primary register-input extension used by `make_next_statement()` and `make_output_statement()` |
| 55 | `sequence.input_alternate` | Same path resolves the second register-input extension, used when the count selects two equations, such as `.s`/`.r` or `.j`/`.k` |
| 56 | `sequence.input_count` | `act_sequence_begin()` sets the number of registered-output equations; zero rejects generic `SEQUENCE` |
| 61 | `signature.bits` | JEDEC writer/loader signature length |
| 62–65 | `signature.first_fuse` | JEDEC writer/loader signature position |
| 66 | `simulation.preload_polarity` | `src/sim/core.c` determines preload polarity |
| 67–79 | `fitter.name` | `src/cupl/fusemap.c` constructs the external fitter invocation |
| 80–111 | `fitter.arguments` | Same invocation path; a separate string from PLA options |
| 112–131 | `fitter.pla_options` | `src/cupl/pla.c:select_keywords()` and TT2 output consume option characters |
| 132–151 | `fitter.part` | External fitter input/invocation uses the part name |

Some simulator paths read a 16-bit quantity starting at attribute byte 8;
the catalog retains both bytes 8 and 9. The profile does not reinterpret or
repair that historical overlap.

The next-state and input triples (51–53 and 54–56) agree in all 836 source
entries. They remain separate fields rather than treating that observation
as a format requirement. For example, D-register entries normally specify
`d, none, 1`, SR entries specify `s, r, 2`, and JK entries specify `j, k, 2`.
ATF2500C retains `d, ce, 1`, including its unused alternate descriptor.
Explicit `SEQUENCED`, `SEQUENCERS`, `SEQUENCEJK` and `SEQUENCET` select their
own input functions; testing only those statements cannot validate these
device defaults.

### Pin functions, section 6, 16 bytes

The layouts are named in `src/cupl/expand_int.h` and
`src/cupl/fusemap.h`. Expansion binds the pin/function rows; the fuse mapper
and JEDEC simulator resolve their input columns and configuration fuses.

| Bytes | Field | Consumer and established interpretation |
| --- | --- | --- |
| 0–1 | `line` | Expansion associates a row with its input line; connection searches match it |
| 2–3 | `pin` | Expansion and simulation bind a physical pin or internal node |
| 4 | `function` | CUPL extension for this feedback/input function |
| 5 | `compiler_type` | Compiler/simulator pin kind, including supply, clock, input, output and feedback |
| 6 | `variant` | `find_pin_function()` / `find_pin_variant()` choose mode-specific input rows |
| 7 | `true_column` | Fuse mapper and `src/sim/jedload.c` locate the true product-term input |
| 8 | `complement_column` | Same paths locate the complementary input |
| 10 | `config_value` | `src/cupl/jedec.c` emits pin configuration bits |
| 11 | `config_bits` | Width/enabling of that configuration write |
| 12–15 | `config_first_fuse` | First fuse of that configuration write |

For fixed PALs, the selected node function determines whether feedback is
combinational or registered. The `p16r4alcc` pin 10 record retains the
`register_feedback` compiler kind, but its node describes a combinational
I/O. The JEDEC decoder retains that record as a pad input, including when
the output is disabled or the pin is used only as an input.

### Node functions, section 7, 39 bytes

| Bytes | Field | Consumer and established interpretation |
| --- | --- | --- |
| 0–1 | `array` | Expansion/fuse mapper associate a function with a term array |
| 2–3 | `pin` | Physical pin or internal node of the function; array declarations may carry annotations |
| 4 | `function` | CUPL function or array declaration, used by expansion, mapper and simulator |
| 5 | `polarity` | Function polarity/control kind; `polarity_mode()` and macrocell selection |
| 6 | `invert` | `src/cupl/jedec.c` adjusts function/feedback polarity |
| 7–8 | `select_value` | `check_macrocell()` emits ordinary or split selector patterns |
| 9 | `config_value` | `check_macrocell()` emits additional configuration bits |
| 10–13 | `first_row_fuse` | AND-row start or selector-fuse start, depending on function |
| 14–17 | `first_or_fuse` | Programmable OR-array position; expansion also reads this as `NODEFN_GROUP` |
| 18–21 | `config_first_fuse` | Additional configuration-fuse start |
| 22–25 | `pair_first_fuse` | Source-dependent mux/control-selection fuse start |
| 26 | `legacy_width` | Retained diagnostic width metadata; not used for fuse stride and not derived from `row_width` |
| 27 | `row_width` | AND row width or selector bit count in `src/cupl/jedec.c` |
| 28 | `or_width` | Programmable OR row width in mapper and JEDEC writer |
| 29 | `config_bits` | Additional configuration bit count |
| 30 | `pair_bits` | Source-dependent selection bit count, passed to `set_pair_bits()` |
| 31–32 | `max_terms` | Expansion/fitter term allocation; may be adjusted during placement |
| 33 | `split_terms` | Split-array/XOR term boundary in expansion and mapper |
| 34 | `default_rule` | `add_linked_function()` selects default, bank or expression requirements |
| 35 | `has_default` | Expansion/default generation and mapper function selection |
| 36 | `sharing_mode` | Expansion and mapper sharing/placement rules; retained as an ABI mode |
| 37 | `active` | Active-function selection in expansion and mapping |
| 38 | `alternate_step` | Alternate-node allocation/partner lookup in expansion and mapper |

Records with the same `array` and `first_or_fuse` name one physical
product term. A device with a single term for a control function has one
such record per register, for example the ten `.ar` and the ten `.sp`
records of the GAL22V10 or the per-bank preset and reset records of the
PLS155. When a register has no equation of its own for such a term and
another register's equation drives it, expansion adds note `[0028cb]`
after WinCUPL's `[0016cb]`, and compiled-design simulation binds the
other register's equation to it for `.ar`, `.ap`, `.sr` and `.sp`, as the
fuse map behaves. WinCUPL's csim left such registers without the control.

`NODE_B26` in the native C declarations means hexadecimal offset `0x26`,
which is decimal **38**. It does not identify decimal byte 26 (`legacy_width`).

### Connections, section 10, 13 bytes

| Bytes | Field | Consumer and established interpretation |
| --- | --- | --- |
| 0–1 | `line` | Expansion and `find_extension_pair()` match the owning line/array |
| 2–3 | `pin` | Owner/source pin or node in connection lookup |
| 5–6 | `function` | Function used by compiler connection lookup; simulator checks its low byte |
| 7–8 | `group` | Compiler/simulator join related functions through a common group |
| 9 | `member` | Compiler distinguishes own versus other group members |
| 10 | `source_pin` | Retained source flag; simulator combines bytes 9–10 as its 16-bit member selector |
| 11 | `compiler_link` | Expansion's `link_iter_*()` selects the link class for default/control generation |
| 12 | `config_value` | `src/cupl/jedec.c:set_pair_bits()` writes this value to the node's pair-selection fuses |

Byte 12 is not padding. The source pin and member select a connection;
its configuration value is a separate input to fuse generation. Tests
check the full connection table without exclusions and exercise global
clock and inverted-clock selections through the native JEDEC writer.

### Remaining tables

| Section / bytes | Field | Consumer and established interpretation |
| --- | --- | --- |
| 4 / 0–19 | `extensions.name` | `extension_code()` / `extension_name()` translate CUPL extension spelling |
| 4 / 20 | `extensions.function` | Numeric function paired with that spelling |
| 5 / 0–19 | `fitter_extensions.extension` | `src/cupl/pla.c` looks up the CUPL extension |
| 5 / 20–39 | `fitter_extensions.alias` | The spelling written for the external fitter |
| 8 / 0–8 | `plot.text` | `src/cupl/doc.c` plotting interpreter text |
| 8 / 9 | `plot.operation` | Interpreter opcode |
| 8 / 10 | `plot.group` | Interpreter loop/group selection |
| 8 / 11–14 | `plot.a` | First opcode-specific operand |
| 8 / 15–18 | `plot.b` | Second opcode-specific operand |
| 8 / 19–22 | `plot.c` | Third opcode-specific operand |
| 8 / 23–26 | `plot.d` | Fourth opcode-specific operand |
| 9 / 0–3 | `initialization.first_fuse` | JEDEC initialization range start |
| 9 / 4–7 | `initialization.last_fuse` | Inclusive initialization range end |
| 9 / 8 | `initialization.value` | Initial value, applied in record order |
| 11 / 0 | `fitter_arguments.kind` | `src/cupl/fusemap.c` selects filename, part, literal or directory substitution |
| 11 / 1–23 | `fitter_arguments.text` | Ordered argument content; empty/terminating rows remain present |
| 12 / 0–19 | `alternatives.device` | `pick_alternative_device()` selects another library mnemonic |
| 12 / 20 | `alternatives.condition` | D/OE/combinational/OEMUX/unconditional selection condition |
| 12 / 21 | `alternatives.priority` | Tie/selection priority in directory alternatives |

## PLC V8 hardware models

`devices/families/plc_v8.dev` supplies the six `f16v8*` and `f20v8*`
interfaces. One macrocell template describes eight data products, a separate
output-enable product, the polarity XOR before D, raw-Q reset, fixed output
inversion and Q-bar feedback. Each cell has independent bidirectional,
fixed-output, input-only and registered selector encodings. Fixed-output
mode disables feedback; bidirectional feedback observes the physical pad.
The shared control selector reserves clock and OE or returns both to logic
input use. Automatic selection preserves each family's existing OE policy.

The Signetics [1989 Programmable Logic Devices Data Manual](https://bitsavers.trailing-edge.com/components/signetics/_dataBooks/1989_Signetics_PLD.pdf), printed pages
3-4 through 3-9 and 3-45 through 3-50, supplies the array, macrocell,
configuration and startup diagrams. The model retains the established fuse
coordinates used by the compiler and JEDEC decoder. The archival sources
remain unchanged; hardware lowering reads no catalog binary.

`devplcv8` checks full fuse ownership, invalid models and every catalog byte
outside explicitly reviewed differences. It executes the generated fuse
plots and checks all row, polarity and mode addresses against emitted JEDEC.
The existing `csim_plc_v8`, startup, physical-I/O and feedback suites exercise
all four modes and every macrocell, including disabled outputs and arbitrary
register preloads. These are software checks, not physical programming tests.

## PLC18V8Z hardware models

`devices/families/plc18.dev` generates `f18v8z`, `f18v8zd` and `f18v8zs`
from one hardware family. The Signetics
[1990 PLD Data Handbook](https://bitsavers.trailing-edge.com/components/signetics/_dataBooks/1990_Signetics_PLD_Data_Handbook.pdf),
printed pages 76–82, describes the array, four cell modes, shared controls,
raw-Q feedback and register startup. Fuse coordinates follow the established
compiler and independently exercised JEDEC decoder.

The generated views retain automatic selection, fixed-view initialization,
resource order and compatibility metadata. They emit revision 1, omit the
inactive PROM width and empty fitter argument, and describe raw-Q reset low
and the polarity XOR before D in every view. The automatic view's separate
allocation records retain its complementary logical register convention;
actual compilation selects the fixed registered or combinational view.

All OE records emit the native reader's existing default-enable correction.
The combinational-only view omits redundant AC1 writes: initialization and
all selectable combinational functions already leave this bit zero. This
also removes the unused pin-18 operand that referred to AC2. The registered
view retains its AC1 writes because its initial cell mode is registered.
Every remaining record byte is checked explicitly. All 2,689 fuses have
owners, and generated plots display all 72 logic rows, both control rows,
eight polarity bits, sixteen mode bits and the shared clock/OE selector.

Registered cells take their output enable "from Pin 11 only" (p. 78).
Only bidirectional cells use the direction product term ("3-State control
from AND array only"), and fixed outputs are always enabled. The compiler
still accepts a `.oe` equation on a registered output.
`link_iter_next_group()` lets the registered function use the OE link that
the connection table gives only the combinational function. The equation
is written into the cell's direction row, the first of its nine rows.
WinCUPL writes the same row, but in registered mode the row has no
effect. Without an equation, FuseCraft writes a constant-true row (the
default-enable correction) where WinCUPL leaves the row false. Fuse-map
simulation ignores the row for registered cells. ABS simulation now does
too: `bind_output_enable()` binds a registered cell's enable to pin 11
through the connection table. Before, it fell back to the `.oe` node when
pin 11 was not declared, so the output went to Z whenever that term was
false. That fallback followed FreeCUPL's B026, which treats the device as
a PEEL18CV8. WinCUPL and the data sheet both keep the output driven, and
so does FuseCraft again. An undeclared pin 11 leaves registered outputs
enabled, as in fuse-map simulation. The `defect_b026` case checks every
registered cell of `f18v8z` and `f18v8zd`, with and without pin 11, and
combinational cells with and without `.oe`, through both simulations.

The archival descriptions remain unchanged. `devplc18` checks reviewed
record differences, model validation, native compiler maps against archival
inputs, and every plotted fuse. `csim_plc18` independently exercises all
macrocells and modes, control pins, preset/reset, raw-Q feedback, preloads,
negative vectors and equivalence. These are software checks rather than
physical programming results.

## PEEL CV/CG hardware models

`devices/families/peel.dev` generates `p18cv8`, `p20cg10`, `p20cg10lcc`,
`p22cv10z` and `p22cv10lcc`. A shared macrocell template describes data and OE
products, D registers, shared asynchronous reset and synchronous preset,
programmable output polarity, and independently selected feedback. Internal
register feedback uses Q-bar; raw-sum feedback bypasses the register and
output stage; physical feedback observes the pad. The CV8 and CG/CV10 selector
encodings remain distinct. Package maps preserve the PLCC pin ordering and
unconnected pins without putting compiler line identifiers in the hardware
descriptions.

The ICT [1990 CMOS Programmable Products Data Book](https://bitsavers.org/components/ict/1990_ICT_CMOS_Programmable_Products.pdf),
pages 5-3 through 5-6, 5-15 through 5-18, and 5-23 through 5-34, supplies the
array and macrocell diagrams. The CV10Z standby bit at 5848 selects automatic
standby when zero; the existing 24-bit signature metadata is retained. Fuse
coordinates otherwise retain the established compiler map and independent
JEDEC regression coverage.

The `p22cv10lcc` compatibility profile retains its 5,838-fuse map, including
ten feedback selectors at 5828–5837. Existing compiler and raw-map tests cover
this extension, but its physical programming layout has not been independently
confirmed. The manufacturer's standard CV10 table describes two configuration
bits per cell and directs the additional modes to the CV10Z map. The catalog
extension is preserved as a compatibility profile, not presented as a newly
verified programming specification.

Lowering preserves every pin, node, connection and initialization record
outside the following reviewed changes: revision 2 becomes 1, inactive PROM
width and the empty fitter argument are omitted, and CV8 register inversion
matches the existing native-reader feedback correction. Generated plots show
every array bit, output/feedback selector, standby bit and signature bit.
Compatibility metadata and all archival sources remain unchanged.

`devpeel` checks all fuse ownership, invalid descriptions, exact reviewed
record differences, native compiler maps against archival inputs and full
plot values. The existing PEEL raw-map suite exercises every macrocell,
output polarity/type and supported feedback path, including hidden register
states, physical input drive, reset/preset and equivalence counterexamples.
The feedback suites exercise `.dfb`, `.io` and `.int`. These checks establish
software behavior and do not substitute for device programming/readback.

The shared decoder now evaluates the validated feedback mux objects at build
time to emit the five PEEL entries and both PAL22VP10 package views. Each
cell supplies its physical pin, private state endpoint, output and feedback
selector positions, and selected pad/sum/Q-bar source. Reserved selections
remain explicit errors. No separate C selector-address or routing formula
is needed; products, register controls and polarity still use the library.
PAL22VP10 combinational feedback observes the pad for either feedback-bit
value, while the same-sized PEEL profile retains its independent mux.

Admission uses the common reviewed metadata rules, without ATF-specific pin or
preset exceptions. Six archival interfaces match after existing reader
repairs; that of `p20cg10lcc` keeps its DIP numbering and is refused, as
described under PEEL20CG10 PLCC package. Live custom-library changes require
rebuilding matching decoder tables. `devdecoders_feedback` checks the complete
selector tables, a package mutation affecting both outputs,
metadata/live-field admission and alternating architectures in sequential
comparison. All library images remain byte-identical to those generated before
the decoder migration.

### PAL18G8 and PAL20G10 hardware families

`families/pal_g.dev` describes one PAL18G8 and four PAL20G10 packages.
Each cell has one output-enable product and eight data products, a rising
P1-clocked D register, output polarity and registered/combinational selection.
The G8 array has 72 rows of 36 columns followed by eight four-bit controls;
the G10 array has 90 rows of 44 columns followed by ten three-bit controls.
G8 C3 independently chooses complemented register feedback or the pad.
G10 feedback follows output mode. Both registers consume the data sum before
output polarity; hidden registers keep clocking in combinational output mode.
The G8 global/product enable selector uses the opposite polarity to G10.

The generated images use revision 1, omit inactive PROM width and empty fitter
arguments, and size the initial term workspace to 72 or 90 physical rows
instead of 120. This workspace is expandable and does not limit design size.
Line IDs, node IDs and connection groups are generated from cell geometry.
The G10 PLCC clock endpoints use their data arrays, retaining the existing
reader correction. All remaining active records and archival metadata match.
All five fuse plots show every logic and control fuse with physical pin labels.

The geometry and modes follow the Cypress 1990 PLDC18G8 description
(pp. 4-26 through 4-31) and 1994 PLDC20G10 description (pp. 2-39 through 2-45).
`devpal_g` independently checks compiled data literals and mode encodings,
compares archival compilation, checks both simulation paths, executes the
complete fuse plots and rejects malformed resource allocations.
`csim_pal18g8` and `csim_pal20g10` cover every raw macrocell mode, product row,
input literal, feedback path, output enable and corresponding arbitrary
preloads. These are software checks, not physical device measurements.

### PAL22RX8 XOR cells

`devices/families/pal22rx8.dev` supplies both DIP24 and PLCC28 interfaces.
The 82-by-44 array contains eight ten-row cells, each with an enable
product, one XOR operand and eight OR products. Two shared rows supply
asynchronous preset and reset. Eight following fuses select registered
or combinational output. Registered feedback reads inverted Q;
combinational feedback reads the physical pad. Both paths have fixed
output inversion, and reset has priority over preset.

The generated records retain the active compiler and simulator fields.
Revision changes from 5 to 1 and the initial term capacity from 120 to
the 82 physical rows. The plot is generated from the model and covers
all 3,616 fuses, including shared controls and mode selectors. Default
assembly attaches the four compatibility attributes and node metadata
by unchanged resource identities. `devpal22rx8` checks every other
canonical byte, package maps, complete plots, malformed models, emitted
maps and both simulation paths; `csim_pal22rx8` independently exercises
all array rows, bypass masks, feedback and shared register controls.

## GAL20XV10 hardware models

`devices/families/gal20x.dev` generates six automatic, input-mode and
feedback-mode interfaces for DIP24 and PLCC28. Its shared macrocell template
describes the four product rows, split two-plus-two XOR inputs, alternative
three-term sum with product-term OE, register and fixed output inverter.
The XOR/polarity stage precedes D; power-up clears raw Q. Feedback selects
Q-bar or the pad, with SYN replacing the two outer feedback paths with the
clock and disable pins in input mode. The 40-bit signature is retained.

The Lattice [GAL20XV10 data sheet](https://www.latticesemi.com/-/media/LatticeSemi/Documents/DataSheets/GAL/GAL20XV10DataSheet.ashx),
pages 4–7, supplies the mode diagrams, column routing and selector coordinates.
All hardware data, feedback and routing choices remain explicit in the
validated model. Compiler lowering generates resource IDs, mode alternatives,
connection groups and initialization ranges.

Reviewed record differences are revision 3 to 1, removal of inactive PROM
width and the empty fitter argument, and output-polarity mode 2 matching the
existing native-reader correction. Plots now include every matrix, XOR,
AC0, AC1, SYN and signature bit. Other record bytes remain unchanged,
including the automatic DIP view's inactive array-pin annotation and the
synthetic OEMUX resource at 1800, which is a compiler operand outside the
physical fuse map. Archival sources and compatibility metadata are preserved.
Where one resource has different legacy widths for fixed and programmable
polarity classes, metadata matching also uses that class; ambiguous matches
still fail.

`devgal20x` checks every fuse owner, rejected descriptions, nested feedback
muxes, exact record deltas, 48 native maps against archival compilation and
all plot values. The existing raw-map and power-up suites independently
exercise both package maps, all cell modes, outer routing, empty XOR halves,
preloads and equivalence counterexamples. This is software validation;
physical programming and readback are separate checks.

## GAL24V10 compiler-map profile

`devices/families/gal24.dev` generates the automatic, registered, complex
and simple views of the existing GAL24V10 compiler map. One template names
ten eight-product cells, the combinational OE/data split, pre-register XOR,
fixed output inverter and mode-dependent feedback. SYN/AC0 control the
three layouts; AC1 selects register/combinational or simple output/input
behavior. The outer feedback columns become clock and enable inputs in the
two combinational layouts. The profile retains the 80-bit signature.

This is a qualified compiler-map description. Its geometry, selector
encodings and routing are covered by independent JEDEC maps and existing
compiler tests; a manufacturer physical programming specification has not
been established. The description preserves the tested 3,942-fuse layout
without extending its supported settings or package claims.

Lowering emits the existing native-reader repairs directly: pin 19's
combinational data starts at 2352, its OE has one term, the last four
combinational outputs have seven terms, the registered pin-26 enable
connection names array 3, and the misplaced 2640–2703 initializer is removed.
The automatic view now reports 3942 rather than 3492 fuses. Revision 2 becomes
1, inactive PROM width and the empty fitter argument are omitted, and plots
show all matrix, XOR, AC1, SYN/AC0 and signature bits.

All remaining records are retained, including the automatic view's inactive
power-pin annotations and term capacities, simple-mode input/XOR operands,
the first simple negative-output operand, repeated SYN initializers and the
empty complex-mode connection terminator. These compiler details are kept
out of the hardware declarations. Archival sources and compatibility bytes
remain unchanged.

`devgal24` checks exact reviewed differences, every fuse owner, nested
feedback sources, invalid descriptions, 24 all-output native maps and every
plotted fuse. Existing raw-map, term-capacity and OE regressions exercise
the generated default library. These establish software behavior and do not
constitute physical device programming or readback.

### ATV5000 quadrants and shared sums

`devices/families/atv5000.dev` supplies the PLCC68 `v5000` interface.
Four quadrant definitions share 52 dual-register I/O cells and 24 buried
registers. Separate universal and regional arrays describe all 1,232
physical product rows; named A/B/C banks describe term sharing. The
model includes D/T selection, product versus enabled regional clocks,
asynchronous controls, output polarity, raw register feedback, bus
aliases and low-transparent input latches with unknown startup state.
An explicit enable mux preserves externally driven pad feedback.

The compiler and JEDEC decoder share the retained product, register and
selector objects. Eight combinations of output mode and A/B/C sharing
generate row masks for the physical output, hidden primary alias, secondary
register and independent bus. A combinational output leaves its hidden
primary register on A; a registered output with separate A/B banks sends
B and shared C directly to universal feedback. Other modes retain the
enabled-output/external-pad path and optional latch. The primary alias,
independent bus and universal bypass are explicit source declarations.
Clock products, regional clock pins, asynchronous controls and D/T choices
also come from these objects. Live feedback columns still come from the
loaded DL pin records, which must match the generated structural binding.

Decoder admission accepts the complete canonical interface or the reviewed
archival node prefix ending after node 85's data group, before resource 522.
Both forms require the same live pins and connections after the existing
pin25 reader correction. It does not accept arbitrary omissions from the
completed records, altered selectors or a different custom geometry.
Renamed canonical interfaces remain admissible when their fuse count,
package size and structural binding match.
Compiler-only workspace and inactive operands follow the common binding
rules. The descriptor is used only during loading; sequential snapshots
retain the resulting simulation state, without a descriptor dependency.

The generated compiler resources retain the existing completed buried,
primary and bus aliases. Additional resource metadata follows the same
reviewed donor mapping as those additions; existing identities always
retain their original metadata. Unrecognized additions are rejected.
The first quadrant retains its combined Q2 sharing/type selector, while
the others configure sharing through the allocator. The existing pin25
input-latch selector correction is emitted directly.

Revision changes from 2 to 1 and initial term capacity from 2,000 to
1,232 physical rows. Unused pin configuration addresses, node secondary
configuration addresses and zero-width selector addresses are emitted
as zero; their controlling widths are zero, so readers do not use them.
The archival sources retain those bytes. All other active records match
the completed interface exactly. Historical initialization ranges are
explicitly preserved, including their asymmetric unused-cell defaults.
Generated plots cover every one of the 163,164 fuses.

`devatv5000_family` checks record deltas, metadata sentinels and ordering,
all cell coordinates, malformed descriptions, native maps and both
simulator paths. The existing ATV5000 suites independently cover all
physical and internal cells, shared product capacities, regional scope,
input latches, arbitrary preload and sequential equivalence.
`devdecoders_v5000` independently checks all generated physical rows,
control encodings and sharing masks. Paired model mutations check DL and
decoder propagation; admission tests exercise standalone, default and
archival libraries plus conflicting custom records. Its native state helper
alternates two quadrant configurations with a PLS159 model in both load
orders, including arbitrary preload and snapshot replay.

## GAL26CV12 hardware model

`devices/families/gal26cv12.dev` supplies `g26cv12`. Its 122 by 52 array
contains the shared asynchronous-reset and synchronous-preset rows, twelve
output-enable products and variable eight-, ten- or twelve-term data sums.
Each macrocell selects registered or combinational operation and output
polarity independently. Registered feedback observes Q-bar; combinational
feedback observes the physical pad. A 64-bit signature follows the 24
configuration bits. The PLCC28 pin map retains ground 21 and supply 7.

The generated image uses revision 1, includes both control rows in the
physical row count and initial product capacity (122 instead of 120), and
counts all 36 generated control symbols instead of 30. Complete fuse plots
replace the catalog plot program. All other active records and compatibility
metadata retain their catalog values; archival sources remain unchanged.

`devgal26cv12` checks these exact record differences, all 6,432 fuse owners,
metadata matching after record reordering, malformed models and native-reader
idempotence. It checks 156 compiled designs across default, standalone and
catalog libraries against independently specified fuse coordinates, runs
both ABS and JEDEC simulation, executes complete fuse plots and tests all
24 registered/combinational capacity boundaries. `csim_gal26` independently
exercises hand-built maps, register controls and feedback. These checks do
not establish physical programming results.

## PAL26V12 hardware model

`devices/families/pal26v12.dev` supplies `p26v12`. The 150 by 52 array
contains shared asynchronous-reset and synchronous-preset rows, twelve
output-enable products and data sums ranging from eight to sixteen terms.
Each cell has an independent register, output polarity, choice of rising-edge
clock on pin 1 or pin 4, and feedback selector. Automatic feedback chooses
Q-bar in registered mode and the physical pad in combinational mode; the
opposite selection exchanges those sources. Registers remain represented
when the output uses its combinational path.

The clock selector is the S2 bit of the AMD PALCE26V12 (publication
16072): 1, an erased EE bit, selects CLK1/I0 (pin 1); 0, a programmed bit,
selects CLK2/I3 (pin 4). The compiler writes the 1 only for a `.ckmux`
that names pin 1. Without `.ckmux` the bit keeps its default 0, so the
register clocks from pin 4; WinCUPL writes the same map. WinCUPL's csim
clocked such a register from pin 1 instead, the first clock connection of
the library, so a compiled design and its fuse map disagreed: with pin 4
held, the map's registers stayed at their power-up low. ABS simulation now
binds a register without `.ckmux` to the pin its unchanged selector
chooses (`unselected_clock_pin()` in `src/sim/bind.c`, from the generated
PAL control model). If pin 4 is not declared, such a register is never
clocked, as in fuse-map simulation. Compiled maps are unchanged; a design
clocked from pin 1 needs `.ckmux`. `csim_pal26_clock` checks every cell
with and without `.ckmux` through both simulations.

The generated image uses revision 1 and an initial product capacity of 150
instead of 120. The six `.io` feedback selectors on pins 15 through 20 use
their matching `.dfb` selector addresses, exactly as the existing native
reader corrects archival images. Complete fuse plots replace the catalog
plot program. Every other active record and compatibility value retains its
catalog value, and the archival descriptions remain unchanged.

`devpal26v12` checks the exact record differences, all 7,848 fuse owners,
metadata matching after record reordering, malformed models and native-reader
idempotence. It verifies 288 compiled designs across default, standalone and
catalog libraries against independent clock, feedback and array coordinates,
runs both ABS and JEDEC simulation, executes complete plots and tests all
24 registered/combinational capacity boundaries. `csim_pal26` independently
exercises hand-built maps, hidden register state, both clocks and physical
pad feedback. These checks do not establish physical programming results.

## PAL18V8 hardware model

`devices/families/pal18v8.dev` supplies `p18v8` from one configurable-cell
model. The 74 by 36 array contains eight eight-term data sums, eight OE
products and shared asynchronous-reset and synchronous-preset products.
Each cell selects registered or combinational output and either polarity.
Registered feedback observes Q-bar independently of output polarity;
combinational feedback observes the pad, including externally driven input
levels when the output is disabled. Registers retain their data and control
paths even when the output selects its sum.

The generated image emits the existing eight pad-feedback selector repairs,
reduces initial term capacity from 120 to the 74 physical rows, clears the
inactive PROM width and omits the empty fitter argument. Every other stored
record byte is retained after attaching the original compatibility metadata,
except for the generated complete fuse plot. Archival descriptions are
unchanged. The trailing 72 bits are owned and plotted as opaque signature
storage; character encoding remains unresolved and text emission is disabled.

`devpal18v8` checks every record byte outside those exact changes, all fuse
owners, metadata sentinels and reordering, rejected descriptions, native
reader idempotence, independent compiled maps and all 16 output capacity
boundaries. Default, standalone and archival libraries produce matching maps
and pass ABS and JEDEC simulation. `csim_pal18` independently checks hand-built
maps, all macrocell modes, physical feedback, reset/preset, preload and
sequential equivalence. These establish software behavior; physical
programming and signature character encoding remain separate checks.


## Complementary-output PAL hardware

PAL16C1 and the PAL20C1 DIP/LCC/MLCC interfaces use one 16-term product
sum for both output polarities. The AMD PAL Device Data Book (1988),
pages 5-65 and 5-157, shows the common sum and every input-column pair.
The hardware description owns the array once and connects two always-driven
pads to it. PAL16C1 uses 32 columns and PAL20C1 uses 40. Neither has output
feedback, registers, output-enable terms or polarity selector fuses.

The generated images retain one compiler product resource and the output
sharing constraint. Revision is 1, initial term capacity is 16, pin IDs
follow physical order, inactive PROM width is zero, and the empty fitter
argument is omitted. The PAL20C1 pinless array has no output-polarity
annotation; its two active output nodes retain opposite polarities and
are ordered by pin. The MLCC ground header uses pin 15, matching its pin
record and the existing native-reader correction. All other record bytes,
including archival compatibility metadata, are checked exactly. The source
catalogs remain unchanged.

The generated plot prints the shared array once, labeled with its positive
output. `devpal_complementary` checks every plotted address and fuse, both
pads, each input literal, the shared 16-term limit, all package maps and
native-reader idempotence. `csim_pal_complementary` uses independently
constructed maps to exercise every product row, each input polarity,
constant sums, both physical output polarities and combinational
equivalence. PAL20C1 JEDEC maps require a matching device name; their
640-bit size alone does not identify this architecture.
## PAL20X power-up reset

The PAL20X4, PAL20X8 and PAL20X10 package interfaces initialize raw Q low,
so their fixed negative output buffers drive high before the first clock.
This follows the [AMD PAL Device Data Book (1988), p. 5-113](https://bitsavers.org/components/amd/_dataBooks/1988_AMD_PAL_Device_Data_Book.pdf).
Previously the simulation attribute was unknown and ABS vectors saw X
until the first clock edge. The family descriptions declare low startup.
The reader applies the same correction to the nine named archival entries
only when their package, fuse count, register counts and split-XOR arrays
match. Other image bytes, including compatibility metadata, remain intact;
the established MLCC ground correction remains separate.

`csim_pal20x_startup` checks exact loaded images, both signal declaration
polarities, clocks while disabled, held-state behavior and rejected wrong
expectations. Modified geometry and unrelated names do not activate the
repair. The two archival source catalogs are unchanged.

## PAL16N8 address decoder

The PAL16N8 description reuses the fixed PAL array and package model.
TI's Programmable Logic Data Book (1988), pages 2-27 through 2-29, shows
ten dedicated inputs, six pad-feedback paths and eight inverting outputs.
Each output owns one data product and one independent enable product in
a 16-row, 32-column array. The end outputs have no feedback connection.
There are no registers or configuration fuses.

The generated image retains all node, extension and connection records
exactly. The initial term capacity becomes 16 instead of 70, inactive
PROM width is cleared, pin IDs follow physical order, and the empty
fitter argument is omitted. Every other record byte is checked after
preserving archival compatibility metadata. The new plot covers each
enable and data row, with its physical output label.

`devpal_fixed` checks both source-library paths, every dedicated input
literal, full product capacity and plot output. `csim_pal16n8` independently
constructs maps for all columns, data and enable terms, pad feedback,
externally driven inputs, constants and combinational equivalence.

## ispGAL16Z8 simple-mode feedback

The six simple-mode feedback pins use the compiler's pad-feedback role.
Reading a driven output no longer writes AC1=1 and disables that output.
The existing AC1 initializer still selects an input when no output equation
is present. The DIP and LCC interface records and a guarded native reader
apply this change; the archived descriptions are unchanged.

`gal16z8_simple_feedback` predicts complete fuse maps for every feedback
pin with both output polarities, complemented references and input-only
uses. It checks ABS and JEDEC behavior, deliberate counterexamples, exact
archival byte changes and rejected mismatched record geometries.

## ispGAL16Z8 simple-mode LCC input

The `g16z8slcc` interface assigns logical line 11, columns 20/21, to
physical input pin 10. Its archival record incorrectly names no-connect
pin 8. The native reader applies the same one-field repair after checking
the package, geometry, input record and separate no-connect record.
All other bytes and the archival source remain unchanged. The mapping
follows the package and logic diagrams on pages 97/99 of the Lattice
1990 data book. `gal16z8_simple_input` checks exact image deltas, guarded
loading, all ten dedicated inputs, all eight outputs, both polarities and
both simulation paths using the default and archival libraries.

## ispGAL16Z8 registered startup

The automatic and registered DIP24/PLCC28 views (`g16z8`, `g16z8ms`,
`g16z8lcc`, `g16z8mslcc`) declare low raw register state at power-up.
The native reader repairs the same field only when it is unknown and the
named package, fuse count, register resources, rows and polarity convention
match. The fixed register-output inverter makes enabled physical pads high
at startup regardless of the data XOR. The original archival byte remains
available, and all other record bytes are unchanged.

`gal16z8_startup` checks both simulation paths before the first clock,
output disable, capture and hold with both polarities on every output.
It also verifies raw-state enumeration, explicit preload overrides, exact
record deltas, repeated loading and malformed-header guards.

## PAL20X fixed XOR registers

`devices/families/pal20x.dev` supplies nine PAL20X4, PAL20X8 and PAL20X10
interfaces across DIP24, JEDEC LCC28 and MMI LCC28 packages. Each part has
a 40 by 40 AND array. Each registered cell XORs two independent two-term
sums into D, uses rising-edge global clocking and active-low global output
enable, and feeds Q-bar back independently of the pad enable. Remaining
cells have one enable product and three OR products with physical-pad
feedback. All outputs are active low. The model uses the raw-Q-low
power-up reset specified in the [AMD PAL Device Data Book (1988),
pp. 5-113 through 5-121](https://bitsavers.org/components/amd/_dataBooks/1988_AMD_PAL_Device_Data_Book.pdf).

The raw-record audit permits only these deliberate differences:

- Revision becomes 1; initial product capacity becomes the actual 40 rows.
  The X4 array allocation shrinks from 18 slots to the 17 required slots.
- The unused PROM-width field and empty external-fitter argument disappear.
- Input-line IDs follow physical pin order, with clock/enable links updated.
- The existing MMI package ground correction remains pin 14 to pin 15.
- Register startup changes from unknown to raw Q low. The first X8 enable
  array becomes one control term, replacing the three data-type terms that
  overlapped its adjacent data resource.
- Fuse plots are regenerated and checked at every row, bit, address and
  package label. Unexplained compatibility bytes remain attached by exact
  resource identity and polarity.

`devpal20x` compares every other raw record byte, independently predicts
360 complete compiler maps and checks both ABS and JEDEC simulation.
`csim_pal20x` supplies independent raw maps for every row and input
literal, XOR cancellation, OE and clock sequencing, register and pad
feedback, and stuck-high faults on both XOR operands. It proves equivalent
row permutations from reset and corresponding arbitrary preloads, and
rejects changed XOR operands and mismatched initial states. These checks
validate software interpretation; they do not perform voltage-level
register preload or establish physical-device timing.

## PAL18P8 and PAL18U8 hardware models

`devices/families/pal18pu.dev` supplies `p18p8` and `p18u8` from separate
cell templates and input maps. P8 has 72 rows of 36 crosspoints and eight
output-polarity fuses. U8 has 74 rows, eight registers and separate banks
for output mode, polarity and output-enable selection. Both assign one
enable row and eight data rows to each output. P8 feeds back its physical
pad; U8 feeds back Q-bar in registered mode and the pad in combinational
mode. U8 includes pin-1 clocks, shared asynchronous reset and synchronous
preset, raw-Q-low startup, and local-product/global-pin enable choices.

The generated descriptions preserve pin/resource identities, connection
order, revision values and archival compatibility metadata. Their exact
reviewed record differences are:

- Initial product capacity is 72 for P8 instead of 70, and 74 for U8
  instead of 120. These are allocation sizes, not per-output term limits.
- U8's product-row count is 74 instead of 72, including reset and preset.
- Inactive PROM data width is zero instead of eight. Empty fitter argument
  records are omitted; neither device invokes an external fitter.
- Six U8 OE control records have zero row-address operands instead of
  2682 through 2687. Their row width is zero, so these addresses do not
  select fuses. The separate OEMUX records retain those selector addresses.
- Generated plots cover every array and selector fuse exactly once.

`devpal18pu` compares every other record byte, freezes the old plot hashes,
checks reordered compatibility metadata, and rejects invalid geometry,
selector overlap, feedback/control paths and register settings. Independent
expected fuse maps match the default, standalone and archival libraries;
all three pass ABS and JEDEC simulation. Every output is tested at its
eight-product capacity and rejected at nine. `csim_pal18pu` checks hand-built
maps, all input/data-row literal combinations, every macrocell mode, pad
feedback, reset/preset and shared arbitrary-state equivalence.

The JEDEC decoder resolves U8's output-enable selector before constructing
simulation symbols. QF2688 is also used by a shared-product PAL architecture,
so U8 maps require an explicit device name or a `Device p18u8` file header.
The compiler defaults to local output enable; `q.oemux = disable` selects
the active-low physical pin 11. Timing and programming operations are not
modeled. Both retained source catalogs remain unchanged.

## PAL18N8 NAND decoder

`devices/families/pal18n8.dev` describes eight independent NAND products
with a 36-column array, static output enables and selectable feedback.
The TI D3086 numbered diagram and fuse tables in the
[1990 Programmable Logic Data Book](https://bitsavers.trailing-edge.com/components/ti/_dataBooks/1990_TI_Programmable_Logic_Data_Book.pdf),
printed pages 2-108/109, specify the array coordinates and both selector
banks. An intact feedback fuse selects the physical pad; a blown fuse
selects the raw AND product before its inverter and output buffer. The
output-enable fuse is independent: intact selects input, blown selects
output. No registers are present.

The default description retains every original extension and node record.
Pin line IDs follow package order. The initial row allocation becomes the
compiler minimum of ten instead of 70, the unused PROM data width becomes zero instead of eight,
and the empty fitter argument is omitted. The plot covers all 288 array
fuses and all 16 selectors. Original source images remain unchanged.
`devpal18n8` compares every other record byte, verifies compatibility
metadata attachment, and checks complete JEDEC maps from the default,
standalone and archival libraries.

`csim -f` and `jedcompare` decode the selected feedback path independently
of the physical output enable. Internal products remain visible when a
pad is used as an input. Feedback comparisons use `jedcompare --sequential`.
`csim_pal18n8` tests independently constructed maps for every column,
selector combination, constant and multi-cell chain. These are software
validation results; no device programming or readback is asserted.

## PAL20XRP programmable-polarity XOR registers

`devices/families/pal20xrp.dev` supplies the eight DIP24/LCC28 interfaces.
Registered cells XOR a two-term sum with a six-term sum, then apply the
polarity selector before D. Their fixed output inverter and Q-bar
feedback remain independent of that selector and output enable. Each
combinational cell instead has eight data products, one enable product
and selectable output polarity. Array sizes are 86, 84, 82 and 80 rows
for four, six, eight and ten registers; ten selector bits follow the
40-column array. The [AMD PAL Device Data Book (1988), pp. 5-278 through
5-283](https://bitsavers.org/components/amd/_dataBooks/1988_AMD_PAL_Device_Data_Book.pdf)
specifies those resources and raw-Q-low startup.

The raw-record audit retains all compatibility metadata by resource and
polarity. Deliberate differences are the generated revision, exact row
capacity in place of 70, physical-order input-line IDs and control links,
cleared inactive PROM width, removed empty fitter argument and complete
regenerated plots. Simulation attributes specify the pre-D polarity XOR
and raw-Q-low reset. On both XRP4 packages, the third combinational
cell's OE/data connections change from arrays 4/5 to their actual arrays
5/6. This also enables its physical OE row when the source omits an
explicit output-enable equation. The two archival catalogs remain intact.

`devpal20xrp` independently predicts 320 complete designs through the
default, standalone and archival libraries. It checks mixed output
polarities, every plot row and selector, and the asymmetric XOR
capacities. The guarded reader also enables the corrected XRP4 implicit-enable row,
so all three libraries emit the same maps. Every remaining raw record
byte is compared.
`csim_pal20xrp` checks each row/literal and both polarity settings,
XOR cancellation, held and disabled clocks, pad/register feedback,
physical fault addresses and sequential equivalence from reset and
arbitrary corresponding preloads. Simulation does not establish
voltage-level programming or physical timing.

## PAL22VP10 hardware models

`devices/families/pal22vp10.dev` supplies `p22vp10` and `p22vp10lcc` from
one family and a package pin map. Its 132 by 44 array contains ten variable
8/10/12/14/16-term sums, ten output-enable products and shared reset/preset
products. Each cell has an output polarity/mode setting and an independent
registered-feedback setting. Registered feedback selects Q-bar or the pad;
combinational feedback always observes the pad, regardless of the feedback
selector. The model retains both branches explicitly. The array and cell
semantics follow the TIBPAL22VP10 diagrams on pages 2-328 through 2-330 of
the [TI Programmable Logic Data Book (1990)](https://bitsavers.trailing-edge.com/components/ti/_dataBooks/1990_TI_Programmable_Logic_Data_Book.pdf).
The catalog supplies the ten trailing feedback-selector addresses.

The generated images increase initial term capacity from 120 to the 132
physical rows, clear the inactive PROM width and omit the empty fitter
argument. They emit the reviewed DFB selector correction directly: S2 clear
selects Q-bar for registered cells; S2 set selects the pad. Archive sources
remain unchanged. All remaining record bytes are retained after attaching
original metadata, except for a complete generated plot that visits every
array and selector fuse exactly once. Original plot programs are checked by
frozen hashes before replacement.

`devpal22vp10` checks exact record deltas, every fuse owner, normalized output
and feedback sources, metadata sentinels/reordering, malformed models, native
reader idempotence, independent full maps and all 40 package/cell/mode
capacity boundaries. Default, standalone and archival libraries produce
matching maps and pass ABS and JEDEC simulation. The separate feedback
regressions cover all raw modes, disabled physical pads, reset/preset,
S2 equivalence, register aliases and incompatible feedback requests.
These checks establish software behavior, without asserting physical
programming results.

## PAL16P8 and PAL16RP hardware models

`devices/families/pal16rp.dev` supplies `p16p8`, `p16p8h`, `p16rp4`,
`p16rp6` and `p16rp8`. Each cell has eight rows: combinational cells use one for OE
and seven for data; registers use all eight for data. The polarity XOR
precedes each D register. Outputs and registered feedback use Q-bar,
independently of the global output enable, and raw Q starts low. PAL16P8
has ten dedicated inputs, six pad-feedback paths and two output-only pins.
These connections follow the [AMD 1988 PAL Device Handbook](https://bitsavers.computerhistory.org/components/amd/programmable_logic/1988_AMD_PAL_Device_Handbook.pdf)
pages 5-17 and 5-22 through 5-25. The eight polarity selectors follow the array in
descending output-pin order.

Generated descriptions retain every active node record and preserve
archival compatibility metadata. Reviewed differences are revision one,
a 64-row initial allocation instead of 70, zero unused PROM data width,
physical pin line order and its OE connection reference, extension order,
omitted empty fitter arguments, and complete plots. Two redundant inactive
PAL16RP4 guards on combinational outputs 13/12 are omitted. PAL16RP8's
last inactive guard names pin 12 instead of duplicating pin 13: it belongs
to register resource 8. The compiler rejects plain combinational equations
for these registered outputs; the corrected guard makes that diagnostic
consistent. Active D equations and ordinary registered feedback retain
their original meaning. Exact guard identity matching preserves its
metadata byte; no unreviewed donor may replace it. Original source images
remain unchanged.

`devpal16rp` checks raw record bytes, guard-identity rejection cases, full
plots, product capacities, and default/standalone/archive JEDEC maps.
`csim_pal16rp` tests independent raw rows, polarity, startup, disabled-pad
feedback and sequential equivalence.

`p16p8h` is the catalog's revision 07 PAL16P8 entry. Its archival records
equal those of `p16p8` (revision 08) except for the revision and the sense
of all eight polarity selectors: WinCUPL writes 0 for an active-high and 1
for an active-low output, the ECL convention. The MMI 1986 PAL/PLE
Handbook (pages 2-36 and 2-41) and the AMD 1988 PAL Device Handbook
(pages 5-17 to 5-22) specify that an intact selector (0) gives an
active-low output and a blown one (1) an active-high output, as `p16p8`
encodes it. No TTL PAL16P8 data sheet documents the reversed sense, so
FuseCraft describes `p16p8h` with the `p16p8` hardware: it compiles the same
fuse map as `p16p8`, the selectors of used outputs are the complement of
WinCUPL's, and `csim -f` and `jedcompare` decode its maps with the PAL16P8
model. The compiler revision becomes 1, which changes the library field of
the JEDEC header. `devpal16rp` audits the reversed selectors as the only
record difference beyond the reviewed `p16p8` ones; `csim_pal16rp` checks
its raw maps with the data-sheet polarity.

## ispGAL16Z8 hardware

`gal16z8.dev` describes all eight automatic, registered, complex and simple
DIP24/PLCC28 interfaces. It reuses the V8 array and macrocell backend with
the ispGAL16Z8 pin routing. The four serial programming pins are explicitly
named and remain unavailable to ordinary logic. The TC selector at fuse
2194 controls output release during programming and diagnostics; it does
not reserve a power-down input or change normal logic operation. The
library retains its existing `release = 0` initialization. The model also
accepts `hold = 1`; it does not implement the serial programming protocol.

The same validated objects generate six fixed-mode decoder tables for all
eight interfaces. These supply package routes, product spans, mode and
polarity selectors, and the global clock and output-enable pins. The TC
bit is absent from the functional decoder; both programming selections
use the same table. The loader checks the live library fields before
admitting a generated table, with the existing archival reader repairs
applied first. `devdecode_isp` checks independently specified coordinates,
paired package changes, TC independence and rejection of changed live
columns, product addresses and selectors. The raw `csim_gal16z8_tc` tests
remain independent of generated tables.

Generated images use revision 1, remove the inactive PROM width and empty
argument record, and supply the PLCC28 package drawing. They specify low
raw-Q startup for registered views, use selector-free simple-mode pad
feedback, and map the simple LCC input at columns 20/21 to physical pin 10.
Those three behavioral corrections have separate reader regressions for
archival libraries. Complete plots cover the array, polarity, AC1, UES,
product disables, mode and TC bits. Every other record byte is checked
against the unchanged archival image after compatibility preservation.
Original plot programs are frozen by hash, and node metadata is retained
by identity across record reordering.

`devgal16z8` checks complete fuse ownership, programming controls, package
maps, invalid descriptions and all 2,195 plotted bits. Independent native
maps exercise every macrocell, available dedicated input, mode and output
polarity through the default and standalone model libraries, including
register startup, clocks and output enable in ABS and JEDEC simulation.
Single-input compilation also matches archival maps except for the LCC
input repaired above. These are software checks, not device readback.

## PAL20P8 hardware models

`devices/families/pal20p8.dev` supplies `p20p8` and `p20p8lcc`. The shared
64-by-40 array has eight groups of one output-enable product and seven
data products. Each output has a separate polarity selector at 2560-2567.
The six central outputs feed their physical pads back to the array;
the outer outputs have no feedback. Fourteen dedicated inputs complete
the twenty input pairs. The LCC description changes only package wiring.
The numbered logic diagram and package connections are documented in the
[National 1990 Programmable Logic Databook](https://bitsavers.computerhistory.org/components/national/_dataBooks/1990_National_Programmable_Logic_Devices_Data_Book_and_Design_Guide.pdf),
pages 2-99, 2-100 and 2-104.

All hardware records and compatibility metadata match the archived
sources. Deliberate differences are a 64-row initial allocation instead
of 70, zero unused PROM width, physical pin line order, omitted empty
fitter arguments and complete fuse plots. No archival source is changed.
`devpal20p8` checks every record byte, full plot output, term capacities,
invalid descriptions, native-reader idempotence and complete compiled
maps against independent equations. `csim_pal20p8` checks numbered raw
rows, all input columns, both output polarities, physical feedback,
output enables and combinational equivalence in both packages. These
checks establish software behavior; physical programming remains separate.

## ECL PAL1016P4/P8 product sums

`devices/families/pal_ecl_sum.dev` describes the DIP24 interfaces
`p1016p4`, `p16p4c`, `p1016p8` and `p16p8c` and the LCC28 interfaces
`p16p4clcc` and `p16p8clcc`. Each output has eight
product terms and a polarity selector: zero gives the true sum and one
inverts it. The eight-output model has four physical-pad feedback paths;
the four-output subset uses those pads as dedicated inputs. Both models
name the negative supply and all three positive supply pins explicitly.
The numbered rows, selectors and pin connections follow the
[National 1990 Programmable Logic Databook](https://bitsavers.computerhistory.org/components/national/_dataBooks/1990_National_Programmable_Logic_Devices_Data_Book_and_Design_Guide.pdf),
pages 2-227, 2-230, 2-247 and 2-250. The two LCC views keep the DIP24
reference numbering of their families. A `pin_map` places those 24 pins
on the LCC28 pads and leaves pads 1, 8, 15 and 22 unconnected, as in the
catalog entries and the ECL storage LCC views; it is not derived from a
data-book LCC diagram.

The four-output subset has 32 product rows beginning at fuse 512 and
selectors 2050-2053. Its unused address ranges retain zero values in the
compatible 2,056-bit map. They have explicit ownership and appear in the
complete plots; no extra product terms are inferred from them.

Generated descriptions retain hardware and compatibility data. Reviewed
differences are revision one, workspace capacity matching the usable row
count, zero unused PROM width, omitted empty arguments and full plots.
The four C interfaces place each product record before its outputs and use
zero for the ARRAY record's physical-pin field; the output records retain
the physical owner. Archival sources are unchanged. Strict byte audits
and shuffled metadata sentinels cover these identity conventions.
`devecl16p` checks independent native maps, all plot bits and labels,
capacity limits and malformed models. `csim_ecl16p` exercises numbered
raw maps, every column and row, both polarities, physical feedback and
combinational equivalence. Electrical timing and device readback are
outside these software checks.

## PAL22P10A hardware family

`devices/families/pal22p10.dev` supplies the DIP24 and LCC28 interfaces.
The AMD 1988 Programmable Logic Handbook/Data Book, pages 5-291, 5-295
and 5-299, describes a 90 by 44 array, ten independently enabled outputs
and eight data products per output. Each output has its own polarity fuse;
feedback observes the physical pad, including an externally driven disabled
output. Package maps retain all twelve dedicated inputs and four LCC
no-connect pins.

The backend reuses fixed-OR resource lowering and generates native input
line identifiers from package and column order. The normalized model keeps
each output's polarity mux, sum, enable product and physical-pad feedback.
Every one of the 3970 fuses has an owner and appears once in the generated
plot. JEDEC simulation and equivalence require the explicit `p22p10a` or
`p22p10alcc` name; the fuse count alone does not select this family.

The raw record audit retains revision 2, all metadata and every active
record in its original order. Deliberate differences are term-workspace
capacity 70 to 90, inactive PROM width 10 to zero, removal of one empty
fitter argument and replacement of the two package-specific plot programs.
The original plot hashes and every old value are asserted before accepting
these changes. Source catalogs remain unchanged.

`csim_pal22p10` independently constructs raw arrays for every row and
dedicated-input literal, both output polarities and every disabled-pad
feedback path to another output. It checks constants, mismatched maps,
combinational equivalence and counterexamples. `devpal22p10` checks metadata
attachment after reordering, malformed models, complete native plots,
full compiled maps and ABS/JEDEC traces through default, standalone-model
and archival libraries. Every output's data and enable capacities are
checked at the boundary and one product beyond it. These software checks
do not establish programming or timing on physical devices.

## PLS100 and PLS153 shared products

`devices/families/pla.dev` supplies `f100` (DIP28) and `f153` (DIP20).
The PLS100 has 48 shared products, 16 inputs, eight programmable OR
columns and eight polarity bits. Each physical row contains 32 AND
fuses followed by eight OR fuses; polarity occupies 1920–1927. Pin 19
is the active-low global enable, and pin 1 is the programming-enable
connection rather than a logic input.

The PLS153 has 32 shared products and ten bidirectional outputs. Its
rows contain 36 AND and ten OR fuses. Ten independent 36-fuse enable
products occupy 1472–1831, ordered from pin 9 through pin 19. Polarity
occupies 1832–1841, ordered from pin 19 through pin 9. Feedback reads
the physical pad. A released pad accepts an external vector level.
An intact OR fuse connects a product; several outputs may share it.
For both devices, polarity zero selects active-high output.

The electrical definitions follow the Signetics 1989 Programmable Logic
Data Manual, pages 4-16/17 and 4-95/96. Numbered coordinates were checked
independently using the manufacturer's AMAZE 1.7 JEDEC/standard-table
conversion, including every fuse address and complete-map round trips.

All active pin, node and connection records match the archival images.
The reviewed differences are revision 10/11 to 1, initial product workspace
capacity 70/100 to the actual 48/42 products, unused PROM widths 8/10 to
zero, removal of an empty fitter argument and generated plot programs.
The five compatibility fields retain their original bytes. Both archival
source catalogs remain unchanged. H/L output retains its existing content;
the readable plot covers every physical fuse exactly once.

`devpla` checks exact record differences, reordered metadata attachment,
invalid models and library geometry, full compiler maps across default,
standalone and archival libraries, shared-term capacity boundaries, H/L
output and every printed fuse. `csim_pla` independently exercises all
shared rows and literal columns, every OR connection, polarity, enables,
physical feedback, empty sums, fault addresses and equivalence. Strict
comparison requires matching QP; interactive simulation permits an explicit
device-name override. These are software checks; programming and readback on physical parts remain untested.

## PAL22XP10 combinational XOR cells

`pal22xp10.dev` describes both DIP24 and LCC28 packages from one family.
Each output has two product terms in its first OR bank and six in its
second, followed by XOR, selectable polarity and a separate OE term. The
44-column array receives twelve dedicated inputs and the ten physical
I/O pads. Disabling a driver therefore leaves its external pad available
as an input; feedback from a driven pad includes the XOR and polarity.

The shared PAL lowering emits the two-bank split, native connections and
package pins directly from those resources. Native JEDEC loading admits
these two named 3,970-fuse interfaces and evaluates each OR bank before
XOR. It does not infer the architecture from fuse count alone or invent
register state for these combinational devices.

The generated image retains revision 2 and the existing drawing selector.
Its initial product workspace holds all 90 rows instead of 70; inactive
PROM width changes from ten to zero, and the empty fitter argument is
omitted. The generated plot includes every array and polarity bit exactly
once. Every other record byte, including retained compatibility metadata,
is checked against the archival descriptions without sorting records.

`csim_pal22xp10` independently checks every row/input literal, both output
polarities, every two-by-six cross-bank pair, physical pad feedback,
equivalence and exact compiler maps. `devpal22xp10` checks both generated
packages, native reader idempotence, metadata sentinels, full fuse plots,
separate two-term and six-term capacities, OE overflow and malformed
models. Compiled designs run through both ABS and JEDEC simulation. The
geometry and pin maps follow the AMD Programmable Logic Handbook/Data
Book (1988), pages 5-271, 5-275 and 5-279; these checks do not substitute
for programming physical hardware.

## PLS103, PLS162 and PLS163 gate arrays

`pls_gates.dev` supplies three single-product gate arrays. The Signetics
[1989 Programmable Logic Devices Data Manual](https://bitsavers.trailing-edge.com/components/signetics/_dataBooks/1989_Signetics_PLD.pdf),
printed pages 4-52, 4-58 and 4-102, gives their AND/NAND gates, input and
output numbering, and active-low global enable. Each output has one
product and one polarity fuse: zero selects NAND, one selects AND. There
is no output feedback or register. All 687 fuse coordinates were checked
against the manufacturer's standard-table conversion, including the
reversed input-pair and polarity order in its textual tables.

| Interface | Package | Inputs | Outputs | Product layout | Polarity fuses |
| --- | --- | ---: | ---: | --- | --- |
| `f103` | DIP28 | 16 | 9 | 32 literals, stride 33 | Last bit of each row |
| `f162` | DIP24 | 16 | 5 | 32 literals, stride 32 | 160 through 164 |
| `f163` | DIP24 | 12 | 9 | 24 literals, stride 24 | 216 through 224 |

The model generates the legacy records and complete fuse plots. Revision
becomes 1, inactive PROM width becomes zero, and the empty fitter argument
is omitted. H/L records use a per-gate `*A` polarity field. The old PLS162
and PLS163 `*POL` header is incompatible with the manufacturer's H/L
converter: it loses the first product and misreads polarity. Complete
generated H/L maps are checked through that converter back to JEDEC.
Initial term workspace is ten rather than seventy: expansion
requires a minimum of ten allocated rows, independently of each output's
one physical product. PLS162's trailing all-zero connection is omitted.
Its pin and line identifiers cannot match any declared resource, and it
assigns no control role. The active pin, node and connection bytes and
compatibility metadata otherwise remain identical. The archival sources
retain every original record.

`devpls_gates` compares every record under those explicit rules, checks
metadata transfer after node reordering, and rejects malformed models.
It predicts complete compiler maps independently for every input and both
equation/output polarities, checks ABS and JEDEC behavior with all three
library paths, enforces one-product capacity, and audits every plotted
bit. `csim_pls_gates` checks independently constructed maps for all input
literals and outputs, enables, constants, fault addresses and equivalence
counterexamples. Admission requires the exact mnemonic, fuse count and
library package; strict comparison also checks JEDEC QP. These checks
establish software behavior; physical programming
and readback remain separate validation.


## PAL32VX10 hardware

The DIP24 and PLCC28 descriptions share a 152-row, 64-column array with
independent register and physical-pad feedback. The AMD Programmable
Logic Handbook/Data Book (1988), pages 5-71, 5-73 and 5-78, defines the
XOR data path, bypass, control timing and numbered fuse map. Each cell
has one XOR product and an OR sum of 8 to 16 products, plus separate
output-enable and bypass products. The global synchronous-reset product
is row 0; asynchronous preset is row 151. All ten D registers power up
high. Ten selector fuses follow the array.

The output polarity selector chooses Q or Q-bar before the live bypass
mux. Bypass selects the XOR data directly, and both paths pass through
an inverting pad driver. Bypass never removes storage or prevents a
clock edge from capturing data. Fixed Q-bar feedback is independent of
polarity, bypass and output enable; pad feedback observes the physical
pin, including an externally driven disabled output. Numbered aliases
refer to the same ten registers. The DIP and LCC interfaces retain their
paired column/polarity conventions for those aliases.

The generated images retain revision 10 and all register, pin, connection
and compatibility records. Initial term capacity becomes 152, inactive
PROM width becomes zero, the empty fitter argument is omitted, and the
plot covers every one of the 9,738 fuses. PLCC unconnected pins receive
separate input-line IDs and matching capacity. Pin 19's inverted register
feedback uses column 45, matching the physical array and the native
reader correction. Archival descriptions remain unchanged; the regression
permits only these explicit byte changes.

`devpal32vx10` checks normalized dataflow, metadata identities, malformed
models, complete plots, compiler maps, capacity boundaries and both ABS
and JEDEC simulation. `csim_pal32vx10` constructs independent raw maps to
exercise physical rows and input literals, register and pad feedback,
bypass, enable, reset, preset and shared arbitrary register preloads.
Decoder admission requires an exact device name and matching library
package. Since the registers physically remain present under bypass,
equivalence uses `--sequential` even for a design that always bypasses
its registers; no state-elimination optimization is implied.


## PLS151 bidirectional gates

`pls151.dev` describes the DIP20 PLS151: six dedicated inputs, twelve
bidirectional pads, twelve single-product data gates and three shared
control gates. The [Signetics 1989 Programmable Logic Devices Data Manual](https://bitsavers.trailing-edge.com/components/signetics/_dataBooks/1989_Signetics_PLD.pdf),
pages 4-3 and 4-4, supplies the package and gate diagram. All 564 fuse
coordinates agree with the manufacturer's standard-table conversion.

Data rows 0 through 11 drive pads 7, 8, 9, 11 through 19. Control rows
14, 13 and 12 govern consecutive groups of four pads. Each NAND control
feeds an active-low buffer enable, so a true product enables the group.
Direction bits 552 through 563 independently disconnect each buffer when
set. Polarity bits 540 through 551 select NAND at zero and AND at one.
Feedback comes from the physical pad, including externally driven inputs.

Revision becomes 1, initial term workspace becomes 15 instead of 70,
inactive PROM width becomes zero, and the empty argument is omitted.
All other pin, node, extension, control-link and compatibility bytes match
the archive. Complete fuse plots show every bit. Generated H/L uses the
manufacturer's `*T` and `*BI` fields; its three control records are labeled
`D2`, `D1`, `D0` for physical rows 14, 13, 12. The earlier catalog's `*P`,
`*D` and `*B` form is retained only in the archival source. Generated H/L
round-trips through the manufacturer converter without changing a fuse.

`devpls151` audits those exact byte differences, reordered metadata,
native-reader idempotence, malformed models, complete compiler maps,
plots and H/L fields across default, standalone and archival libraries.
`csim_pls151` independently checks all input and control literals,
individual direction bits, every distinct physical-feedback pair,
fault addresses and equivalence counterexamples. Strict comparison
requires the exact DIP20 name, package and fuse count. Physical programming
and readback remain separate validation.

PAL16RA8's simultaneous asynchronous reset and preset bypasses the
register. The output follows the selected data sum while both controls
assert, but the retained register state is unspecified when they release.
`csim_ra8_bypass` checks this behavior, recovery by a clock or either
individual asynchronous control, and both output polarities. The source
is the National 1990 Programmable Logic Devices Data Book, pages 2-112
and 2-113.

PAL16RA8 feeds the physical output pad back into its input array. A
registered output therefore remains an external feedback input when its
buffer is disabled; an undriven pad is unknown. `csim_ra8_pad_feedback`
checks the ordinary signal name and explicit `.io` form, both phases and
polarities, and the complete compiled fuse map for every output pair.
The National 1990 Programmable Logic Devices Data Book, page 2-112,
shows the feedback connection after the output buffer.

## PAL16RA8 asynchronous hardware

`devices/families/ra8.dev` describes the DIP20 PAL16RA8 with eight
independent asynchronous cells. It shares the RA10 lowering backend while
retaining its own 64-row, 32-column array, preload input on pin 1 and global
output disable on pin 11. Each cell has one enable, clock, reset and preset
product followed by four sum products. The polarity XOR precedes D;
physical output and feedback observe the fixed output inverter. Simultaneous
reset and preset bypass the register, leaving its stored state unspecified.

The [National 1990 Programmable Logic Databook](https://bitsavers.computerhistory.org/components/national/_dataBooks/1990_National_Programmable_Logic_Devices_Data_Book_and_Design_Guide.pdf),
printed pages 2-112, 2-113 and 2-117, specifies these controls, startup and
all JEDEC addresses. The eight polarity bits are 2048 through 2055 in
descending output-pin order. Zero selects an active-low sum; one selects
active-high. Disabled pads remain physical feedback inputs. Preload loads
the inverse of each physical pad into raw Q independently of polarity.

Generated records retain active nodes and archival metadata. Reviewed
pin and connection corrections bind pin 1 to active-low preload. Other
reviewed differences are revision 1, a 64-row initial
workspace instead of 120, zero inactive PROM width, the documented low
raw-register startup, omission of the empty fitter argument and complete
fuse plots. Original catalog files remain unchanged. The other six RA10
hardware descriptions produce byte-identical images after backend reuse.

`devra8` checks exact record deltas, metadata transfer, every owned fuse,
independent compiled maps, complete plots and product-capacity boundaries.
`csim_ra8` exercises raw rows, both input phases and output polarities,
clocking, reset/preset, bypass, both enables, disabled-pad feedback,
preload and equivalence. Generated, installed and archival libraries are
checked through compiled ABS and JEDEC simulation.

## PLS157 register-enable banks

The native library reader corrects the reversed enable-bank addresses in
the `f157` interface. EA controls pins 13 through 16 at fuses 2106/2107;
EB controls pins 17/18 at fuses 2104/2105. These assignments follow the
Data I/O *Logic Diagram Package*, September 1990, F157 diagram on printed
page 49. The correction changes only the first fuse of the six register
enable records after checking the complete original bank layout. Already
corrected, incomplete and custom layouts remain unchanged, as do the
archival device sources.

`devpls157_enable_banks` checks exact reader changes, repeat loading,
record reordering and malformed-layout guards. Its 96 complete compiler
maps use explicit initialization fixtures to expose which selector the
compiler writes.

For PLS155, PLS157 and PLS159 register banks, a source `.oe` equation can
select always enabled, always disabled or the active-low dedicated input
on pin 11. Constants and expressions reduced to those choices are
supported; other expressions are rejected. The input's declaration
polarity is respected. All explicit requests for a bank must agree, and
one member's request also controls members with omitted `.oe` equations.
An entirely omitted bank retains its library initialization. B-pad enable
products remain independent. `pls_bank_enable` checks complete emitted
maps, shared-bank consistency, ABS simulation and JEDEC simulation. These
checks do not establish physical programming results.

`pls157.dev` now supplies the default `f157` image. Its six bidirectional
pads and six JK registers use all 32 shared products and eleven control
products. Bank A has four registers with shared-sum preset/reset; bank B
has two registers with separate preset/reset products. Their loads occupy
different control rows. The model keeps both bank assignments, raw-Q
feedback, physical-pad loading and the complement fold-back path explicit.
The original part's power-up state remains unspecified; simulation retains
the catalog's low-state convention and also accepts independent preloads.

The model retains every pin, node, connection and initializer record in
its original order, including compatibility metadata. Its six enable
addresses incorporate the existing reader correction above. Other reviewed
changes are revision 15 to 1, inactive PROM-width byte 12 to zero, product
workspace capacity 70 to 43, input-line workspace capacity 28 to 22 and
removal of one empty argument record. The input-line capacity is an ABI
workspace bound, not a physical row count; the interface uses lines 1–21.
The readable plot program exposes every fuse, includes complement generation
in the FC field and uses the documented bank-enable glyph meanings.

`devpls157` checks exact record deltas, metadata association after record
reordering, invalid models, full compiler maps, both native plots and ABS
and JEDEC simulation. `csim_pls157` checks all shared/control coordinates,
both bank control types, physical feedback and loads, mode selectors,
faults and sequential proofs with all 64 arbitrary shared initial states.

## PLS155 shared-array sequencer

`pls155.dev` describes the DIP20 PLS155: four dedicated inputs, eight
bidirectional outputs, four JK registers and a shared complement path.
The Signetics 1990 Programmable Logic Devices Data Book, pages 191–201,
supplies the logic and programming tables. The 32 logic products occupy
54-fuse rows: 32 ordinary literals, one complement input and 21 OR links.
Eleven 33-fuse control products follow. Remaining fuses select complement
generation, eight output polarities, four register modes and two bank
enables. Every one of the 2,108 positions has an explicit owner.

The registered pads expose inverted Q; internal feedback uses raw Q.
Each bank has preset, reset, load and output-enable controls. Preset wins
when both asynchronous controls are asserted. Load terms admit external
pad data while the output is disabled. Controlled mode folds the inverted
J result into K when FC is low; JK mode disconnects that path. The model
keeps these wired-OR inputs and selectors explicit. Bidirectional feedback
uses the physical pad after polarity and output enable.

Revision becomes 1, initial term workspace becomes 43 instead of 70,
inactive PROM width becomes zero, and the empty fitter argument is omitted.
All other archival records, record order and attached metadata remain
identical. The generated fuse plot covers every bit; H/L includes both
complement bits for FC, including the previously omitted fuse 2091. Its
bank-enable glyphs also distinguish unconditional enable (`.`) from
disable (`-`); the archival plot swaps those two programmed encodings.

The compiler interface retains its existing D/JK, preset/reset and output
control extensions. LA/LB loading is represented by the hardware model
and decoded from JEDEC; no new source-language load extension is implied.
The library's low startup is a simulation convention, not a guaranteed
silicon power-up state. Sequential comparison supports explicitly shared
arbitrary register preloads. Loading a floating disabled pad remains
indeterminate unless an external level is supplied; unstable complement
loops are inconclusive as well. Clocked unknown control overrides remain
conservative; electrical diagnostic preload voltages are outside the
logical simulation model.

`devpls155` checks exact raw record differences, reordered metadata, native
reader idempotence, malformed descriptions, complete plots and H/L fields,
full compiler fuse maps, capacity and ABS/JEDEC traces. `csim_pls155` uses
independent raw maps for every input coordinate, sum route, control gate,
polarity and mode, complement propagation, physical feedback, logical bank
loading, fault addresses and sequential equivalence counterexamples.
Hardware programming and readback remain separate validation.

### Shared sequencer decoder generation

PLS155, PLS157 and PLS159 use the retained hardware expression graph for
both library generation and JEDEC decoding. `decoder_pls.py` emits physical
product coordinates, pin columns, routed sums, selectors, register data,
output enables and asynchronous control priority. The C loader resolves
selectors and expands the graph into ordinary simulation frames. A private
expression feeding an endpoint is coalesced into that endpoint; this keeps
self-enabled pads in the established sampling phase. Physical product
addresses remain attached to the resulting frames for fault injection.

The selected library must match the generated interface's live pin, node
and connection fields. PROM address metadata in attribute byte 9 does not
participate: it is unrelated to this sequencer's package and unused by the
reconstructed runtime view. The ordinary reader's PLS157 enable-bank repair
still applies before matching. The standalone, default and archival library
forms are admitted; conflicting live fields are rejected. Graph pointers
exist only during loading, so sequential snapshots contain the decoded
frames and state rather than a pointer to the last loaded family.

A bank enable left pin controlled reads /OE (pin 11) through a control
term, like any array input, so the convention that an output enable no
vector drives enables (`jedec_design_bound()`) did not reach it: the
undriven input was unknown to the term. A design without pin 11 then
showed every registered pad as X in fuse-map simulation, although the
registers were clocked correctly, while ABS simulation left the outputs
enabled. `jedec_hold_undriven_enables()` now drives such a pin at its
enabling level in every vector that does not drive it, unless the .pld
file declares it; a declared pin left out of ORDER stays unknown, as it
is in ABS simulation. `csim_pls_oe` runs JK and D storage on all three
devices with pin 11 undeclared, driven and undriven through both
simulations.

`devdecoders_pls` checks independent graph coordinates and JK equations,
paired DL/graph mutations of columns, routed sums and selector encodings,
invalid graph rejection, library admission and alternating three-family
preload, asynchronous-control and snapshot transitions. The existing raw
map suites independently cover the physical fuse layouts and behavior.

## PAL23S8 observation

ABS simulation of `p23s8` applies the common OBS product to pins 13–18.
When asserted, each pad selects its associated inverted buried-register
state before output enable. Stored Q and dedicated register feedback are
unchanged; physical pin feedback follows the selected pad. An unknown OBS
value produces a known level only when both candidate levels agree. A
buried register omitted from the ABS file has unknown state when observed.
These rules follow the AMD 1988 data book, pages 5-172, 5-173 and 5-177.
The regression checks all six physical pairs, output polarity, registered
and combinational modes, common-control ownership and full JEDEC images.

The fixed registers on pins 14–17 always feed back from the physical pad.
ABS simulation classifies them as bidirectional, so numeric stimuli can
drive disabled outputs. This also applies when no OBS equation is present.
An undriven disabled pad has unknown feedback; enabling the output again
exposes the retained register state. Numeric stimuli still produce a
direction mismatch when the output actively drives the pin.

The configurable pins 12, 13, 18 and 19 retain a D register when their
outputs are combinational. Their `.dfb` references use that register's
Q-bar array path, independently of output polarity, output enable and
the live pad value. ABS simulation preserves this distinction instead of
using the combinational node's feedback polarity. The regression checks
all four cells, declaration and equation polarity, common reset/preset,
unknown data and disabled pads against complete emitted fuse maps.

## PLS159 shared-array sequencer

`pls159.dev` describes the original DIP20 PLS159: four dedicated inputs,
four bidirectional combinatorial pads and eight JK registers in two banks.
The Signetics 1987 PLD Data Book, pages 4-47 through 4-56, supplies the
logic and programming tables. The Data I/O 1990 Logic Diagram Package,
page 50, independently labels the selected fuse coordinates:
bank A (pins 12-15) uses fuses 2104-2105, and bank B (pins 16-19) uses
2106-2107. The 32 shared 54-fuse logic rows and eleven 33-fuse control
products account for every literal and routing crosspoint. Register mode
bits occupy 2092-2099; the four combinatorial polarities occupy 2100-2103.
The complement generation fuse is 2091. All 2,108 fuses have explicit owners.

Each four-register bank has dedicated preset, reset and load products.
The model retains preset priority, rising-edge JK storage, inverted-Q
outputs, internal raw-Q feedback and physical-pad loading. It reuses the
PLS155 array and register abstractions without changing PLS155 images.
The original PLS159 does not specify a power-up state; the retained low
startup is a simulation convention. No guarantee from later part variants
is implied. Electrical diagnostic preload voltages remain outside logical
simulation. Ambiguous clocked controls remain conservatively unknown.

The reviewed archival differences are revision 19 to 1, initial term
workspace 70 to 43, zero inactive PROM width and removal of the empty fitter
argument. Record order and all other bytes, including attached metadata,
remain unchanged. Generated plots cover every fuse, include the FC link
at 2091, and distinguish unconditional bank enable (`.`) from disable (`-`).
The archival H/L plot omits that FC link and interchanges those two glyphs;
the archival source is preserved.

`devpls159` checks exact record deltas, metadata attachment, malformed
models, complete compiler maps, both plot formats, shared and control
product capacity, and ABS/JEDEC behavior through default, standalone and
archival libraries. `csim_pls159` independently checks every row, literal,
sum and control route, both register modes, bank enables, physical feedback,
loads, asynchronous controls and physical-product faults. Sequential
comparison checks all 256 shared arbitrary register preloads and definite
counterexamples for each register. Floating loads and unstable complement
loops remain inconclusive. Programming and readback are separate validation.

## PAL23S8 hardware

`pal23s8.dev` describes the DIP20 PAL23S8: a 135-by-46 AND array, eight
output cells, six buried D registers and 24 selector bits. Four output
cells select registered or combinational data independently of their
pad/register feedback choice; the middle four have fixed registered
outputs and physical-pad feedback. All registers share the pin-1 clock,
asynchronous reset and synchronous preset. OBS selects inverted buried Q
on pins 13–18 before the individual output-enable buffer.

The numbered fuse map follows the Data I/O Logic Diagram Package (1990),
pages 184–185, and the AMD 1988 data book, pages 5-172, 5-173 and 5-177.
Buried-register identities follow physical observation pads and product
rows, independently of diagram-local node labels. Every fuse has one
owner. Generated arrays, selector records, pin functions and control
connections preserve the existing compiler interface. `p23sv8` is not
included in this model.

The exact record audit permits only revision 6 to 1, inactive PROM data
width 8 to 0, product capacity 140 to the physical 135 rows, removal of the
empty fitter record and a complete generated plot. Compatibility bytes,
including node metadata, are attached by identity; archival files stay
unchanged. The plot covers all 6234 fuses once.

PAL23S8 emits decoder controls alongside its library image. Register, mux
and product objects supply the selected output and enable polarity,
feedback selection, product spans, clock pin and observation source. The
loader binds the complete live interface before creating private retained
registers; it allocates their connections from the existing resources.
Canonical and archival images remain accepted, including reviewed
metadata differences. Changed live rows, selectors, feedback columns or
connections require matching regenerated decoder tables.

`devdecode_pal_sequence` checks both generated artifacts, a complete
feedback-pair reassignment, unchanged outputs after invalid source,
load-only simulation, sequential comparison and structural admission.
The model validates feedback coverage and pair ownership rather than
duplicating the source column assignments in its validator.

Named JEDEC simulation retains all six physical buried registers. An
unused register has decoded constant-zero D, so a clock establishes its
state; an ABS file that omits that register still reports unknown state
when OBS selects it. Silicon power-up is unspecified. Both paths retain
the catalog simulation convention of raw Q low at startup.

Combinational output with register feedback retains Q separately from
the live pad. `jedcompare --list-state` identifies those feedback
registers as R27, R28, R29 and R30 for pads 12, 13, 18 and 19 respectively.
Names remain stable when only a later cell uses retained feedback.
Simulation and sequential comparison share the same decoded cells.
The regression proves equivalent data implementations from configured
startup and eight shared initial assignments of R28–R30, with other
registers held at zero. This is a bounded preload check, not an exhaustive
proof over every fourteen-register initial assignment.

`devpal23s8` checks strict archival deltas, metadata attachment, all fuse
owners, complete generated plots, 108 independently predicted compiler
maps across default/model/catalog libraries, both simulation paths and
128 capacity boundaries. `csim_pal23s8` checks every product row and
dedicated input literal, output/feedback/OE selector combinations,
physical and retained feedback, common controls, malformed profiles and
sequential counterexamples. The observation regression also runs with
JEDEC input, retaining its separate missing-ABS-state expectation.
The hidden-feedback regression also runs its 128 compiler maps and
3,584 vectors through JEDEC simulation, including disabled-pad drive.

## PAL12P10 dedicated sums

The DIP24 and PLCC28 PAL12P10 interfaces share the existing large polarity
PAL model. Twelve inputs feed twenty 24-column product rows, with two
products per output and ten independent polarity bits at 480 through 489.
One package map supplies the PLCC pin numbers and four unconnected pins.
The compiler generates resource IDs and counts from these declarations.

The generated images retain all input columns, product addresses, output
choices and compatibility metadata. Deliberate changes match the other
large polarity PALs: revision 7 becomes 1, initial term capacity becomes
20 instead of 40, inactive PROM width becomes zero, and input line IDs
follow physical pin order. There are no connections using those IDs.
The empty fitter argument is omitted and the generated plot labels every
physical output, product row and polarity bit. Archival sources are intact.

The family regressions compare complete independently encoded maps for
every input and both polarities, verify capacity and overflow, and compare
the archival and generated compiler outputs. The shared JEDEC decoder
admits both package names; its tests cover every row and literal, all 1,024
output-polarity combinations, ABS and JEDEC simulation, and equivalence
counterexamples. These checks establish software behavior.

## Native graph lowering

The native graph backend separates shared array geometry, product allocation,
function alternatives, literal paths and control nets. Resource numbers and
ordinary workspace counts are generated from named declarations. Explicit
legacy workspace limits and zero-origin allocation preserve the native ABI
where its initial allocation differs from the number of graph resources.
Ordered resource views preserve first-match behavior, including when reusable
fragments reopen a cell or control net.

The backend distinguishes interleaved AND/OR rows from the separate planes
used by native writer modes 0, 1 and 2. Output OR operands are relative
column offsets; placement-only group operands remain separate. F502 clock
products use an alternate literal view of their physical AND array,
although their native placement mode matches the fixed-selector code. Split macrocell encodings store their
low-bit pattern and address gap separately; the gap is the distance skipped
after the first selector bit, not a source-pin number. Compiler-only address
ranges require bounded, documented contracts and are excluded from physical
array ownership claims. This keeps unresolved operands explicit rather than
silently declaring them padding or additional hardware.

`devnative_graph` checks generated identities, ordered alternatives, shared
row slicing, both AND/OR layouts, split selectors, zero-origin cells,
workspace limits, control references and malformed descriptions. It does not
claim silicon validation or add a generic JEDEC simulation decoder.

### IFL arrays and storage families

The 22 `native_ifl_*.dev` sources cover all 32 IFL catalog entries, including
their DIP and LCC variants. Whole-cell and control-net templates share the
register, output-enable and selector structure; array slices derive product
addresses from row geometry. Package variants retain their distinct pin
paths and ordered function choices. All source images match their archival
images byte for byte, including capacities, inactive operands, sentinels and
plot programs. There are no deliberate binary differences in this cohort.

F502 declares its 16 by 26 clock array separately from the 144 by 160 main
array. The clock products select alternate literal paths, including internal
state and dedicated clock inputs. PLD9000 declares 200 shared rows with 190
AND columns and 100 OR columns; the native compiler accepts the resulting
290-column row. Its row buffer also covers the maximum 510-column width
representable by the two independent byte-sized fields.

F501 retains the unresolved product operand range `[13782, 13918)` in a
bounded compiler address contract because it overlaps the main array ending
at 13872. This preserves its native placement operands without claiming a
second overlapping physical fuse array.

`devifl_graph` checks all 32 complete images with the native reader and
compares six frozen compiler cases per device across default, standalone
model and archival libraries. These include four expected term-capacity
rejections. F502 also has independently constructed complete maps for every
D cell and both literal phases on its two final clock inputs. MAPL128 and
MAPL144 exercise native ABS output: their JEDEC output still requires the
separate `mapl2jed` postprocessor. ABS comparison ignores only the copied
library directory flags and image file offset. Simulation decoder support
does not change with this source migration.

### Native P-series mode constraints

The PAL10P8V, PAL12P6V, PAL14P4V and PAL16P2V interfaces generate their
fixed mode constraints from their native-fabric declarations. Physical
arrays and polarity selectors identify the writable fuses; initialization
fields outside those regions supply the required mode encodings. Product,
polarity and mode fields must cover the entire fuse map. The decoder uses
the generated device identity and conditions, and checks the loaded live
library records before using their product and polarity descriptions.
The four archival images remain byte-identical. `devdecode_pal_v` checks
paired generation, changed mode encodings, archival and metadata admission,
live-record rejection and load-only simulation/equivalence; the existing
`csim_pal_polarity` oracle independently covers every product/literal pair,
output-polarity combination and fixed-mode rejection.

The PAL16P8V, PAL16RP4V, PAL16RP6V and PAL16RP8V catalog views use the
same generated constraints. They keep the PAL16P8/RP4/RP6/RP8 array and
give every output two mode bits, 2048+3i and 2049+3i, which are zero in
every view, followed by its polarity selector at 2050+3i: 2072 fuses in
all. Their cells may be registered as well as combinational, and their
output enables are product terms without fuses of their own; the
register views are read from the live library records like the
combinational ones. No document gives the register power-up state of
these views, so registers start unknown. `jedcompare --sequential` is
therefore inconclusive unless both sides receive register preloads (from
`--list-state`). `csim_pal16v` checks every data row with both literal
phases and polarities, enable products, registered and pad feedback,
rejected mode bits, the generated mode table and live-record rejection.

The GAL18V10 has an entry in the same table. Its 3540 fuses are the
96-by-36 array, two selectors per output and the 64-bit signature, so no
mode fuses are fixed; the entry binds the interface name to the live
library records, which drive the decoding of its cells, enables, shared
reset and preset and feedback. A library whose records differ is
rejected. `csim_g18v10` checks every sum row with both literal phases in
all four cell modes, enable rows, reset and preset, registered and pad
feedback, the optional signature, sequential equivalence and the binding.

### Native logic arrays and package views

The 32 native logic interfaces in `native_logic_*.dev` use shared physical
or compiler array geometry, named product slices, state-function alternatives
and package-specific signal paths. These cover the EP families, F48N22,
F529, G18V10, GDS22, PAL22IP6/32R16/64R32/14R21, M16V8 variants,
PC224/508/960, PLX448 and XL78C800. PLSI1016LD4 moved to the ECL storage
family. Family templates reuse
complete cells and control nets, including arithmetic for repeated row and
selector locations. M16V8 output-enable products use the all-literal view
of their shared interleaved rows.

M16V8 also generates its JEDEC decoder tables from those validated
declarations. Named arrays and product slices determine the physical row
stride, literal width, cell row groups and OR-bank columns. Output and
register alternatives provide the mode selectors; configuration defaults
outside writable controls, product rows and the signature define the fixed
mode bits. The simple mode's separated selector bits remain explicit.
Both output-bank views are retained even when one mode uses only one bank,
so an extra OR connection cannot silently route a term into another cell.

The three fixed modes are checked against their generated live-data
bindings before decoding. The automatic interface resolves to those modes;
selecting only that interface for a standalone library does not include its
alias targets. Decoder pointers are used only during loading. The existing
`csim_m16v8` raw-map oracle covers the interleaved rows, input phases,
registers, disabled pads, faults and sequential comparison. `devdecode_m16`
checks source-coupled generation, full archival-image admission, metadata
compatibility, changed-wiring rejection and load-only simulation/proofs.

Apart from the reviewed 85C508 power-up state (see "Intel 85C508
decoder latches"), there are no emitted-image differences for these 33
entries: all section records, priorities, workspace capacities, initialization and formatting
programs match their archival descriptions. EP1200 retains the unusual
7551-starting product operand in an explicit compiler address contract;
it overlaps the neighboring array and is not claimed as an independently
validated physical region. Other out-of-map placement operands likewise
remain explicit and bounded. This conversion does not resolve those
placement contracts or add JEDEC decoders for every listed architecture.

`devnative_logic` compares every standalone and default image against the
archive, allowing only that byte, exercises all 33 through the native library reader, and compares
complete compiler maps and diagnostics across all three libraries. Its
cases cover input literals, physical and buried output functions, polarity
choices and constant equations. Existing `csim_m16v8` coverage separately
checks independently constructed maps, simulation and sequential behavior.

### Native PAL arrays and control cells

The eleven `native_pal_*.dev` sources cover 32 PAL interfaces with shared
literal arrays, product slices, complete cell and control-net templates, and
package views. Apart from the reviewed TIEPAL10H16ET6 polarity correction
(see "TIEPAL10H16ET6 ECL latches") and the `.iockmux` view added to pin 16
of `p7c335` (see "CY7C335"), all emitted images match their archival
images byte for byte, including ordered function choices, workspace capacities and plot
programs. P7C330, P7C331, P7C332 and P7C335 allocate their global output-enable
cell at compiler identifier zero using `compiler_workspace { cell_origin = 0 }`.

`devpal_graph` checks the other 29 images, 438 frozen complete JEDEC maps and 12 expected
term-capacity rejections across archival, standalone and default libraries.
The maps include those of `p7c335`, which are the same through its archival
and its generated image.
The source migration preserves native compiler behavior. Of these
interfaces only the TIEPAL10H16ET6 views have a JEDEC decoder.

### Shared PAL and ECL decoder tables

The 24 SP/RSP and S/RS interfaces and four PAL10H20P8/G8 package
interfaces share their validated bank models with the JEDEC loader.
Generated tables supply AND slices, separate OR matrices, connection
polarity, exclusive/shared routing, cell selectors, literal routes and G8
latch gates. S/RS startup follows the declared low raw-Q state; SP/RSP
and ECL latch startup remain unknown. The RS4 MLCC trailing unused range
also defines the accepted shorter JEDEC map. All emitted DL images are
unchanged.

Admission retains active selectors, columns and connections. Completely
inert sharing=2 compiler assignment guards have no simulation function;
only their array/pin annotations are ignored. This admits the six older
RS8/RS10 descriptions with stale guard endpoints. The G8 PLCC description
labels its two gate inputs as clock inputs; those exact selector-free
rows are admitted when their physical pins and both columns match the
model. Their explicit latch-enable connections still have to match.
Neither rule admits changed live controls or neighboring malformed rows.

`devdecode_plane` checks independent numeric geometry for all 28 entries,
standalone/default/archival admission, metadata and malformed-library
boundaries, and source column changes in both generated tables and DL.
Compiling those modified models moves exactly the expected two JEDEC
literal bits. Existing raw-map suites cover shared and exclusive routing,
full bank boundaries, polarity, both ECL latch gates, feedback, startup
and separately preloaded sequential models.

### PLA and direction-control decoder tables

PLS100, PLS153, PLS161 and both PLS173 packages lower their shared AND/OR
planes to the same generated bank descriptors. The tables carry physical
row stride separately from literal width, plus output routing columns,
polarity selectors, per-pin enable products and global enable pins.
PLS151 uses fixed one-product banks with its declared direction muxes and
three shared enable products. No device-name or fuse-count arithmetic is
needed to locate these controls.

All six canonical and archival interfaces pass the common semantic binding
without additional compatibility exclusions. The generated DL images are
unchanged. The loader expands interleaved row widths only in its execution
copy so physical stuck-fault addresses retain their established meaning.

`devdecode_pla` checks independent geometry, selectors and controls in the
generated tables, all library forms, renamed compatible entries and live
geometry/selector/link rejection. Source literal-pair mutations change
both generated artifacts and exactly two compiled JEDEC bits. Existing
raw-map suites cover every product and destination, polarity, bidirectional
pad feedback, enable and direction controls, as well as physical fault
addresses across the complete interleaved arrays.

### Fixed ECL decoder tables

Sixteen fixed sum, complementary-output and storage interfaces lower their
validated products, muxes, package maps and register triggers into decoder
tables. This covers the P4/P8/C4/PE8 sums, RD8/RD4/LD8 package views,
LD4 PLCC, PLSI1016LD4 and RM4/LM4 controls. The two TIEPAL10H16ET6
packages add entries generated from their native graph descriptions. Local and common clocks, transparent-low
latch gates, asynchronous reset and low-level output masks come from the
hardware expressions. Combined register clocks derive from `any(...)`;
combined latch gates derive from `all(pin_low(...), pin_low(...))`.

The JEDEC loader copies the control pins and latch/mask semantics into
each model's cells before binding. These values follow the model during
sequential state switching; no generated-table pointer becomes persistent
simulation state. G8 latch cells use the same cell metadata. Non-ECL and
VSIMA cells start with neutral metadata. Simulation from an absolute file
of a device with an ECL table takes the same latch gates and output masks
from the table entry of that name (when its fuse and pin counts match the
library entry), instead of lists of device names.

All sixteen archival descriptions are admitted with three narrow rules.
Unique ARRAY records are looked up by resource ID, so their placement
among function records is immaterial; function priority remains ordered.
Selector-free dedicated latch gate records may use the clock or latch
label, and matching source connections may use either role. Both roles
bind the same declared physical gate, including the LM4 common gate.
Finally, RM4 common-clock targets are a set of distinct storage endpoints:
their order within that group does not select a different clock. Only
those targets are sorted for admission, with unique endpoints required.
Changed columns, geometry, selectors, gate operands, duplicate resources
or targets remain errors. A known interface name cannot select another
hardware model with the same fuse and package counts. Renamed standalone
images are accepted only when their complete live structure matches a
generated descriptor; a suffix alone does not add another package.

`devdecode_ecl` checks independent numeric coordinates, all library forms,
actual simulation with reordered ARRAY/clock records, malformed nearby
records and a package-clock source mutation reflected in both generated
artifacts. A native replay helper alternates LM4, RD8, RM4, G8, HD and
GAL22V10 models in both load orders, with different preloads, local and
common clock events, disabled outputs, reset and restored snapshots.
Existing raw-map suites cover all output polarities, package gates,
unknown controls and the ECL output-mask behavior. All emitted DL images
remain unchanged.

## JEDEC readback and source writers

`src/sim/jedload.c` reads a JEDEC image with the shared reader. The
strict policy is per call. The map provides the geometry and metadata
for device selection. Recognized programmer names resolve to existing
device mnemonics before mode selection. In particular, a V8 family name
selects the package family and the configuration fuses select the mode.
The supplementary fixed PAL entries are in `devices/pld`. Register a
new interface in the manifest and its hardware family, regenerate the
library and decoder tables through the normal CMake build, and run
`devdefault`, `devpal_fixed` and the catalog tests.

`src/sim/export/graph.h` describes the owned logic used by the portable
writers. Nodes 0 and 1 are constants. Pad reads, data, enable and
register feedback have separate identities. The XC9500 and ATF150x
decoders supply gates directly. Other families use the equation
adapter. A writer must check the operations it can represent before
emitting output. In particular, truncated equations are unsuitable
for rebuilding a design. Graph JSON is a diagnostic view of the
digital model, without a promise of programming-file reconstruction.

The counted sequence API uses one-based positions. Obtain a borrowed
`sim_seq_view_t` with `sim_seq_view` after `sim_jed_seq_load_n`, then
allocate `npins + 1` bytes for each vector passed to `sim_seq_step_n`.
Allocate the two state buffers with `sim_seq_state_size`. Resolve ball
names separately with `sim_seq_ball`. The legacy truth table and
loaders retain their 256-slot ABI. Large XC9500 package models bypass
the legacy one-byte package count. The XC9500 simulator retains its
own hold, keeper and register state across transitions.

### Classic matrices

`src/sim/classic.c` checks the library entry's package and fuse count,
binds physical pins and column pairs, and finds the starting row of
each eight-product sum. The next two rows supply clear and either OE
or local clock. Each cell has five architecture bits. The EP1800
entry uses four 12-cell quadrants, with local feedback and global
columns. The POF reader checks packet lengths, bank dimensions, lane
masks, the configuration range and CRC before unpacking the parallel
crosspoints. The matrix decoder receives the same fuse order for JEDEC
and POF. `tests/jedsim_classic.py` constructs an EP610 in both formats
and exercises a compiled design for each of the five catalog layouts.
The EP1810 PGA uses the same array indices as the J-lead package.
Walk the two outer rings in bottom view from F2, skipping the corners,
and rotate 180 degrees for the opposite 34 pads. Compare pin roles
with the Altera Classic EPLD Family Data Sheet, Table 32, p. 785.
`tests/jedsim_pga.py` checks four independent clocks, the data input
and registered outputs across the four quadrants. The package mapping
does not qualify placement or nonfunctional programming settings.

### MAX 7000

`src/shared/max7.c` binds each POF order code and bit count to a pad
map. Enabling one output at a time identifies the package position
of each bonded cell. Selecting a single PIA switch and reading the
resulting product identifies a pin or a macrocell feedback path.
A pin count alone cannot distinguish these layouts.

Five 88-bit products per cell precede the 13, 14 or 15 control bits
per cell for S, AE or B respectively. In `src/sim/max7000.c`, each LAB
has 36 input lines. On 32- and 64-cell parts the four groups of nine
lines permute the same base pattern. Larger parts have a selector
per buffer followed by a two-by-two switch. Resolve all buffers
before selecting the local or paired line. Allocate all feedback
nodes before reading products so a source can follow its consumer
in the file. Reject conflicting sources and inactive feedback.

An unbonded PIA source is harmless until a product selects it.
An idle cell can supply an inverted shared expander without driving a
pin. A shared expander can read other expanders of its LAB, as
Quartus II EPM7512AE fits and MAX+PLUS II fits of chained EXP buffers
on S, AE and B parts chain them; a loop among expanders is refused.
Direct data uses the second product alone, even when the control
word also sets the bit used by parallel expanders. Only donor cells
extend the following sum. On 256-cell dies the primary clock uses the
first dedicated input in the pad map. Smaller dies use the fourth.

S, AE and B pads occupy six, seven and twelve bits respectively.
The three-bit enable field starts at bit zero, four or three within
the pad; on AE and B its bits are in reverse order. The other pad bits
hold slow slew (bit 3 on S, bit 0 on AE and B) and open drain (bit 5
clear on S, bit 2 on AE, bit 1 on B). On the 512-cell die one more
bit follows the enable field: set, it selects enables 7 to 10 by the
field's low two bits. MAX+PLUS II also sets it on an unused pad,
Quartus II leaves it clear; an unused pad reads the same either way.
Decode JTAG reservations by die and package,
including the separate 208-pin layout for 256 cells. A reserved pad
whose enable field reads always-on is the JTAG port: its cell, if
used, is buried. Check the remaining options before admitting a pad
or a product allocation.

The six global enable selectors are a selector of the selector width
and an inversion bit; on B two more bits follow each, which every fit
leaves erased. The second global clock is GCLK2 or GCLK1 inverted for
the whole device, chosen by bit 26 from the end on S and bit 35 on AE
and B. On AE and B a clear cell bit 13 makes the register power up
high; the last bit of a B cell stays erased. The cell settings have the
same meaning on all three families, but each family accepts only the
settings seen in fits of that family, so AE and B accept fewer than S.
Quartus II fits of S and AE parts showed 14 settings that MAX+PLUS II
does not produce. Quartus II 13.0 fits of three EPM7512AE designs added
16 combinations of controls the other fits had shown separately. Ten of
them, D and toggle registers on GCLK1 with clock enable (with or
without a product clear, inverted or through the XOR input), MAX+PLUS
II also produces, alike on S, AE and B, so every family accepts them.
The other six are registers on a product clock without bit 12;
MAX+PLUS II sets bit 12 for the same registers.
Quartus II 13.0 fits of probe designs on S parts of 128 and 160 cells,
AE parts of 128 and 256 and B parts of 128 and 512, each replayed
against its design, show 52 settings alike on all three families, so
every family accepts them. Twelve of them S fits had shown before
(ten of them AE fits too), five only EPM7512AE fits, and 35 no fit:
D and toggle registers on GCLK1, on the second global clock or on a
product clock, with the global or a product clear, a product preset
or both, or a clock enable, with sums of one to five products, plain,
inverted or through the XOR input, and toggles with a preset or the
global clear. Quartus II refits of recovered EPM7160S projects showed
three more on the second global clock: a toggle register with clock
enable (0108), an inverted D register with the global clear (0241) and
an inverted toggle register with a product clear (0304). Probe fits on
the same six parts, each replayed against its design, show them and
two neighbours (0305, 0308: inverted toggle registers with a product
clear or none) alike on all three families, so every family accepts
these five too. Quartus II images of the max7 corpus (Quartus II 3.0
to 13.0, S parts and one EPM7064AE) used 38 more that no fit had shown
on their family, among them product-clock registers with a product
clear and preset or the global clear, registers on the second global
clock with a clear, a preset and an enable, and registers on GCLK1
with the global clear and an enable. A probe design of those forms,
fitted to the same six parts and replayed against its design (200,000
output samples each), shows the 38, one more (1249) and 016d alike on
all three families, so every family accepts these 40. A second probe
design (the global clear with a product clear, data through the XOR
input, inverted toggles), fitted and replayed the same way (120,000
output samples each), shows six more (0207, 020c, 0215, 1149, 124d,
1304) and three that were accepted on some families only: 0329 (AE),
026d (S) and 032d (S and AE). Every family accepts these nine too. Two
more probe designs, fitted and replayed the same way, take the rest of
the Quartus II 13.0 forms of the corpus: counters on either global
clock with the global clear, toggles whose term is the complement of
one product, registers that always toggle on a product clock with a
clear and a preset or the global clear, D registers of one product or
through the XOR input on a product clock, inverted and XOR sums on
GCLK1 with the global clear, and registers on a constant clock that
hold what their clear and preset gave them. They show twelve more
(014d, 01bf, 01ef, 022f, 026b, 033f, 034d, 036d, 1240, 1243, 124a,
134d) and three that were accepted on some families only: 006d and
0169 (S) and 01af (S and AE), alike on all three families, so every
family accepts these 15. Of the other Quartus II settings, two stay
on S and AE and four on S.
MAX+PLUS II 10.2 S images of the max7 corpus used 30 settings that no
probe fit had shown: D and toggle registers on either global clock or a
product clock with a product clear, a product preset, the global clear
or a clock enable, plain, inverted, through the XOR input or as direct
products, and combinational sums with a shared expander in row 0.
Control probes of
those forms, fitted by MAX+PLUS II 10.2 to S, AE and B parts of 32 to
512 cells and replayed against their designs, show all 30 alike on the
three families, so every family accepts them.
`max7fit` takes first the settings of all three families on AE and B,
and on S also those of the earlier Quartus II S fits. Where those fail
(nodes numbered for their cells, or its second try) it also takes the
ten GCLK1 settings, those of the Quartus II probes and the 30 of the
MAX+PLUS II corpus probes, which fits of all three families have
shown.
MAX+PLUS II 10.2 fits of control probes (both global clocks, inverted
and product clocks, clock enable, global and product clear, product
preset, toggle registers, the six global enables, parallel expanders,
cross-LAB feedback, open drain, slow slew, the turbo bit and JTAG pins
as I/O) on S, AE and B parts of 32 to 256 cells supplied these
settings; they are replayed outside this repository.

`tests/jedsim_max7000.py` exercises both ends of the array on every
package, including paired switches on larger dies, direct products
and registered paths on 256-cell devices. An EPM7032SLC44 test feeds
a registered output in LAB B from buried logic in LAB A. The same
cell also uses three modes from a fitted EPM7064SLC44 image: a D
register with product clock and clear, an inverted toggle register,
and an XOR output. EPM7032AE and EPM7032B images from the same fits
use the second global clock as GCLK2 and as GCLK1 inverted, power up
high, enable the last-LAB output through the second global enable and
drive it as an open drain; an EPM7064SLC44 image enables it through
the fifth position of the first enable selector, pin 11. The ten
GCLK1 settings, the 121 of the Quartus II probes and the 30 of the
MAX+PLUS II corpus probes are decoded on all three families, and the
two Quartus II settings of S and AE on EPM7032S and EPM7032AE and
refused on B. A toggle register with clock enable and a product preset (119f)
runs a vector sequence on all three families. A chain of two shared expanders
feeds a sum on all three families, and the 512-cell unused pad reads
the same with the bit after its enable field clear or set. Each comes
with a neighbouring encoding that is refused.
Fitted traces cover EPM7032S LC44 and TC44, EPM7064S LC44 and
EPM7128S LC84 and TC100. These comparisons check logic levels,
including high impedance, without qualifying timing or placement.

### MAX 9000

The tag-17 stream maps five 114-bit products per cell, then 24 mode
and switch bits per cell. These are followed by 198 LAB line options
per LAB, 41 bits for each side pad, 48 for each column pad and 87
global bits. EPM9320A adds a 16-bit user field.

**Routing.** The decoder works back from each sink to exactly one
driver.

- **LAB lines 0 to 32.** Each line picks one of 96 row channels through
  six options. Option k covers channels 16k to 16k+15.
- **Row channels.** Cell m of column c owns channel
  12(m div 2) + 5(m mod 2) plus a column offset between 0 and 4.
- **Column channels.** A cell drives column channels 3m to 3m+2.
  - Its other switches pass one of those channels into its own row
    channel or into an extra channel shared by a pair of cells.
  - The extra channels alternate between the two halves of the row
    in alternate columns.
- **Pads.**
  - Side pads read and drive row channels. Column pads use column
    channels.
  - Column pad output select i reaches channel (20i + p) div 7 for
    pad p.
  - Dedicated input j drives channel 58, 59, 70 or 71 in each row.

**Cell modes.** Bits 0, 3 and 7 remove the first, fourth and third
products from the sum. Bits 2 and 4 send the third and fifth
products to clear and preset. With bit 1 the second product feeds the
XOR. The XOR then takes the sum only with bit 9; without bit 1, bit 9
inverts the sum.

**Registers.**

- Bits 5 and 12 together clock the register from the fourth product.
  Otherwise the fourth product enables the global clock.
- Bit 6 selects the global clear. Bit 8 makes a T flip-flop.
- Bits 10 and 13 bypass the register.
- The first product of any cell with bit 0 can serve as an inverted
  shareable expander for the whole LAB.
- An erased product is true. A product with every input connected is
  false.

**Verification.** All of these rules come from MAX+PLUS II fits:

- pin-locked studies on all seven packages;
- the seven-package replay suite;
- eleven LC84 designs from public coursework repositories.

The decoded cell functions of 121 fits were compared with the
equations in each report for data, clock, clear, preset and enable,
on random values of their sources. Six of the 198 LAB line options never
occurred: option 2 of line 18, 1 of line 20, 3 of line 25, 4 of line
28, 0 of line 31 and 5 of line 32. Each of those lines was used at least 90
times with its other options in the fits. The
decoder refuses them, as well as any mode outside the verified list.

**Peripheral lines.** Eleven lines reach every pad: clocks CLK0 and
CLK1, output enables OE0 to OE6, and clears CLR0 and CLR1. Five global
bits per line select row channel 89 to 93 of one row. Cell 16 of each
LAB owns one of those channels.

| Line | Row | Global bits |
|------|-----|-------------|
| CLK0 | D | 16-20 |
| CLK1 | C | 21-25 |
| OE0 | C | 26-30 |
| OE1 | B | 31-35 |
| OE2 | A | 36-40 |
| OE3 | B | 41-45 |
| OE4 | A | 46-50 |
| OE5 | D | 51-55 |
| OE6 | C | 56-60 |
| CLR0 | A | 62-66 |
| CLR1 | B | 68-72 |

Bit 61 instead drives CLR0 from dedicated input 0, through bit 73
directly or bit 74 inverted. Bit 67 drives CLR1 from dedicated input
3, through bit 83 or 84 inverted. Bits 73 and 74 also carry the
global clear of the cells.

**Pads.**

- Bits 0 and 1 set make an input. Both clear make an output that
  always drives. Bit 0 alone enables the output while the line
  selected by bits 2 to 9 is low: CLR1, then OE0 to OE6.
- Bit 27 drives the pad from the selected channel and bit 10 from
  the I/O cell register. Without an output select the pad drives low:
  open drain under an output enable.
- Bits 11 and 23 enable the I/O cell register. On an input it takes
  the pad, and its output replaces the pad on the input switch
  channel. On an output it takes the selected channel.
- Bits 19 to 22 clock the register on the rising edge of dedicated
  input 1, dedicated input 2, CLK0 or CLK1. The dedicated inputs pass
  through global bit 77 or 80, or inverted through 78 or 81.
- Bit 26 with bit 25 or 24 clears the register while CLR0 or CLR1
  is low. Bit 18 with one of bits 12 to 17 enables its clock while
  OE0 to OE4 or CLR0 is high. The register has no preset.
- Switch 29 of side pads 2, 4, 5 and 7 drives row channel 0, 2, 3
  and 7. Switch 30 of column pad 9 drives column channel 36.

**Clear and preset.** With both the clear and the preset product
true, a cell register is unknown, as in the MAX+PLUS II simulator.
It takes the other level when one of them is released. The global
clear may also be combined with a product preset (mode 0x00db).

**Peripheral verification.** 62 pin-locked MAX+PLUS II probes on
EPM9320RC208 and LC84 vary one source at a time. Two combined
designs were also fitted on all seven packages. A further 58 fits on
GC280 and BC356 crowd the 33 lines of one LAB with side pad, column
pad and remote cell signals. Their routing records gave eight more
LAB line options and the input switches of side pads 2, 4 and 5 and
column pad 9. Each fit matches its report equations, an Icarus replay
of the design source, and the MAX+PLUS II simulation of the fit.

`tests/jedsim_max9000.py` builds independent images. They cover the
direct paths and a routed design that exercises the following:

- pad and column inputs;
- the column-to-row and extra-channel switches;
- expanders, XOR, inversion, T flip-flops and product clocks;
- the global clear and an output enable from dedicated input 3.

A third design drives an output enable from a cell, drives an open
drain and a constant pad, and uses input and output I/O cell
registers with their clocks, clears and clock enable. A cell register
in it has a clear and a preset that can be true together. The tests
replay all three designs on all seven package models.

### Multi-array MAX 5000

The tag-7 POF reader checks each column group, row slice, mask and
reserved bit. A word holds the same product position from four, eight
or twelve arrays. EPM5192 uses little-endian 16-bit words. Matrix
rows restart at multiples of 64. The decoder concatenates their
populated regions into 128 positions per product, or 152 on EPM5130.
The 100-pin EPM5130 and 84-pin packages differ in bonded columns.

Dedicated input probes selected one polarity at a time. Enabling each
pad independently identified the output slots and grid positions.
Each cell has ten product rows: 0 is XORed with the sum of rows 1-3,
row 4 is the clock or latch enable, rows 5 and 6 are the active-low
preset and clear, rows 7 and 8 are the cell's shareable expanders and
row 9 is the output enable of a bonded cell. A cell with constant-0
preset and clear rows has no register. It is a latch unless row 4 is
constant 1.

The LAB array columns are, in order: 16 cell feedbacks (cell `c`
at column `31 - 2c` true, `30 - 2c` complement), the dedicated inputs
(true at odd columns), 32 expanders (expander `t` of cell `c` at
`2(15 - c) + t`, each the NAND of its row) and 24 PIA lines (true and
complement). Column 322 holds one clock mode per LAB. All of its fuses
programmed put every register of the LAB on the global clock pin,
with row 4 constant 0. Mixed fuses are refused. The fitter will not
place a global and a product clock in the same LAB.

The PIA packets, columns 448-487, hold one switch per LAB for each of
24 lines and each source. Switch bit `labs - 1 - k` serves LAB `k`.
Each source region pairs two LABs: the cells and pads of the first
LAB, then the pads and cells of the second LAB. The order within a
region was measured per die. Logic cells and I/O pins were locked in
place, and each was read in another LAB together with its own
dedicated-input literal. EPM5130 and EPM5192 lines alternately carry
a complement. The fitter compensates with the complement column, and
the decoder records which rows invert.

The test generator in `tests/jedsim_max5lab.py` exercises multiple LABs
in the same image and mutates individual fields with recalculated CRCs.
It also routes one output through a PIA line and one through an
expander. The bit count covers the ten products per cell, the clock
mode columns and the PIA switches. The POF has no corresponding JEDEC
fuse numbering.

### Single-array MAX 5000

The Altera container reader checks the CRC and packet boundaries
before `src/sim/max5000.c` reconstructs the JEDEC order. Columns
are interleaved by quadrant. One byte holds four or eight cells at
a common row and product index. Two eight-row slices hold dedicated
inputs and two banks supply alternating configuration bits. The
model checks all four copies of clock mode. Binary address probes
distinguished all 13,124 or 46,724 locations in each container.

Each cell XORs a product with a three-product sum. A pair of
active-low asynchronous controls selects a D register. The gate
row distinguishes a combinational output from a latch. The two
expander products are inverted before they feed the array. A
buried partner can replace its expander pair with pad feedback.
`tests/jedsim_max5000.py` checks all nine package choices in both
containers, including an inverted expander followed by an XOR.

### ispLSI 1000

The readback model uses the same package sizes and product counts as
the LSI fitter descriptions for the original parts. The E parts and
1048C have a denser routing pool. Read each twenty-column strip in two
passes, even columns first. Two GLBs share a strip. The active-low
switches in the centre select pad inputs or internal feedback. Follow
drivers inward from bonded pads, scheduling each GLB result once so
a register can reference itself.

Product 19 of a GLB drives either the register clear or an output
enable line. On the original die each megablock has two lines. Line 0
comes from the four lower GLBs and line 1 from the four upper GLBs, so
exactly one of the four may drive it. The 1048C sets a second fuse for
line 1; without that fuse a C die line is a global enable pin. The E
die shares eight lines across the device. Lines 0 and 1 are the global
enable pins GOE0 and GOE1, and line 7 − m is product 19 of GLB 6 in
megablock m. Each pad chooses a fixed or switched enable, the line,
and the polarity. On the E die the last m/2 switch
banks read the second half of the pads, counting down from the last.

Each I/O cell passes its pad to the routing pool directly or through
a register or latch. On the original die two fuses select the mode,
one the I/O clock line and one its polarity; the 1032 sets one more
fuse for stored pads. The E die keeps a four-fuse mode field, a
two-fuse line select and a polarity fuse beside each pad. A register
samples on the rising edge of the selected line and a latch is
transparent while it is low. The global reset clears both.

The I/O clocks IOCLK0 and IOCLK1 and the GLB clocks CLK1 and CLK2 take
a Y pin or an output of the clock GLB, the first GLB of the second
half. Their selectors sit on edge rows next to the clock GLB, and the
decoder keeps one table per die. On the 1024, 1032, 1048 and 1048C
two fuses code each I/O clock line; an unused line has its own code,
so a line without a source is refused. CLK1 takes Y1 or output 0 of
the clock GLB. The original 1032 gives the second half of its pads
their own pair of lines, coded like IOCLK0 and IOCLK1 with other
fuses: a stored pad with its line fuse intact takes the pair that
holds Y2, the clock GLB's output 2 and, with both fuses intact, Y3.
The E die selects on the fourth row; on the 1032E and 1048E a second
fuse selects the clock GLB for CLK1. There, as on the second half of
the 1032, the code that unused lines show can itself select a source:
Y1 for CLK1 and IOCLK0 on the 1016E, and the clock GLB for the I/O
clocks of the 1048E. An internal clock on the
E die is the first product of the clock GLB output's bank when that
product is diverted, otherwise the output itself. The 1016 and 1016E
take Y1 as a clock, on CLK1 or IOCLK0, only when the fuse that makes
Y1 the reset pin is programmed; the device then has no reset, and the
decoder leaves out the clears of the global reset. A code or source
that no fit has exercised is refused rather than guessed: the fitter
never put Y2 on the second-half IOCLK1 of the 1032.

Each I/O pad has a pull-up fuse in its field on the first row of its
GLB: fuse 8 or 11 on the original and C dies, fuse 3 or 13 on the E
die, intact for the pull-up. The E die adds the slew fuse next to it,
fuse 4 or 14, intact for the slow rate. The 1016, 1024, 1032, 1048 and
1048C have no slew control: the fitter's slew option changes no fuse
there. The dedicated inputs Y0 to Y3 have their pull-up fuses on the
edge rows, at places that differ between the dies, so the decoder
keeps a table per die. While Y1 of the 1016 is the reset pin the
fitter leaves its fuse intact whatever the option, and no fit has
shown a pull-up fuse for the reset pin of the other dies; the decoder
gives the reset pin none. A pull-up reads as a weak 1 on an undriven
input. The fitter sets these fuses from its project options only. A
fit with pull-ups off set no fuse for a pad that carried
`PLSI property 'PULLUP'`, and neither `PULL pin OFF` nor `SLOWSLEW`
changed its pad: the properties stop at the fitter's input, and its
pin table takes no per-pin value.

Package and reset references are the pin descriptions in the
[1996 Lattice Data Book](https://bitsavers.trailing-edge.com/components/latticeSemiconductor/_dataBooks/1996_Lattice_Data_Book.pdf).
The register fixtures in tests/jedsim_isplsi.py exercise the routing
pool, direct clock, asynchronous clear, product term enables, pad
mapping, input registers and latches, the I/O clock selectors of
the 1016, 1032 and 1032E, both halves of the 1032, CLK1 from the clock
GLB on the 1024, 1032, 1048, 1032E and 1048E, and Y1 as a clock on the
1016 and 1016E. Additional
all-pad probes exercise every bonded output and both PGA grids.
The register vectors are a functional test of the selected paths.
They do not qualify every possible switch or electrical mode.

Inputs 16 and 17 of a GLB take an output of the GLB itself or, with
code 0, the dedicated input IN(2m) or IN(2m+1) of megablock m; the
E die orders the feedback codes differently from the original die.
The 1048C can route outputs 2 and 3 of an even GLB j (0 and 1 of an
odd one) straight to cells 2j and 2j+1 of its megablock, past the
output routing pool; the fitter calls this CRIT. With its second fuse
set, a C die line takes product 19 of either half of the megablock.

### ispLSI 2000

The 2032, 2064, 2096, 2128 and 2192 and their A, E, VE and VL parts
share one GLB design. devices/readback/isplsi2000 holds one layout per
die (`DIE.map`) and the package bonding (`packages.txt`);
tools/isplsi2000.py turns them into the tables of
`src/sim/isplsi2000.c` at build time and checks that no two fields
share a fuse. The A, E, VE and VL parts of one die and package share
a layout. The VE and VL 2064 in 44-pin packages, the 2128 in 84- and
100-pin packages and the 2192 have dies of their own.

Each twenty-column strip holds two GLBs, one counting rows up from
the middle band and one counting down. A GLB has 18 inputs, 20
products and 4 outputs. Inputs 0 to 15 come from the routing pool
below the GLB rows; inputs 16 and 17 take a dedicated input, the
pad of an I/O cell of the megablock, or a GLB output, by a two-fuse
code. Products 0, 4, 8, 12, 13 and 19 can be steered away from their
sums: a steered product 0, 4, 8 or 13 is the XOR operand of its output,
12 a clock and 19 the clear or the megablock enable. Four groups of
products (0 to 3, 4 to 7, 8 to 12, 13 to 19) join the four sums by a
fuse per pair. An output takes the four-product fast path, its sum
or the XOR of its sum with the steered product or with another sum,
then passes a D register or not. The clock is Y0, Y1, Y2 or product 12
with either polarity; the register clears on the global reset, on
product 12 or on product 19.

The routing pool rows carry one fuse per GLB input for every source:
the pads of the I/O cells and the GLB outputs of the device, each
source reaching the upper or the lower GLB of a strip. Each I/O cell
has a route field that chooses one of the GLBs of its megablock and,
by the cell's place, one of their outputs; an output enable code
(always, never, GOE0, GOE1 or the megablock's product line), an
output polarity, an input path, slew, pull-up and, on some packages,
open drain. Product 19 of one GLB per megablock drives the product
line when its enable fuse is programmed. Each package line names the
dedicated pins (Y0 to Y2, GOE0, GOE1, RESET and the dedicated inputs)
and the I/O cell of each pad; the 2032, 2032E and the 44-pin 2064 use
Y1 as the reset pin while a fuse of the die is intact. With that fuse
programmed (the fitter's `Y1_AS_RESET OFF`) Y1 is a clock input and
the device has no reset. The fitter's pull-up and slew options set
the fuses of every pad; per-pin properties change none. Its
open-drain option programs the open-drain fuse of every I/O cell in
use, inputs included, and of no other. BGA balls count row-major from A1, skipping the
letters I, O, Q, S, X and Z.

The decoder refuses any fuse the layout does not name, a code no fit
or reference design has shown, a pad without a pin, two sources on
one GLB input or product line, and open drain on packages without
it. A register's clear is `!RESET | term`.

Reference designs with their netlists (35 ispLSI 2000 fuse maps over
every die and package, kept with the private evidence) agree with the
decoded equations over 4000 random steps with reset pulses each; 24
such ispLSI 1000 designs check the 1000 decoder the same way.
ispLEVER Classic fits cover each die, the option fuses and the
dedicated inputs. tests/jedsim_isplsi2000.py builds maps from the
layouts and checks every package, the XOR and steering paths, the
enables, open drain and the dedicated inputs.

### FLASH370

The programming geometry in `src/sim/flash370.c` is separate from
the Cypress fitter catalog. Each of the five files under
`devices/readback/flash370` with a `.map` suffix lists measured fanout
from a pad or macrocell to lane and selector pairs. Pair j serves
blocks j and B−1−j. The generator checks for missing sources,
duplicate destinations and invalid selectors. Each cell sees a
window of 16 product terms through 12 switches. Two products share
one switch at each multiple of four. The six dedicated inputs
follow the bonded I/O pads. The PGA files list coordinates in this
same order. The data were derived with synthetic single-source,
single-switch and pin probes. The portable tests construct images
without accessing these files.

### Ultra37000

`src/sim/ultra37k.c` decodes CY37032 to CY37512 images. A block is 87
product rows of 39 lane pairs, the FLASH370 steering of 80 rows onto 16
macrocells, seven configuration bits per macrocell, a three-bit output
enable select per I/O macrocell, eleven polarity bits and 39 one-hot
lane selectors whose last bit marks an unused lane. Rows 80 to 83 are
the output enable terms, 84 and 85 the banked reset and preset and 86
the product-term clock. The CY37192 and larger dies have 12 I/O
macrocells per block. Five input cell fields, a power bit, a bus-hold
bit and seven constant bits follow the blocks.

`tools/ultra37k.py` compiles `devices/readback/ultra37k`. Each map
lists the lane.select positions of every source for each block pair
(blocks j and B−1−j). Bit b of the selector reads a cycle of 13 or 14
sources. On the CY37064 and CY37128 lane l of pair p takes element
(l mod n + m_b·⌊l/n⌋ + r_p) mod n. From the CY37192 on every block pair
is alike and lane l takes element (l mod 13 + m_b·⌊l/13⌋) mod n, with
n = 13 except one 14-source bit of the CY37512. On the CY37192 and
CY37256 one slot of the first and the last bit reads a different source
in each 13-lane segment; those lanes, and input pins whose slot is not
settled, are listed only as observed. The exporter fits the cycles to
the positions that vendor fits showed and checks them by predicting
held-out positions. The CY37032 does not follow a rotation; its map
lists the positions vendor fits showed. `nc` marks positions that no
macrocell, bonded pad or input reaches: the pads of macrocells that no
package bonds and, on the CY37192, two slots of bit 26 that on the
CY37256 read a block the CY37192 lacks. `in5` is the sixth input pad,
which the CY37064 bonds only in the 44-pin packages: on the CY37128 the
slot before c3 in bit 19, on the CY37032 the input slot of bit 2 and
lane 37 of bit 2. No package of these dies bonds it. Warp routes at
most 36 of the 39 lanes of a block. A lane named without
`.Q` in a vendor report is the pin of that signal, with `.Q` the
macrocell feedback; a signal the report lists on two lanes is not used
as evidence. The lane name column of the report can run into the
buried macrocell column, so names are split at the first blank.
Input pins are identified by their lane positions, since a package can
bond a different pad to a clock input. `packages.txt` lists for each
package the pins of the input cells, the clocks c0 to c3 and every I/O
macrocell. The portable tests construct images from the maps of the
CY37064.

### CoolRunner-II

`tools/coolrunner2.py` reads the Project Combine database documented
in `third_party/prjcombine/README.fusecraft.md`. The interconnect selectors
appear least significant bit first in the JEDEC stream. Each block
has 40 selectors, 56 pairs of 40-bit literal masks, a 56 by 16 OR
plane and 16 macrocell records. Records are 27 bits on the small
dies and 29 or 16 bits on larger dies, according to the presence
of an I/O buffer on the die. Package bonding is a separate step.
The work list in `src/sim/coolrunner2.c` follows active outputs to
the sums and storage they use, including feedback across blocks.
The graph retains initial state, dual-edge triggers, open-drain
drivers and input termination. `jedsim_cr2` covers all packages and
cross-block buried registers on each larger die.

`src/sim/matrix.c` bridges the csim phase to the graph state machine.
Generated pin sections have one record per position. Use their
section count for wide packages. Hardware libraries can have multiple
records per position, so they still use the header count. The graph
bridge rejects preloads without physical storage bindings. Run
`csim_matrix` and `csim_wide` for vector files.

### XACT programming records

`src/shared/xepld.c` describes populated addresses and the two
container encodings measured from XACT 5.0 FITEQN, MAKEJED and
MAKEPRG. A MAKEJED L field starts at a word address. XC73108 has two
bytes per word, split at segment 1000h in the Intel HEX file. The
other five models have one byte per word. The C field is the low
16 bits of the sum of populated bytes minus a device-specific offset.
The offset was constant across distinct fitted designs for each die.
Other tool versions are unverified. Keep this policy explicit and
separate from JESD3. `jedinspect_xepld` checks a synthetic XC7336
pair, corrupt fields and a changed bit.

`src/sim/xc7300.c` consumes the same validated sparse words. Each
128-word group holds one product column and control fields across
several parallel blocks. The interconnect selector uses 64-word
groups starting at address 8192. A fast block has one product lane
and one control lane; on the XC7354, XC7372 and XC73108 FB1 uses
lanes 0 and 3 and FB2 lanes 1 and 2, with the cell fields in columns
0 to 11, while the XC7336 fields start at column 12. The meaning of
each control bit was derived by differential probe fits and checked
against the fitter's implemented equations; the decoder comments list
it. `xc7300_fast.h` is generated from probe fits: the pad of each cell
from the mapping report, the clock and FOE pins each select reaches,
and the source of every interconnect slot seen. A high-density block
has one lane for products and control (XC7354 FB3 to FB6 on lanes 2,
5, 4, 3; XC7372 FB3 to FB8 on 2, 5, 6, 7, 4, 3; XC73108 FB3 to FB12 on
8, 4, 2, 6, 10, 11, 7, 3, 5, 9; XC7236A FB1 to FB4 on 0 to 3); its
48-bit control word is compared against the idle value and every
changed bit must be one the probes explained. Shared rows 0 to 4, 8
to 12, 16 and 17 feed D1 and D2 through bits 25 to 32 and 37 to 40.
`jedsim_xepld` synthesizes XOR maps for all 12 packages, a multi-block
XC7336 map with registers, preset and reset, FOE, XOR and both
feedback polarities, export chains, toggle registers, an XC73108
high-density block with shared products, a UIM node and the ALU, a
second XC7236A block, and the rejected cases.

### PAL, GAL and MAPL compatibility

`src/shared/jedread.c` handles the compatibility field policy and
returns structured errors. `src/sim/pld` supplies geometry, device
selection, label rules, diagnostic text, family modules and writers. The legacy command uses its original geometry and formatting
rules, including programmer-specific files and checksum warnings.
The 62 PAL layouts of `pal.c`, including GAL20RA10 and the ECL parts,
come from `fusecraft.dl`: `tools/pld_layouts.py` reads each entry's
output arrays, rows, column pins, register, enable and asynchronous
controls and polarity fuses at build time. Only historical labels of
fixed pins, the equation pin of each complementary pair and the owners
of unused ECL rows remain in the generator. `tools/gal_layouts.py`
generates the GAL16V8, GAL20V8, 22V10 and GAL6001 layouts,
`tools/mapl_layouts.py` the MAPL128 and MAPL144 layouts, and
`tools/pld_geometry.py` the fuse and pin counts that QF and QP are
checked against, from the same library. The library lacks three things
the converter keeps. Its MAPL oemux records give sixteen two-fuse
selects from fuse 14649 on both MAPL parts, which is not the output
enable plane and the two select planes `mapl.c` reads (the MAPL144 has
24 outputs), and the MAPL128 entry has no signature; `mapl_layouts.py`
checks that those planes fill each map. The converter's GAL20RA10 map
has 16 unused fuses after the library's 3274, and the MAPL244 and
MAPL268 have no entry, so their size stays in `pld_geometry.py`. The
GAL6001 and MAPL128/144 adapter in `model.c` passes the checked fuse
array to the family modules and lowers input groups, page conditions
and JK excitation to equations and storage. Its graph evaluator is
used by jedsim. These paths do not automatically enable every legacy
csim or comparator operation. The compatibility models are still
separate from some of the generated decoder tables. Keep the standalone
acceptance cases independent when changing either path.

The CMake build runs `tools/embed_jed.py` on the finished `fusecraft.dl`.
It follows mode aliases, deduplicates 16-byte blocks and links the
dictionary into jedsim and jed2pld. The simulator applies the same
in-memory record corrections as for a disk library. The test compares
each probe's graph with and without the external library.

Run `jedsim_formats` for the 80-layout probes and cross-writer tests,
`jedsim_packages` for package projections and `seq_counts` for vector
boundaries. The HDL tests require Icarus Verilog or GHDL. The package
projections use an existing die configuration and move the observation
points to the corresponding package positions. They check vector
semantics without a new vendor fit. `jedsim_project` compiles and
compares the recovered AS projects with the built-in fitter.
