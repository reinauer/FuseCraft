# Device description language

`.dev` files compile into `.dl` libraries for `cupl`, `csim` and `cbld`.
The compiler is `tools/devcompile.py`; it requires Python 3 and its standard
library. Compilation reads source descriptions and catalog manifests only.
A reference `.dl` is an optional comparison input.

## Building libraries

The normal CMake build generates `share/fusecraft/fusecraft.dl` in the build
directory and installs it under `<prefix>/share/fusecraft`. Its sources are
listed by `devices/manifest.json`. The same compilation also generates C
decoder tables from validated hardware objects for the supported shared
models described below. `csim -f` and `jedcompare` use these tables through
their shared JEDEC loader. Python is needed at build time only. To compile manually:

```sh
python3 tools/devcompile.py devices -o /tmp/fusecraft.dl
python3 tools/devcompile.py devices --catalog-only -o /tmp/catalog.dl
python3 tools/devcompile.py devices/Atmel -o /tmp/Atmel.dl
python3 tools/devcompile.py devices/cupl -o /tmp/cupl.dl
python3 tools/devcompile.py devices/Atmel/v750c.dev -o /tmp/v750c.dl
python3 tools/devcompile.py devices/families/atf750c.dev -o /tmp/atf750-family.dl
python3 tools/devcompile.py devices -o /tmp/fusecraft-decoder.dl --decoder-output /tmp/device_decoders.c
```

`--device mnemonic` selects entries and may be repeated. `--compare file.dl`
reports raw-byte identity separately from canonical record equality;
`--report file.json` saves the comparison. A canonical mismatch returns
status 1 and still writes the compiled library and report. Invalid input or a missing
reference entry fails before output is created. Existing output/report files
are never overwritten. The CMake build uses a temporary file and replaces
its generated library and decoder source only after both have been generated
successfully. A failed build does not mark the pair up to date.

From the finished library the build also writes `share/fusecraft/fusecraft.cat`,
the groups of the GUI's device browser, and installs it next to
`fusecraft.dl`:

```sh
python3 tools/devcategories.py /tmp/fusecraft.dl -o /tmp/fusecraft.cat --strict
```

The groups follow from the device names through the ordered rules in
`tools/devcategories.py`; the first matching rule decides, so exceptions
such as `plsi1016ld4` (an ECL PAL, not an ispLSI) come before their
family's rule. A rule rests on the library's own data, such as the family
or fitter description that supplies the entry, or on the maker's part
naming; parts that neither establishes are listed under Other. The file
has the format of WinCUPL's category files: each group lists its entries,
then after a `|` the chip-carrier entries whose names end in `lcc`.
Without `--strict` a device that no rule places is put under Other with a
warning; the `devcategories` test runs the rules strictly and checks that
the file names every device once, and `device_categories` checks how the
GUI reads it and that it falls back to `Atmel.cat` without it.

The console labels the comparison mode, also returned as `comparison_mode`
in JSON. `normalized_hardware` uses reviewed rules for named interfaces:
compatibility metadata is a separate result and those differences alone do
not change the exit status. Other mnemonics use `strict_records`, the same
comparison used for catalogs. It includes compatibility metadata, inactive
PROM operands and every record, including empty argument records. Only
section storage metadata and bytes after text terminators are excluded.
Neither mode treats reserved record bytes as padding. A custom mnemonic
therefore remains comparable without assuming an architecture repair.
The default library includes deliberate hardware-model differences. Use
`--catalog-only` when comparing the combined catalog with a source library;
this option disables family replacements without changing catalog order.

## Shared JEDEC decoder models

For the modeled decoder families, one validated model supplies both the compiler
library and the decoder's package pins, product slices, routing choices,
register feedback columns, D/T selections, clock sources and option fuses.
Routing expressions determine the product-row masks; the C loader does not
maintain a second table of routing equations. PEEL and PAL22VP10 feedback
muxes likewise generate selector tables, including reserved encodings and
package-specific hidden-state endpoints. Their ordinary products and controls
continue to come from `.dl`.
PAL23S8 supplies separate output, retained-register feedback and buried
register observation controls from the same hardware objects.

GAL16V8 and GAL20V8 tables additionally supply registered, complex and simple
mode encodings, per-mode column routing, product-disable bits, AC1 choices,
global clock/output-enable pins and CP controls. Automatic interfaces select
their fixed-mode descriptions before admission. All 34 automatic/fixed
interfaces use 24 fixed-mode decoder entries, including the PLCC package.
The eight ispGAL16Z8 interfaces add six fixed-mode entries using the same
controls and their own package routing. Their programming-only TC selection
changes initialization in the library without changing the functional decoder.
The VP8 and PALCE16V8HD families add 15 fixed-mode entries for their 20
interfaces. Their tables supply output-buffer selectors, HD D/T controls,
input/feedback latch bypass and gate routing, and the declared VP8 mode
boundaries. All package-specific routes come from the same model as the DL.
PLC16V8, PLC20V8 and PLC18V8Z tables supply all four cell modes, literal
routes, product slices, feedback polarity and shared clock/output-enable
selection. PLC18V8Z also supplies the shared preset and reset products.
The decoder builds the complete hardware view from these objects regardless
of the selected compiler view.
GAL20XV10 tables lower the declared split-XOR and sum expressions into
product slices and preserve the nested output/feedback mux choices. They
also supply physical package routes and global clock/disable pins.
Shared PAL and ECL bank tables supply the product slices, OR routing
matrices, exclusive or shared connection policy, output selectors and
package literal routes. Latch-gate pins and register startup come from the
same validated declarations. PLA tables additionally carry interleaved
AND/OR row strides, global or product output enables, and PLS151
input/output direction choices. The simulator uses physical strides for
fault addresses and AND widths for literal evaluation.
Fixed ECL sum, complementary-output and storage descriptions also supply
product slices, polarity selectors, package routes, local/common clocks,
transparent-low latch gates, reset pins and output masks. The loader copies
storage controls into each model's cells; switching sequential models does
not depend on a shared current-device descriptor. ABS simulation retains
its established binding paths.
Selecting only an automatic entry with `--device` does not add its referenced
fixed-mode entries to a standalone library; select those entries too.
G-series PALs, PAL26V12, PAL18N8 and PAL18P8/U8 also generate independent
output, feedback and clock choices, package pins and product spans. The loader
uses these controls while preserving ordinary library-driven equations.
PLS155/157/159 also lower retained product, routed-sum, logic and selector
expressions into compact graphs. The loader expands these into simulation
frames, preserving raw-register and physical-pad feedback, JK data and
asynchronous control priority.
PAL32VX10 and RA8/RA10 generate register aliases, feedback columns,
polarity and asynchronous product controls from the model.
M16V8 uses validated native-fabric declarations for physical row spans,
input columns, OR-bank routing, mode constraints and split selectors.
PAL10P8V, PAL12P6V, PAL14P4V and PAL16P2V generate their fixed mode
constraints after excluding writable product and polarity fields.
ATV5000 lowers product-sharing expressions into per-role row masks and
retains separate primary-register aliases, independent buses and latch paths.
Its regional and universal columns remain live, structurally checked DL data.

The ordinary library-driven families, including GAL22V10, generate capability
and option metadata while continuing to read products, selectors and wiring
from `.dl`. ATF150x uses its shared fitter and decoder device tables.
Catalog interfaces without a JEDEC decoder retain that limitation.

For families with generated routing and cell controls, the loader checks the
selected `.dl` interface against the model before decoding. Revision text,
workspace capacities and reviewed inactive
metadata may differ. Live input columns, selectors, product geometry,
connection records and simulation attributes must agree. The implementation
document lists the narrow archival compatibility rules and the rejected
archival interfaces whose live feedback or latch connections differ from
the model. V8 admission retains archival compatibility through checked simple
input/feedback and CP pin repairs. A forced fixed mode that disagrees with
the JEDEC selector is rejected before simulation.

To change hardware behavior, edit the family `.dev` description and rebuild:
the build regenerates both artifacts together. Changing hardware covered by
generated routing or cell controls requires rebuilding the tools with matching
decoder tables. The ordinary library-driven paths still read their wiring
directly from a custom `.dl`. `--decoder-output` writes C source for the build;
it does not install a runtime-loadable decoder. A mismatching library is
rejected with a diagnostic identifying the mismatched generated model.

ATF750C EXT descriptions include the power-down option and reserved control
pin. The ATF750C data sheet does not describe this option, so its asserted
behavior is an assumption: JEDEC simulation and sequential comparison apply
the ATF16V8C/20V8C/22V10C power-down model, which WinCUPL lists with the same
pin and wording (see [device implementation](device-implementation.md#atf750c-ext-power-down)).
The behavior has not been confirmed on ATF750C hardware. ATF2500 registered
routing `01` is rejected: the hardware model defines no source for that
encoding.

## Fitter families

`architecture = external_fitter` describes a compiler contract with a fitting
program. `devices/fitters/*.dev` share capabilities, package mappings and
exchange settings across package, speed and programming options. These
sources compile independently and are selected by the `fitters` list in
catalog-set formats 4 and 5. The default format-5 manifest registers all
334 fitter contracts alongside 453 native/PROM hardware descriptions.
These contracts retain the input expected by fitting programs; they do not
implement additional fitters or establish physical fuse maps.

A capability declares the views available for one terminal. A port group
expands that capability for each pin, in order:

```text
capability io {
    view pad { role = feedback }
    view state { role = register_feedback }
    view declared_io { function = io role = feedback }
}
portmap {
    ports pads : io { pins = [4..9, 11..14] }
}
```

The compiler signal ID normally equals the terminal address. An explicit
`signals` list preserves a mapping whose compiler addresses differ from its
terminal addresses. Terminal addresses beyond the package are internal-node
names; they are not extra physical pins. A capability can declare
`parameters`; the port group supplies equally sized lists, one binding per
pin. Each view can describe `high`/`low` literal columns and a `selector`,
`selector_bits` and `selector_value` when the compiler contract needs them.
The symbolic `unused16` and `unused17` values retain inactive 16/17-bit
address markers. They do not claim a fuse at that address.

Duplicate or conflicting terminal views are errors. A historical duplicate
must explicitly say `repeat = yes` on its capability view and match a
preceding view, including all selector fields. This records an exact repeat
without allowing a conflicting configuration to overwrite the first view.

A `cell_type` groups output/register `mode` declarations and their `products`.
A `logic` block instantiates named `resource` blocks; their declaration order
assigns IDs after the reserved zero entry. Product declarations require
positive `columns` and `terms`; their function is implicit. A `route_type`
groups links, and a `routing` block supplies named group instances. Links
bind `source_signals` or named `resources` to equally sized `pins` lists and
expand their ordered `functions` for each pair. Signal and resource references
must exist. The retained `compiler_link` and `source_pin` fields are separate
compiler flags, not source-kind tags. A route can name a `group` explicitly
when the legacy graph emits that group in more than one position.

`exchange` declares `format`, `executable`, `part`, command `arguments` and
PLA `options`. `extensions`, `aliases` and `arguments` blocks contain paired
lists for CUPL extension names/functions, fitter spellings and typed command
arguments. Their order remains significant. Package, power, simulation,
sequence and compiler capacity attributes use the established named fields.
`array_slots = auto` counts named logic resources plus the reserved entry;
`input_line_slots = auto` covers the largest declared compiler signal ID.
Explicit capacities preserve contracts whose workspace includes spare slots.
These are compiler workspace limits, not inferred silicon macrocell counts.

All family and device inheritance rules apply to this profile. A package or
option replaces only the blocks it changes. No external executable is needed
to compile a family or generate its fitter exchange file with `cupl -b`.

## Common syntax

Every file starts with `format = 1`. Blocks contain `name = value` fields
and nested blocks. `#` introduces a line comment. Field and block names are
case-sensitive; duplicate or unknown fields are errors.

```text
format = 1

device Example {
    power {
        ground = 12
        supply = 24
    }
}
```

This fragment illustrates syntax; a complete device must provide the fields
required by its representation. Values are decimal integers, quoted strings,
symbolic names, expressions, or lists. Strings use JSON escaping. Arithmetic
supports parentheses, unary minus, `+`, `-`, `*` and `/`; division must produce
an integer. `[1..4, 8]` expands to `[1, 2, 3, 4, 8]`. Expressions are interpreted
by the parser and cannot execute Python code.

A device mnemonic is a name of letters, digits and underscores that may
begin with digits (`27c256dip`). Mnemonics of words joined by hyphens, at
most 16 characters, are quoted: `device "lc4064ze-tq100" : FITTER_LC4064 { }`.

## Interleaved programmable AND/OR arrays

`architecture = pls161` and `pls173` in `devices/families/pla24.dev` use a
shared product array with separate AND and OR widths in each physical row:

```text
array logic {
    rows = 32
    first_fuse = 0
    address_order = row_major
    and_plane { columns = 44 }
    or_plane { columns = 10 }
    crosspoint { connected = 0 disconnected = 1 }
}
```

A macrocell's `sum = routed(logic, column)` names its OR column. Several
sums may share a product. Output polarity is a one-bit selector, and an
`output_enable = product(enables, row)` gives a bidirectional pad its own
control product. `feedback { source = pin_level(pin) }` reads the physical
pad, including external drive while disabled. PLS161 instead uses its
active-low global enable and has no output feedback. Package variants
inherit the same arrays and cells and replace only the physical pin map.
All product, routing and selector fuses must be owned exactly once.

## Shared and steered PAL banks

`architecture = pal_shared` describes SP/RSP and S/RS devices in
`devices/families/pal_shared.dev`. Banks assign product rows and destinations:

```text
bank sum0 {
    products = rows(logic, 1, 14)
    outputs = [19, 18]
    routing {
        first_fuse = 2056
        selection = device.routing
        connected = 0
        disconnected = 1
    }
}
```

`routing = shared` permits either or both destinations; `exclusive` permits
one destination per live term. Single-output banks have no routing plane.
Macrocell templates declare individual enable products, polarity selectors,
D-register data and rising-edge clocks, fixed Q-bar feedback and output
sources. DIP reference pins are mapped to packages after allocating the
silicon resources. Every product row and fuse must have one owner; duplicate
outputs, overlapping ranges and unsupported control paths are rejected.
An `unused` trailing range explicitly retains otherwise unassigned catalog
fuses with their default value, without assigning them a hardware function.
## RA8 and RA10 asynchronous cells

`devices/families/ra8.dev` uses `architecture = ra8` for PAL16RA8;
`devices/families/ra10.dev` uses `architecture = ra10` for PAL20RA10 and
GAL20RA10 package variants. The architectures share the asynchronous
cell model, with 64-by-32 and 80-by-40 arrays respectively. Each cell declares four data products and
individual OE, clock, asynchronous reset and preset products. The polarity
XOR feeds D; output and physical-pad feedback are distinct paths.

```text
bypass {
    when = all(reset, preset)
    source = xor(sum, polarity)
    state_after = unknown
}
output {
    pin = pin
    source = not(mux(bypass.when, bypass.source, state.q))
    enable = all(enable, low(13))
    setting polarity { fuses = [polarity_fuse] normal = 1 inverted = 0 }
}
```

Simultaneous reset and preset bypass the register; releasing that condition
leaves unknown state until reset, preset or a clock resolves it. The shared
preload declaration names its active-low pin, required global output-disable
level, and inverted-pad transfer to raw Q. GAL variants add a 64-bit signature.
Package descriptions remap reference pins without repeating cell topology.

## Generic PROM memory descriptions

`architecture = prom` describes 4-bit, 8-bit or 16-bit memory-image compiler
targets with 5 to 15 address bits in DIP or PLCC packages.
`memory.address_pins` and `memory.data_pins` list package pins from the least
significant bit upward. The backend derives depth from address width and
validates that address, data, enable, control, unconnected and power roles
cover the package exactly once. `default_word = 0` is the compiler's unspecified
memory-bit value, not a claim about a physical part's erased state.

```text
memory {
    address_pins = [10, 11, 12, 13, 14]
    data_pins = [1, 2, 3, 4, 5, 6, 7, 9]
    bit_order = least_significant_first
    default_word = 0
}
output_enable { pins = [15] combine = all active = high }
```

An empty enable list means the memory always drives its outputs. Enable
levels follow the generic compiler interface. EPROM chip and output enables
use `control_inputs { pins = [20, 22] }` instead: designs may declare and
simulate them as inputs, but they have no enable connections, so outputs
remain driven. `not_connected { pins = [...] }` covers programming and
unused pins. An optional `compiler { revision = 1 initial_term_capacity = 140 }`
sets those two compiler values; the defaults are 4 and 70. A target's package pin
map alone does not establish a particular manufacturer's chip-select polarity
or programming algorithm. These descriptions generate ASCII-hex memory images
and support ABS simulation.

## Library representation

`device mnemonic { representation = library ... }` describes the compiler's
record interface. This representation covers every catalog entry, including
PROMs, programmable OR arrays and external-fitter interfaces.

Attribute blocks are `package`, `power`, `compatibility`, `fuses`, `signature`,
`compiler`, `simulation`, `sequence`, `prom` and `fitter`. Each declares all
its named fields.
The `sequence` block supplies generic state-machine register defaults;
explicit `SEQUENCED`, `SEQUENCERS`, `SEQUENCEJK` and `SEQUENCET` override them.
Tables use `columns`, `rows`, and optional `defaults`:

```text
extensions {
    columns = [name, function]
    rows = [row("d", d), row("oe", oe)]
}

initialization {
    defaults { value = 0 }
    columns = [first_fuse, last_fuse]
    rows = [row(100, 103)]
}
```

Every table field appears exactly once in `columns` or `defaults`.
`row(...)` values follow column order. A table may be absent to represent
zero records; `row()` still emits a record when all fields have defaults.
Record order and inactive operands are significant and retained.

The library profile also preserves compatibility metadata whose circuit
meaning is not established. The `compatibility` block contains
`attribute_4`, `attribute_5`, `attribute_7` and `attribute_20`, named by
attribute-record offset. The node table's `legacy_width` is a separate
field from `row_width`; their values need not agree. These fields are
required and range from 0 to 255. They belong to the library interface,
not the hardware model, and are compared exactly when checking catalogs.
Reserved zero regions are also compared; no record byte is silently ignored.

Supported tables are `extensions`, `fitter_extensions`, `pin_functions`,
`node_functions`, `connections`, `initialization`, `fitter_arguments`,
`alternatives` and `plot`. The implementation document lists their fields
and consumers. `tools/devlang/catalog.py` defines the exact field schemas,
numeric bounds and symbolic values. Unnamed compiler modes remain numbers.

`fitter.arguments` is quoted text. `fitter.pla_options` is an ordered list
of named options such as `tool_header`, `copy_tt2` and `short_labels`.
Compilation does not invoke a fitter. Plot rows contain named instructions
and numeric interpreter operands, not encoded byte strings.

Mnemonics and names may begin with digits when they also contain a letter or
underscore, as in `device 27c256dip`; plain digit sequences remain integers.
`tools/devdecompile.py` writes library descriptions for entries of an existing
`.dl`, choosing constant fields as defaults:

```sh
python3 tools/devdecompile.py library.dl -o devices/new --catalog \
    --device p22v10 --device g16v8
```

Each description is compiled again and must reproduce the entry's records;
bytes after text terminators are not retained. `--catalog` also writes a
`fusecraft-device-catalog-1` manifest with the source SHA-256 and directory
positions. Existing files are never overwritten. Applied to `cupl.dl` and
`Atmel.dl`, it reproduces the checked-in catalog descriptions byte for byte.

## Legacy interface representation

`representation = interface` describes compiler resources with named
references and reusable declarations. The parser remains available for
existing source files and catalog-set formats 3 and 4. The default catalog
uses hardware families and external-fitter contracts instead; it has no
interface-source directory. New native descriptions can use the named
array, cell and routing model described under Native logic graphs below.
The legacy profile retains the full library schema without inferring
silicon behavior.

```text
format = 1
family TWO_TERM {
    representation = interface
    package { pins = 20 }
    power { ground = 10 supply = 20 }
    compiler { array_slots = auto input_line_slots = auto download = jedec }
    resources {
        signals = [reserved, input_a]
        products = [reserved, sum19]
        groups = [reserved]
    }
    template sum {
        parameters = [pad, terms, address]
        product logic {
            resource = terms pin = pad polarity = negative
            first_fuse = address columns = 20 count = 2
        }
        output pad { products = terms pin = pad polarity = negative active = yes }
    }
    input a { signal = input_a pin = 1 high = 0 low = 1 }
    instance output19 : sum { pad = 19 terms = sum19 address = 0 }
}
device example : TWO_TERM { fuses { count = 40 } }
```

Registry order assigns resource numbers starting at zero. Reserve unused slots
explicitly. `array_slots = auto` and `input_line_slots = auto` derive workspace
sizes from their registries; explicit sizes retain interfaces with historical
capacity conventions. Neither setting derives physical pins or product terms.

`input` declares a pin function, `product` a sum's array, `output` a node
function, and `connection` a grouped link. The remaining typed declarations
are `extension`, `fitter_extension`, `initialize`, `argument`, `alternative`
and `plot_step`. Fields follow the library schema with these names:

| Declaration | Interface field | Library field |
| --- | --- | --- |
| `input` | `signal`, `role`, `high`, `low` | `line`, `compiler_type`, `true_column`, `complement_column` |
| `product` | `resource`, `columns`, `count`, `first_fuse` | `array`, `row_width`, `max_terms`, `first_row_fuse` |
| `output` | `products` | `array` |
| `connection` | `source` | `line` |

`signal`, `resource`, `products` and connection `group` use registry names.
Connection sources explicitly select `signal(name)` or `product(name)`;
this selection is independent of the retained `source_pin` flag. Product
function is implicitly `array`. Other fields retain their symbolic enums,
numeric ranges and established meanings, including compatibility metadata.
Absent numeric fields are zero, text is empty, and compiler revision is one.

Templates declare a parameter list and typed declarations. Instances supply
exactly those parameters; expressions are evaluated after substitution.
An `instances` block supplies equally sized, nonempty parameter lists and
expands the template once per position, in list order. It never forms a
Cartesian product. For example, `instances outputs : sum { pad = [19, 18]
terms = [sum19, sum18] address = [0, 40] }` instantiates two sums.
Declarations retain their order within each output section. A derived family
or device replaces a matching named block in place; new blocks append.
Attribute blocks and resource registries replace as a whole. Templates do
not execute arbitrary code or invoke external fitters.

## Hardware representation

Hardware devices declare `architecture`, `mnemonic`, package information,
arrays, configuration choices and macrocell templates. Backends include
`pal_simple`, `pal_polarity`, `pal_fixed`, `pal24`, `pal19`,
`pal20rp`, `pal20rp_enhanced`, `pal20x`, `pal20xrp`, `pal16rp`,
`pal22xp10`, `gal16v8`, `gal20v8`, `palce16v8hd`, `atf750`,
`gal22v10` and `atf2500`; `pal_ecl_register` adds the split-clock
ECL D-register profile. `native_graph` supplies shared arrays, typed logic
and control cells, literal paths and named routing for additional native
compiler architectures. Complete examples are in
[`devices/families/`](../devices/families/).

`pal_ecl_complementary` describes PLCC28 ECL sums with paired true and
complementary outputs. Each named `sum` owns `products = rows(logic, first,
count)` and two `output` blocks with `source = sum`, fixed `active_high` or
`active_low` polarity and `enable = always`. The backend requires one output
of each polarity, disjoint eight-row sums, complete package pin coverage,
and explicit `unused` map positions. Resource IDs and counts are generated
from the shared sums. See
[`pal_ecl_complementary.dev`](../devices/families/pal_ecl_complementary.dev).
`pal_ecl_sum` describes ECL product sums with eight rows per output and
an individual polarity selector. It supports DIP24 and PLCC28 package
profiles with explicit negative and positive supply pins. Each macrocell
names its product rows, output pin, selector encodings and feedback source.
PLCC28 provides sixteen dedicated inputs and eight independent outputs;
its `feedback { source = none }` declarations distinguish output-only pads
from bidirectional DIP pads. Fuse ownership must cover the entire compatible
map, including any explicitly unused positions. See
[`pal_ecl_expanded.dev`](../devices/families/pal_ecl_expanded.dev).

An array defines its rows, columns, first fuse, address order, and connected
and disconnected encodings. `rows(logic, first, count)` identifies product
terms; `product(logic, row)` identifies one term. Addresses are calculated
from the array geometry.

`pal_ecl_register` describes storage with split controls, OR-combined
clocks or NOR-combined latch gates.
PAL1016RD8 uses eight registers sharing a 64-by-32 array.
Each register owns eight product rows and one polarity selector before D.
The register names its rising-edge clock with `clock = pin_level(pin)`,
uses `asynchronous_reset = pin_level(1)` and leaves `power_up = unknown`.
Feedback uses `source = register_state`. The physical output independently
uses `enable = pin_low(13)` and `disabled = low`: disabling the buffer
forces a low pin without changing the register or its feedback. The
`power` block declares `negative_supply` and all positive supply pins.

PAL1016RM4 uses four registers and a 32-by-32 array beginning at fuse 512.
Its controls declare `common_clock = 13`, and each register describes
`clock = any(pin_level(clock), pin_level(13))`. The rising edge is measured
at the OR gate: a high local clock suppresses common-clock pulses and a
high common clock suppresses local pulses. Its outputs use `enable = always`.
Explicit `unused` fuse ranges preserve the compatible 2056-position map.

`pal_fixed` describes fixed combinational and D-register macrocells with
product-term output enables, global clock/enable pins and fixed polarity.
`reference_pins` defines the logical package in which array and macrocell
pins are written. A derived package supplies `pin_map` with `physical`,
`unconnected`, additional `ground` and additional `supply` lists; every
physical package pin must occur exactly once. The `power` block names the
reference ground and supply pins. Package variants inherit the silicon.

An always-driven cell uses `sum = rows(logic, first_row, terms)` with
`enable = always`. No output-enable resource is allocated. Product counts
may differ between outputs; the rows must still cover the complete array.
The `pal24` profile uses the same syntax with 80 rows, 48 columns and ten
cells. Its registers declare `power_up = low`; the other fixed PAL profile
uses `unknown`. The compiler retains each profile's resource conventions
while sharing physical validation, package mapping and plot generation.
A combinational cell assigns `sum = rows(logic, first_row + 1, 7)` and
`output_enable = product(logic, first_row)`. Its output uses `source = sum`
and `enable = output_enable`. Feedback is either `source = none` or
`source = pin_level(pin)` with `high_column` and `low_column`. A registered
cell assigns all eight rows to its sum, declares a rising-edge D register
with unknown startup, and selects `source = state.q` with
`enable = device.global_enable`. Its feedback uses `inverted(state.q)`.
The family declares `global_clock = pin(...)` and
`global_enable = inverted(pin(...))`, or `none` for both when all cells
are combinational. Data and enable products must own every fuse exactly
once; dedicated inputs and feedback must own every array column once.
The backend generates table identifiers, capacity counts, control groups
and fuse plots from these resources.

`pal20rp` uses one polarity selector per macrocell after its data array.
The selector declares `active_low = 0` and `active_high = 1`. Combinational
cells use `polarity = polarity` and pad feedback. Ordinary registered cells
use `data = sum`, selectable output polarity and
`source = inverted(xor(state.q, polarity))` for feedback before output enable.

`pal20rp_enhanced` moves that XOR before the register:

```text
register state {
    data = xor(sum, polarity)
    clock = device.global_clock
    edge = rising
    type = d
    power_up = low
}
output {
    pin = pin
    source = state.q
    polarity = active_low
    enable = device.global_enable
}
feedback {
    source = inverted(state.q)
    high_column = feedback_column
    low_column = feedback_column + 1
}
```

The enhanced profile gives every output eight data terms; combinational
outputs have one additional enable row. The ordinary profile divides eight
rows between data and enable, leaving seven data terms for combinational
outputs. Selectors follow the complete array in product-row order. The
compiler generates both polarity choices, register controls and fuse plots.

`pal20x` uses the fixed-PAL package and feedback model with two named
product sums per registered cell:

```text
product_terms {
    left = rows(logic, first_row, 2)
    right = rows(logic, first_row + 2, 2)
}
register state {
    data = xor(left, right)
    clock = device.global_clock
    edge = rising
    type = d
    power_up = low
}
```

The two sums must be adjacent two-row groups. Combinational cells reserve
one enable row followed by three data rows. All forty rows belong to
exactly one resource. The lowering generates the split marker, register
links and package-specific feedback columns from these declarations.
See `devices/families/pal20x.dev` for the three register allocations and
DIP24, LCC28 and MLCC28 pin maps.

`pal20xrp` describes registered cells with named `left` and `right`
product sums, holding two and six products respectively. Register data
is `xor(xor(left, right), polarity)`: the programmable selector precedes
D, while the output inverter and Q-bar feedback remain fixed. Separate
combinational cells have eight data products, one enable product and
selectable output polarity. All ten cells own one polarity selector
immediately following the array. Registers power up with raw Q low.
See `devices/families/pal20xrp.dev` for the four register allocations and
their DIP/LCC package maps.

`pal19` adds eleven optional input registers or latches to the fixed-PAL
macrocells. Each input has a one-bit bypass selector after the 64 by 38
array. The register profile declares:

```text
input_storage {
    type = register
    control = pin(14)
    trigger = rising
    power_up = unknown
}
input_bypass {
    direct = 1
    stored = 0
    pin 23 { fuse = 2432 }
    # Remaining input selectors follow here.
}
```

The latch profile changes `type` to `latch` and `trigger` to `low`: low
control is transparent and high control holds the sampled value. Package
maps translate both the storage control and every input endpoint. The
backend generates `.dq` or `.lq` aliases and their control group; the
output-register clock remains a separate signal.

`pal_simple` describes the DIP20 PAL10L8/H8, PAL12L6/H6, PAL14L4/H4 and
PAL16L2/H2. Each output is a fixed sum with no feedback, registers, enable
product or configuration selector. The shared template uses:

```text
product_terms { sum = rows(logic, first_row, terms) }
output {
    pin = pin
    source = sum
    polarity = device.output_polarity
    enable = always
}
```

Device-level `output_polarity` is `active_low` or `active_high`. The H
descriptions inherit the corresponding L geometry and change only polarity
and mnemonic. `pin_columns` and product rows use packed JEDEC coordinates;
the unpopulated positions in the larger PAL logic-diagram grid take no fuse
space. The compiler checks complete, disjoint input columns, output rows
and package pins, and derives table IDs and workspace counts from them.

`pal_polarity` adds a single output-polarity fuse to each of the same sums
for PAL10P8, PAL12P6, PAL14P4 and PAL16P2, and the larger PAL12P10, PAL14P8,
PAL16P6, PAL18P4 and PAL20P2. It requires
`output_polarity = selectable`, uses `polarity = polarity` in the output
block, and declares the selector in the macrocell template:

```text
setting polarity {
    fuses = [polarity_fuse]
    active_low = 0
    active_high = 1
}
```

These fuses follow the array in product-row order. The backend checks their
ownership, generates both output choices and includes the selector bits in
the fuse plot. The DIP20 models have sixteen rows. The larger families
use `reference_pins = 24`, with twenty rows for PAL12P10/PAL14P8/PAL16P6/PAL18P4
and sixteen for PAL20P2. Their DIP24 descriptions share geometry with
LCC28 variants through `pin_map`; the map covers physical, unconnected
and power pins exactly once. The separate V interfaces retain their
catalog descriptions.

Settings associate named choices with fuse positions and bit encodings.
Routing muxes associate choices with signals or products. A live product
can also control `mux(control, low_source, high_source)`, independently
of a static fuse selector. PAL32VX10 uses this for output bypass, with
explicit `synchronous_reset` and `asynchronous_preset` register products.
Registers name data, clock, type, reset, preset and power-up behavior.
PAL23S8 additionally distinguishes unspecified silicon `power_up` from
its explicit `simulation_startup` convention. `observe_node` names a
buried register selected by the common observation product; output mode,
polarity, enable polarity and feedback are separate named settings.

Feedback declarations
identify the source, true/complement columns and node alias. The backend
assigns the table IDs and connection groups required by `.dl` readers.

`atf750` (also accepted as `atf750c`) covers ATV750, ATV750B and ATF750C.
`atf2500` covers ATV2500, ATV2500B and ATF2500C. The mnemonic and fuse count
must identify the same revision. Original revisions use `global_clock = none`
and fixed D registers with individual product-term clocks:

```text
clock { edge = rising source = clock_primary }
type { fixed = d }
```

B and C revisions instead declare clock and D/T selector encodings.
Signature/user rows, keeper and power-down options are restricted to the
C revisions that provide them. The original 2500 also omits the secondary
register's combinational feedback-bypass choice.

For `gal16v8` and `gal20v8`, `mode` selects `registered`, `complex`, `simple` or
`automatic`. An automatic interface names the three fixed interfaces in
`mode_devices`; the backend generates their selection rules. Its optional
`combinational_feedback = simple` keeps simple mode for output feedback
when no register or output enable is required; the default is `complex`.
Logic without feedback, registers or output enables selects simple mode.
The shared `pin_columns` block lists the true/complement source pairs for each mode,
including the pad feedback paths that disappear in complex and simple
modes. Macrocell `product_terms` describe the eight-term registered/simple
sum and the seven-term sum plus output-enable product. `cell_mode` gives
the AC1 encodings for both registered and simple modes; `product_disable`
describes the per-row disable bits. Each family supplies its modes and
option variants through inheritance. GAL20V8 also supplies a PLCC28 map.

`gal16vp8` and `gal20vp8` use the same mode, product and register model,
with their own power pins and mode-dependent input routes. Each cell adds a
`buffer` selector (`totem_pole = 1`, `open_drain = 0`) and the output refers
to it with `buffer = buffer`. GAL20VP8 supplies a PLCC28 pin map.
`mode_behavior` states `complex = always_combinational`, so AC1 does not
change complex-mode output selection. Its `unresolved_simple_inputs` list
names the two center cells in reference-package numbering. AC1=1 on those
cells turns the output off, and simple mode gives them no array column.
The compiler retains unused-cell catalog defaults; the JEDEC decoder treats
such a cell as an undriven pin when all its product rows are false, and
rejects AC1=1 with live rows, whose behavior remains unverified. The
generated table derives both boundaries from this block rather than fixed
selector addresses.

`palce16v8hd` shares this V8 geometry and mode lowering. Its `power` block
lists all ground and supply pins in DIP24 coordinates; a PLCC28 `pin_map`
maps those pins along with the logic pins. Each macrocell adds a
`register_type` selector (`d` or `t`) and a `buffer` selector (`totem_pole`
or `open_drain`). The register and output refer to those named selectors.

Two `latch_bank` blocks describe the input and feedback latch banks:

```text
latch_bank inputs {
    pins = [2..9]
    fuses = [2194..2201]
    enable = pin(4)
    transparent = high
    bypass = 1
    latched = 0
}
```

The `feedback` bank uses `true_columns` instead of `pins`. Each selector
belongs to an array column pair, whose source comes from `pin_columns`
for the selected mode. This describes the alternate simple-mode feedback
paths without assigning a latch to the wrong physical output. Both banks
generate `.lq` aliases; feedback-capable outputs also get `.iol`. The
backend derives their connection lines from the selected pin routes. The
same validated latch objects generate decoder bypass selectors and mapped
gate pins. The JEDEC loader checks the native latch bindings, selects stored
or direct inputs from these selectors, and includes the declared gate in
sequential comparisons whenever a selected latch uses it.

The `gal16z8` profile adds ispGAL16Z8 DIP24 and PLCC28 pin maps. It keeps
serial programming pins separate from the power and ordinary input lists:

```text
programming {
    clock = pin(2)
    data_in = pin(11)
    data_out = pin(14)
    mode = pin(23)
    output_control {
        fuse = 2194
        release = 0
        hold = 1
        selection = release
    }
}
```

These are reference-package pins; `pin_map` supplies physical PLCC pins.
`selection` initializes the TC fuse to `release` or `hold`. TC controls
output behavior during programming and diagnostics, while normal logic
uses the ordinary V8 mode and cell selectors. This profile does not accept
`power_down`. Programming pins lower to reserved legacy pin records;
the model retains their individual roles.

The optional V8 and 22V10 `power_down` block reserves `control = pin(4)` in reference
package coordinates. It declares the extra `fuse`, its `disabled = 0` and
`pin_controlled = 1` encodings, and `selection = pin_controlled`. Package
mapping turns that reference pin into PLCC pin 5. The block describes
compiler allocation and fuse emission. `csim -f` decodes the option from
the extra fuse and holds the logic state and output enables while the
physical control pin is high. For 22V10, the extra fuse is 5892 and the
complete map has 5893 fuses, including the 64-bit user signature.

A `macrocell_template` declares integer parameters. A
`macrocell Name : Template` supplies those parameters; expressions in the
template are evaluated for each instance. Backends reject unsupported
connections, incomplete selectors, overlapping or unassigned fuses, rows
or columns, and invalid aliases rather than ignoring them.

## Families and package maps

`pal_steering` describes paired outputs sharing product rows. A
`bank_template` declares `product_terms`, an exclusive `routing` block and
two always-enabled outputs with individual polarity and physical feedback.
The `logic` array holds literals; the `steering` array holds two destination
bits per row. `bank` instances assign rows and pins, while the backend
generates resource IDs and offsets. An optional `latch_gates` block adds
low-transparent storage banks. Each output then declares its latch data,
gate and unknown power-up state, plus a `setting mode` selecting latched
or combinational operation; feedback continues to read the physical pad.
The normalized model retains the latch and both bypass-mux sources.
The PAL10H20P8 power block declares
`negative_supply` and a list of `supply` pins explicitly.

`family Parent` is abstract. `device Child : Parent` inherits fields and
blocks from a family or another device. Child fields replace parent fields;
child blocks replace blocks with the same kind and name. A `macrocell`
instance override merges parameter fields and retains its parent's template:

```text
family Enhanced : Layout {
    macrocell output23 { register_fuses = 14395 }
}
```

This adds a revision-specific selector address to inherited pin, array-row
and output-fuse parameters. The template may be restated with the same name;
changing its name or adding child blocks to an instance is an error. Templates
themselves are replaced as complete blocks, so a revision must describe all
its register and routing behavior. An explicit child
variant list replaces the entire inherited variant list. Missing parents,
cycles and excessive inheritance depth are errors.

```text
device ATF750C_PLCC28 : ATF750C {
    mnemonic = v750clcc
    package = PLCC28
    pins = 28
    pin_map {
        physical = [2..7, 9..14, 16..21, 23..28]
        unconnected = [1, 8, 15, 22]
    }
}
```

`physical` lists destination pins in reference-pin order, starting at one.
Additional `ground`, `supply` and `unconnected` lists cover package positions
where supported by the backend. Every physical position must occur exactly
once. Buried-node ordinals follow the new physical-pin range. Package maps
change pin identities and diagram labels while retaining silicon fuse
coordinates. A `variant` block selects named configuration choices without
duplicating the hardware topology.

## Catalog manifests

The default `devices/manifest.json` uses `fusecraft-device-catalog-set-5`.
It lists the `Atmel`, `cupl`, `eprom`, `cpld` and `pld` catalogs in precedence
order, then registers 453 native/PROM descriptions under `hardware` and 334
external-fitter contracts under `fitters`. Every selected catalog mnemonic must have exactly
one family registration. Missing descriptions are errors; there is no
archival-image fallback or `interfaces` field in this format. Catalogs still
supply lookup order, directory flags and the compatibility metadata described
below. `--catalog-only` explicitly builds the archival catalog instead.

A `fusecraft-device-catalog-1` manifest lists `.dev` files, mnemonics and active
directory flags in lookup order. Files must be inside that catalog directory.
Duplicate mnemonics remain separate entries; `cupl/p16l8__2.dev` retains the
second `p16l8` occurrence. Provenance fields are informational, not compiler
inputs. `eprom`, `cpld` and `pld` hold only entries that the two complete
catalogs lack.

A `fusecraft-device-catalog-set-1` manifest lists child catalog directories in
precedence order. The first occurrence of each mnemonic wins.

The older partial-replacement form uses `fusecraft-device-catalog-set-2`. It first selects
`Atmel` before `cupl`, producing 660 entries from the 709 catalog descriptions,
then replaces explicitly listed mnemonics with hardware descriptions:

```json
{
  "format": "fusecraft-device-catalog-set-2",
  "catalogs": ["Atmel", "cupl"],
  "hardware": [
    {"file": "families/atf750c.dev", "devices": ["v750c"]}
  ]
}
```

Each replacement must already exist in the selected catalog and must be
emitted by the named hardware file. Duplicate replacements and files outside
the catalog set are errors. Lookup positions and directory flags remain
unchanged. `--device` selects from the resulting library; `--catalog-only`
selects the catalog records before replacement. Catalogs and individual
family files remain independently compilable.

Default assembly retains the four compatibility attributes from the selected
catalog entry. It matches each generated node's `legacy_width` by array, pin
and function, ignoring pin annotations on array declarations. Reviewed RS8/RS10 misuse-guard identities
are mapped explicitly where the archive names a neighbouring pin or bank. Missing or
ambiguous metadata matches are errors. All hardware fields come from the
family model, including its documented corrections.

Legacy version `fusecraft-device-catalog-set-3` additionally requires an `interfaces`
field naming a direct child directory. Each JSON file there registers one
interface source with `{"file": "family.dev", "devices": ["mnemonic"]}`.
Its device list must exactly match the source's concrete devices. Registrations
cannot overlap each other or hardware replacements. Interface images replace
selected catalog entries without changing flags or order; all their metadata
comes from the interface source. `--catalog-only` disables both replacement
kinds. Separate registration files allow independent family additions.

Version `fusecraft-device-catalog-set-4` adds a required `fitters` list of
`file`/`devices` registrations and makes `interfaces` optional. Each fitter
source must describe exactly its registered devices using
`architecture = external_fitter`, and may replace only an external-fitter
catalog entry. Its full image is retained without hardware metadata merging.
Hardware, fitter and interface registrations cannot overlap. Catalog-only
compilation disables all three kinds. Format 5 retains the hardware and
fitter rules, removes the legacy interface-directory option, and requires
complete coverage of the selected catalogs.

See [implementation and deliberate differences](device-implementation.md)
for comparison rules and validation boundaries.

## PLC V8 arrays and mode controls

The `plc_v8` architecture describes PLC16V8 and PLC20V8 in one family file.
The `pin_columns.sources` list assigns each physical signal to a consecutive
true/complement pair. Each macrocell owns nine rows: one `output_enable`
product and eight `sum` products. Its two-bit `cell_mode` selector names
`bidirectional`, `output`, `input` and `registered` modes. Feedback choices
specify the physical pad, inverted register Q, or zero for fixed outputs.

A `control_pins` setting selects `inputs` or `clock_enable`. Compiler views
use `mode = registered` or `mode = combinational`; the automatic view names
both targets in `mode_devices`. Its `output_enable` choice specifies which
view an OE equation selects. Product IDs, duplicate feedback aliases,
workspace counts and connection groups are generated by the compiler.
## PLC18V8Z arrays and register controls

`devices/families/plc18.dev` describes the 72-by-36 logic array and a
separately addressed two-row control array. Every macrocell has eight sum
products, one direction product, a polarity selector and a four-way mode
selector. The shared control products supply synchronous preset and
asynchronous reset to every register. Registered feedback uses raw Q;
combinational feedback uses the physical pin and fixed-output mode disables
feedback. A global selector assigns pins 1 and 11 to clock/OE or array inputs.

The `automatic`, `registered` and `combinational` compiler views share this
hardware description. Automatic selection chooses the registered view when
D equations occur and the combinational view otherwise. The backend allocates
array identifiers, input lines and connection groups from these resources.
## PEEL output and feedback selection

`devices/families/peel.dev` separates product terms, output polarity/type,
register controls and feedback selection. One template serves the CV8,
CG10 and CV10 layouts. `feedback_modes registered` and
`feedback_modes combinational` name the independently selectable register,
raw-sum and physical-pad paths; the allowed encodings depend on the map
profile. Reserved encodings are omitted. Package maps translate logical
pins after hardware resources have been allocated.

The CV10Z profile also names its automatic-standby selector and 24-bit user
row. The `cv10_compat` profile preserves the catalog PLCC feedback extension;
its evidence boundary is documented in `device-implementation.md`.
### G-series registered product arrays

The `pal_g` architecture supports `generation = g8` and `generation = g10`.
An `array logic` supplies each macrocell's `enable = rows(...)` and
`sum = rows(...)` products. Registers declare `type = d`, `data = sum`,
`clock_pin = 1`, `edge = rising`, `power_up = low` and `update = always`.
Output declarations name polarity, source and enable fuse positions and each
choice's bit value; the global enable pin is active low. G8 feedback has an
independent selector, while G10 uses `source = output_mode`. Register feedback
is complemented Q before output polarity. Physical packages use `pin_map`
and `unconnected` lists, with power pins stated in physical package numbering.
See `devices/families/pal_g.dev` for the two templates and package mappings.
### PAL22RX8 product XOR and register bypass

The `pal22rx8` architecture describes one `xor_term` product and an
eight-product `sum` per macrocell. `register state` captures
`xor(xor_term, sum)` on the global rising clock. Shared `controls`
identify the preset and reset products and their priority. The output
mode selector chooses registered data or combinational XOR, followed
by fixed inversion. Its feedback block names inverted register Q and
the physical pad separately. The model validates every selector, row
range and feedback column before deriving legacy resources and links.
Package inheritance changes physical pin numbers without duplicating
array geometry. See `devices/families/pal22rx8.dev`.

## Split-XOR product and feedback paths

The `gal20x` architecture describes one set of four products in two named
configurations: a two-plus-two split XOR, or a three-term sum with an OE
product. `data_path` binds these choices to expressions before the register;
the output block describes the fixed inverter after Q or combinational data.

The cell feedback mux retains separate registered and pad sources. The
global routing mux either uses that cell feedback or replaces the outer
paths with named clock/disable inputs. Automatic compiler views select a
fixed routing view, and package maps translate the shared logical pins.

## Qualified multi-mode compiler maps

The `gal24` profile uses shared arrays, product terms, registers, selectors
and nested feedback muxes for registered, complex and simple layouts.
`pin_columns` names the sources in each mode. One macrocell template supplies
all outputs, and automatic compiler views name their fixed alternatives in
`mode_devices`. Compatibility operands remain in the backend; the source
file describes the qualified geometry and signal paths.

### ATV5000 quadrants and shared product banks

The `atv5000` architecture has four physical array regions, named
`universal_io`, `regional_io`, `universal_buried` and `regional_buried`.
Each `quadrant` lists its physical outputs, clock pins and internal
node maps. One `io_cell` describes all dual-register cells; one
`buried_cell` describes the buried registers. Product blocks name
regional and universal row offsets; selectors name individual hardware
choices, and register, output, bus and latch blocks describe their data
paths. The model generates legacy resources and links from these shared
structures. Explicit `initialization` cell lists preserve the default
fuse pattern independently of the hardware encodings.

The primary register's `alias_data` names the data feeding its hidden
alias when the physical output is combinational. The bus declaration's
`independent_source` names the B/C path used when a registered output has
separate A/B banks. Universal feedback selects that independent path before
the pad/latch mux in this mode. In the other modes the enable mux selects
the internal output or externally driven pad, followed by optional input
latching. These paths also supply the generated JEDEC decoder; the C loader
does not carry another quadrant placement table or product-sharing formula.

## GAL26CV12 arrays and output modes

The `gal26cv12` architecture uses a row-major `logic` array, explicit input
column pairs and a repeated configurable macrocell. Its `product_terms`
block names a data sum and an output-enable product; device-level products
supply asynchronous reset and synchronous preset. The `mode` selector names
all four combinations of register selection and output polarity. Its two
fuses are adjacent for each cell.

The `register state` declaration records the D input, shared rising-edge
clock and low raw-Q startup. The output mux applies the selected polarity
after register selection. A separate feedback mux chooses inverted register
Q or the physical pad independently of output polarity. The `signature`
block states its coordinates and text bit order. Lowering derives resource
IDs, connection groups, capacities and full fuse plots from these objects.

## PAL26V12 clocks and feedback selection

The `pal26v12` architecture declares a 150-row array with explicit package
input columns and shared reset and preset products. Each macrocell names
its variable-size data sum and separate output-enable row. The two `mode`
fuses occupy separate twelve-bit banks, while the `clock` and `feedback`
selectors each occupy their own bank.

The register clock is a mux between rising-edge pins 1 and 4. Its data sum,
reset, preset and low raw-Q startup remain explicit even in combinational
output mode. The output mux selects the register or sum, then applies
polarity. A nested feedback mux combines output mode with `automatic` or
`opposite`: the source is either inverted register Q or the physical pad.
The compiler generates clock resources, control groups, initializer ranges
and complete fuse plots from these declarations.

## PAL18V8 modes and opaque signature storage

The `pal18v8` architecture declares its logic array, input column pairs,
shared register controls and repeated configurable macrocell. Each cell owns
eight sum products and one enable product. The two-bit `mode` selector drives
separate output and feedback muxes: output polarity does not change the
registered Q-bar feedback source. Pin 1 supplies the shared rising-edge
clock and also remains an array input.

The `signature` block declares `first_fuse`, `bits` and
`encoding = unresolved`. This owns and plots raw storage without assigning
text or bit ordering. Native signature text emission stays disabled. An
unverified encoding name is rejected rather than enabling a guessed encoder.
The compiler derives resource IDs, connection groups and workspace sizes
from the array and macrocell objects.


### Complementary outputs sharing one sum

The `pal_complementary` profile describes one array and one shared sum,
followed by two output pins with opposite fixed polarities:

```text
product_terms { sum = rows(logic, 0, 16) }
outputs {
    pin 16 { source = sum polarity = active_high enable = always }
    pin 15 { source = sum polarity = active_low enable = always }
}
```

Both pins reference the same products. The array has one fuse owner and
one compiler resource, so the two outputs must implement complementary
physical functions. Package pin maps translate the reference pin numbers
without duplicating the sum or changing its fuse addresses. The profile
rejects missing or repeated polarities, overlapping input columns,
incomplete package maps and products that do not cover the shared array.
See `devices/families/pal_complementary.dev` for both array widths and the
DIP/LCC/MLCC package descriptions.

## PAL18P8 and PAL18U8 cell selectors

`pal18p8` and `pal18u8` use explicit 36-column arrays and their own pin
column maps. Each cell owns an eight-row sum, one output-enable product,
a polarity selector and a physical output pin. The U8 profile adds a
register and two independent selectors: registered/combinational mode and
product/global output enable. The settings name their individual fuse
positions; the backend generates the split-bank legacy selector encoding.

U8's register declares data, rising-edge clock, asynchronous reset,
synchronous preset and power-up state. Its output names registered and
combinational sources, and its feedback separately names Q-bar and physical
pad sources. The output-enable mux names the local product and global pin.
These connections remain separate objects in the normalized hardware model.
The P8 template contains only combinational logic and pad feedback.

See `devices/families/pal18pu.dev` for both complete descriptions. Invalid
pin maps, selector encodings, overlapping product rows, incomplete fuse
ownership and unsupported control paths fail before emitting a library.

## PAL18N8 NAND cells

The `pal18n8` architecture uses an array and a reusable NAND-cell template.
Each cell owns one product row, an active-low output and two independent
selectors. `drive` chooses `input` or `output`; `feedback_source` chooses
`pad` or `sum`. The feedback mux explicitly retains both the physical pin
level and the uninverted product. Disabling an output does not disable its
internal product feedback. Package pins, rows and selector addresses are
checked, and every fuse must have exactly one owner.

The compiler creates resource IDs, pin records, output-enable records,
internal-feedback aliases and a complete fuse plot from those declarations.
The compiler's `.int` alias uses the output's logical sense; its literal
columns account for the raw-product path being before the output inverter.

## PAL22VP10 registered-feedback selection

The `pal22vp10` architecture combines a shared 132 by 44 array with ten
configurable cells and an optional package pin map. Each cell declares its
sum, enable product, register, two-bit output mode and one-bit
`feedback_select` setting. `internal = 0` and `pin = 1` select registered
Q-bar or pad feedback. The outer feedback mux follows output mode:
registered choices use `feedback_select`, while both combinational choices
use `pin_level(pin)`. Output polarity is modeled separately from feedback.

The compiler derives all resource IDs, connection groups and capacities
from these objects. All 5838 fuses belong to the array or explicit selectors;
there is no signature region in this profile. Pin 1 provides the shared
rising-edge clock and remains a logic-array input. A PLCC28 package reuses
the DIP24 reference geometry through its physical pin map.

## PAL16P8/RP product arrays

The `pal16rp` architecture reuses product rows, polarity selectors, output
enables and register declarations from the fixed-PAL backend. Its
registered template places `xor(sum, polarity)` before D and explicitly
feeds back `inverted(state.q)`. Combinational cells use physical-pad
feedback; the two outer PAL16P8 outputs have no feedback. The backend
checks the 20-pin package and complete 64-by-32 array plus eight selectors,
then generates compiler resource IDs, controls and full fuse plots.

## PAL20P8 packages

The `pal20p8.dev` family uses the existing `pal20rp` product-array backend
with no clock or global enable. Reusable output-only and bidirectional
macrocells share seven data terms, an enable term and a polarity setting.
Only the bidirectional template declares `pin_level(pin)` feedback.
One physical pin map adapts the same hardware model to LCC28; the backend
generates legacy resource IDs, counts, connection groups and full plots.

## ECL product sums

The `pal_ecl_sum` architecture combines shared product arrays, named
polarity selectors and optional `pin_level(pin)` feedback. Output-only
and feedback templates generate compiler resource IDs from row order.
A subset array can start at a nonzero fuse address; its `unused` block
assigns the remaining compatible map positions a documented default.
Fuse ownership includes these positions and rejects gaps or overlaps.
The power block distinguishes `negative_supply` from positive supplies.

The `pal_ecl_register` architecture adds storage between the polarity
selector and output. A D register uses `clock = pin_level(clock)` and
`edge = rising`; a combined clock uses `any(pin_level(local),
pin_level(common))`. A transparent-low latch instead declares:

```text
register {
    type = latch
    data = polarity(sum)
    enable = pin_low(clock)
    asynchronous_reset = pin_level(1)
    power_up = unknown
}
```

A multiple-gate latch uses `controls { reset = 1 gates = [9, 16]
common_gate = 13 }` and `enable = all(pin_low(local), pin_low(13))`.
The conjunction describes a NOR gate feeding the latch's active-high
enable. This is distinct from the rising edge of an OR-combined clock.

Stored cells feed back `register_state`. Their output may declare
`enable = pin_low(13)` and `disabled = low` to describe an output mask
that retains the stored value. A combinational cell omits `register`,
uses `source = sum`, and feeds back `pin_level(pin)`. Package `pin_map`
blocks translate the 24 reference pins and list unconnected physical
pins. Register counts, links and pin roles follow the cell descriptions.

## Shared AND/OR products

The `pls100` and `pls153` profiles describe a programmable OR plane after
one shared product array. The two planes are interleaved in each physical
row, so their widths determine the row stride:

```text
array logic {
    rows = 32
    first_fuse = 0
    address_order = row_major
    and_plane { columns = 36 }
    or_plane { columns = 10 }
    crosspoint { connected = 0 disconnected = 1 }
}
product_terms {
    sum = routed(logic, column)
    output_enable = product(enables, 9 - column)
}
```

`routed(logic, column)` selects one programmable OR column. A product may
feed several sums without consuming additional AND rows. PLS153 enable
products live in a separate `array enables`; PLS100 instead declares
`global_enable = inverted(pin(19))`. Each cell names its polarity selector,
output pin and feedback source. PLS153 uses `pin_level(pin)` feedback;
PLS100 uses `none` and identifies its programming-enable pin separately.
The compiler derives legacy array IDs, term counts and connection groups.

### PAL22XP10 split products

`pal22xp10` uses the fixed PAL array and package primitives with a
combinational two-plus-six OR-XOR cell. Its `product_terms` block names
`sum_a`, `sum_b` and `output_enable`; `output.source` is
`xor(sum_a, sum_b)`. Each polarity selector follows the XOR and each
feedback source is `pin_level(pin)`. The compiler requires all 90 rows,
44 input columns and ten polarity fuses to have unique owners, and
validates the separate two-term and six-term bank sizes.

### Single-product gate arrays

`architecture = pls103`, `pls162` or `pls163` describes an independently
invertible AND gate per output. `array logic` declares `columns` for the
literal width and `row_stride` for the physical distance between products.
PLS103 uses 32 literal columns and a stride of 33 because its polarity
selector follows each product. PLS162 and PLS163 place selectors after the
whole array, so stride equals literal width. Each `product(logic, index)`
owns the literal positions; `setting polarity` owns the separate selector.
The validator requires every fuse to have exactly one owner.

Each macrocell selects `sum` through its named polarity and uses
`device.global_enable`. `feedback { source = none }` records the absence
of a path from the output pad to the array. The package pin lists, input
column pairs and power declarations determine the compiler's legacy
resource identifiers and connection groups.

### Bidirectional single-product gates

`architecture = pls151` assigns twelve data products and three shared
control products in one array. Named `control_bank` blocks declare the
control product and its active-low polarity. Each macrocell has separate
`polarity` and `direction` settings; direction selects either the inverted
control signal or a disabled buffer. `disabled = high_z` specifies the
physical pad state, and `feedback { source = pin_level(pin) }` preserves
pad feedback independently of the output direction. The backend generates
legacy resources and links from these gates and banks.


### Shared-array JK sequencers

`architecture = pls155`, `architecture = pls157` and
`architecture = pls159` separate a shared logic array from its control
products. `routed(logic, column)` describes an OR sum over the shared
products; `product(controls, index)` describes one independent control
term. Named banks contain preset, reset, load and output-enable choices.
The `simultaneous` field states which asynchronous control wins.

A complement block names the inverted shared sum, its input column and
the optional fold-back generation link. Registered cells name their J
and K sums, load contributions and mode-controlled fold-back. The lowered
model retains the effective J expression within K, a JK register with
explicit controls, inverted-Q output and raw-Q feedback. Bidirectional
cells retain physical-pad feedback. `power_up = unspecified` distinguishes
unknown hardware startup from the explicit `simulation_startup` convention.
The backend derives compiler resources, connection groups and initializers
from these validated objects.

The PLS159 profile has four bidirectional cells and eight registers. Each
four-register bank takes preset and reset from independent control products;
PLS155 takes them from routed shared sums. PLS157 has a four-register
shared-sum bank and a two-register product-controlled bank, each with its
own load product and enable selector. The same typed bank controls,
register dataflow and fuse selectors retain that distinction through
lowering. The selected profile also validates its pin columns, register
mode and output-polarity locations, while deriving legacy resource IDs and
connection groups from the model.

## Native logic graphs

`architecture = native_graph` describes a native compiler fabric using named
signal paths, shared arrays, logic cells and control nets. The backend assigns
signal, cell and net numbers in declaration order. Reopening a resource adds
another ordered view of the same object; it does not create a new resource.
This preserves the priority of alternative pin and macrocell functions.
Family inheritance appends these views while ordinary attributes, arrays and
templates retain their named override behavior.

A physical `array` declares `first_fuse`, `rows` and `columns`, with optional
`or_columns`. `or_layout = interleaved` places sum columns after each AND row;
`or_layout = separate` retains a separate OR plane. The selected native writer
must use the same addressing mode. Physical arrays cannot overlap. A cell
allocates products with `array`, `first_row` and `count`; the backend derives
its addresses and row widths. `view = all_literals` interprets every column
of an interleaved row as an AND literal, allowing a control product to reuse
the same physical row geometry.

```
array logic { first_fuse = 0 rows = 8 columns = 32 }
cell sum19 {
    products { array = logic first_row = 0 count = 8 }
    register registered {
        pin = 19 type = d polarity = programmable_positive
        selector { first_fuse = 256 bits = 2 value = 1 }
        allocation { sharing = exclusive selectable = yes }
    }
}
```

`combinational`, `register` and `control` children describe the consumers of a
cell's products. Registers name their state function with `type`; controls
name a function such as `oe`, `ar` or `ck`. A `selection` child describes a
fixed selector resource rather than an AND array. F502 clock products
instead use `input_view = alternate` on their physical product allocation;
the native writer selects the alternate literal view for these rows. Selector declarations
separate their bit count, value and first fuse. A selector's optional `gap`
skips addresses after its first bit, so a split encoding does not need a
packed numeric operand. `configuration` describes additional fixed bits;
`pair` describes bits selected by the source of a control net. An output
`or_offset` selects a column relative to its product bank: interleaved
arrays count from the start of the whole row, and separate arrays count
from the OR row. A placement-only group is `allocation { group = ... }`. Inactive
zero-width operands are retained without assigning them physical fuses.

`allocation` states compiler placement policy: `sharing`, `default`,
`generates_default`, `selectable`, `term_limit`, `split_after` and
`alternate_step`. Named default policies distinguish preset values, missing
expressions and uniform bank functions. The names `compiler_mode4`,
`compiler_mode8` and `compiler_mode255` retain placement modes whose complete
hardware interpretation is not assumed. `compatibility` on a product or
function retains diagnostic `legacy_width` and inactive selection operands.

A `signal` declares its pin, named `path`, optional function `view`, register
`state`, and literal columns. A `net` groups links between named signals and
cells. Each link names its resource and a `pin(number).function` endpoint.
Member, source-class and compiler-link flags remain explicit because they
are consumed differently by expansion and simulation. Templates can contain
entire cells, paths or nets, including nested instances and arithmetic.

Unused compiler resources can be declared with `reserve = yes`. The name
`reserved` identifies the zero sentinel. `compiler_workspace` preserves
explicit archival allocation limits when they differ from generated counts;
`cell_origin = 0` supports a real first cell at zero without a sentinel.
These workspace limits describe native compiler allocation, not chip size.

An operand outside the physical map must explicitly use
`address_space = compiler` and fit a named `compiler_address_space` contract.
That contract supplies `first_address`, exclusive `address_limit` and a
nonempty `reason`. The same mechanism keeps unresolved overlapping native
operands visible without claiming that they are independent physical arrays.
It does not enlarge the JEDEC fuse map. Plot formatting remains a `drawing`
program of named `step` operations; there are no embedded binary images.
