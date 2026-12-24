#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Write the ispMACH 4000 device tables (src/lc4k/lc4k_tables.c).

    python3 tools/lc4k_tables.py RE4K PARTS ARRAYS BSDLDIR GRPDIR CFGDIR PINDIR \
        -o src/lc4k/lc4k_tables.c

RE4K is a checkout of RE4k (see third_party/re4k/README.fusecraft.md); the
fuse layout, the GLB input multiplexers and the pins of the packages of
the LC4032, LC4064 and LC4128 dies come from its directories LC4032,
LC4064 and LC4128. PARTS is the part list (an INI file whose section
[Generic Devices] has lines key=pinfile,part,speed,package,temperature),
ARRAYS a tab-separated table of the parts' array sizes and JTAG IDs
(columns device, RowWidth, ColWidth, TotalFuses, JtagID, IDMask) and
BSDLDIR a directory of the parts' boundary-scan description files
(*.bsm), against which the pins of every package are checked.

The LC4256, LC4384 and LC4512 dies come from three more inputs, which
describe the small dies as well; the script requires those to agree with
RE4k. GRPDIR holds a tab-separated table per die (LC4256.tsv, ...) of
the GLB input multiplexers, one row per option of a GLB input (columns
glb, gi, k, row, col, kind, src_glb, src_num). CFGDIR holds a
tab-separated table per die of the configuration fuses, one row per fuse
(columns row, col, scope, index, feature, bit, value_meaning). PINDIR
holds the pin files the part list names (*.dev: a [Pin Information]
section of lines pin=type,-,GLB,macrocell,bank).

The layout of the C tables is described in src/lc4k/lc4k_dev.h. Every
package of a die must agree with the others on every fuse, and the array
size must agree with ARRAYS; the script fails on anything it does not
know, so that changed inputs do not turn into wrong tables silently.
"""
import argparse
import csv
import os
import re
import sys

RE4K_COMMIT = 'fd116f87057bc391a0e3c022c8e91d663a24c281'

# dies: C name, display name, RE4k directories, the directory whose global
# routing data is complete (it bonds every source), and whether it is a ZE
DIES = [
    ('4032', 'LC4032', 'LC4032', ['LC4032x_TQFP44', 'LC4032x_TQFP48', 'LC4032ZC_TQFP48',
                                  'LC4032ZC_csBGA56'], 'LC4032x_TQFP48', False),
    ('4032ze', 'LC4032ZE', 'LC4032', ['LC4032ZE_TQFP48', 'LC4032ZE_csBGA64'], 'LC4032x_TQFP48', True),
    ('4064s', 'LC4064 (32 I/O)', 'LC4064', ['LC4064x_TQFP44', 'LC4064x_TQFP48'], 'LC4064x_TQFP48', False),
    ('4064', 'LC4064', 'LC4064', ['LC4064x_TQFP100', 'LC4064ZC_TQFP48', 'LC4064ZC_csBGA56',
                                  'LC4064ZC_TQFP100', 'LC4064ZC_csBGA132'], 'LC4064x_TQFP100', False),
    ('4064ze', 'LC4064ZE', 'LC4064', ['LC4064ZE_TQFP48', 'LC4064ZE_csBGA64', 'LC4064ZE_ucBGA64',
                                      'LC4064ZE_TQFP100', 'LC4064ZE_csBGA144'], 'LC4064x_TQFP100', True),
    ('4128', 'LC4128', 'LC4128', ['LC4128V_TQFP144', 'LC4128x_TQFP100', 'LC4128x_TQFP128',
                                  'LC4128ZC_TQFP100', 'LC4128ZC_csBGA132'], 'LC4128V_TQFP144', False),
    ('4128ze', 'LC4128ZE', 'LC4128', ['LC4128ZE_TQFP100', 'LC4128ZE_TQFP144', 'LC4128ZE_csBGA144',
                                      'LC4128ZE_ucBGA132'], 'LC4128V_TQFP144', True),
]

# the macrocells whose feedback the ZE oscillator and timer outputs take
# (GLB, macrocell)
OSCTIMER = {'4032ze': ((0, 15), (1, 15)), '4064ze': ((0, 15), (3, 15)),
            '4128ze': ((0, 15), (6, 15)), '4256ze': ((2, 15), (5, 15))}

# field values of the inputs: (feature, value) -> expected name. The C
# code uses the raw values; any other encoding is an error.
ENCODINGS = {
    'pt0_xor': {0: 'enabled', 1: 'disabled'},
    'invert': {0: 'disabled', 1: 'enabled'},
    'cluster_routing': {0: 'self_minus_two', 1: 'self', 2: 'self_plus_one', 3: 'self_minus_one'},
    'wide_routing': {0: 'self_plus_four', 1: 'self'},
    'macrocell_function': {0: 'combinational', 1: 'latch', 2: 't_ff', 3: 'd_ff'},
    'clock_source': {0: 'bclk0', 1: 'bclk1', 2: 'bclk2', 3: 'bclk3', 4: 'pt', 5: 'inv_pt',
                     6: 'shared_pt', 7: 'gnd'},
    'clock_enable_source': {0: 'pt', 1: 'inv_pt', 2: 'shared_pt', 3: 'always'},
    'init_state': {0: 'set', 1: 'reset'},
    'init_source': {0: 'pt3', 1: 'shared_pt'},
    'async_source': {0: 'pt2', 1: 'disabled'},
    'pt4_output_enable': {0: 'enabled', 1: 'disabled'},
    'macrocell_data': {0: 'input_bypass', 1: 'normal'},
    'output_routing': {k: ('from_mc' if k == 0 else f'from_mc_plus_{k}') for k in range(8)},
    'output_routing_mode': {0: 'fast_bypass', 1: 'fast_bypass_inverted', 2: 'orm', 3: 'orm_bypass'},
    'output_enable_source': {0: 'goe0', 1: 'goe1', 2: 'goe2', 3: 'goe3', 4: 'from_orm_active_high',
                             5: 'from_orm_active_low', 6: 'output_only', 7: 'input_only'},
    'slew_rate': {0: 'fast', 1: 'slow'},
    'drive_type': {0: 'open_drain', 1: 'push_pull'},
    'input_threshold': {0: 'high', 1: 'low'},
    'power_guard': {0: 'from_bie', 1: 'disabled'},
    'bclk_polarity': {0: 'both_inverted', 1: 'first_complemented', 2: 'second_complemented',
                      3: 'both_non_inverted'},
    'shared_pt_clk_polarity': {0: 'negative', 1: 'positive'},
    'shared_pt_init_polarity': {0: 'active_low', 1: 'active_high'},
    'shared_pt_oe_bus': {0: 'enabled', 1: 'disabled'},
    'goe_polarity': {0: 'active_low', 1: 'active_high'},
    'goe_source': {0: 'pin', 1: 'shared_pt_oe_bus'},
    'zero_hold_time': {0: 'enabled', 1: 'disabled'},
    'osctimer.enable': {0: 'dynamic_disable', 1: 'always_on'},
    'osctimer.reset': {0: 'resettable', 1: 'free_run'},
    'osctimer.timer_out': {0: 'enabled', 1: 'disabled'},
    'osctimer.osc_out': {0: 'enabled', 1: 'disabled'},
    'osctimer.timer_div': {0: 'div128', 1: 'div1048576', 2: 'div1024'},
}
PULLS = ['pullup', 'pulldown', 'keeper', 'float']      # enum Lc4kPull

MC_FIELDS = [  # (C enum suffix, feature)
    ('PT0_XOR', 'pt0_xor'), ('INVERT', 'invert'), ('CLUSTER', 'cluster_routing'),
    ('WIDE', 'wide_routing'), ('FUNC', 'macrocell_function'), ('CLOCK', 'clock_source'),
    ('CE', 'clock_enable_source'), ('INIT_STATE', 'init_state'), ('INIT_SOURCE', 'init_source'),
    ('ASYNC', 'async_source'), ('PT4_OE', 'pt4_output_enable'), ('INPUT_REG', 'macrocell_data'),
]
IO_FIELDS = [
    ('ORP', 'output_routing'), ('ORP_MODE', 'output_routing_mode'), ('OE', 'output_enable_source'),
    ('SLEW', 'slew_rate'), ('DRIVE', 'drive_type'), ('THRESHOLD', 'input_threshold'),
    ('PULL', 'bus_maintenance'), ('POWER_GUARD', 'power_guard'),
]
GLB_FIELDS = ['BCLK01', 'BCLK23', 'CLK_POL', 'INIT_POL', 'OE_BUS0', 'OE_BUS1', 'OE_BUS2', 'OE_BUS3']
GLOBAL_FIELDS = ['GOE_POL0', 'GOE_POL1', 'GOE_POL2', 'GOE_POL3', 'GOE_SRC0', 'GOE_SRC1',
                 'ZERO_HOLD', 'PULL', 'OSC_ENABLE', 'OSC_RESET', 'OSC_TIMER_OUT', 'OSC_OUT',
                 'OSC_DIV']
INPUT_FIELDS = ['THRESHOLD', 'PULL', 'POWER_GUARD']

# pin kinds (enum Lc4kPinKind)
PIN_KINDS = {'no_connect': 'NC', 'gnd': 'GND', 'gndo': 'GNDIO', 'vcc_core': 'VCC', 'vcco': 'VCCIO',
             'tck': 'TCK', 'tdi': 'TDI', 'tdo': 'TDO', 'tms': 'TMS'}
PACKAGES = {  # RE4k package -> (FuseCraft name, part list name, part number letters)
    'TQFP44': ('tq44', '44TQFP', 'T'), 'TQFP48': ('tq48', '48TQFP', 'T'),
    'TQFP100': ('tq100', '100TQFP', 'T'), 'TQFP128': ('tq128', '128TQFP', 'T'),
    'TQFP144': ('tq144', '144TQFP', 'T'), 'csBGA56': ('cs56', '56csBGA', 'M'),
    'csBGA64': ('cs64', '64csBGA', 'M'), 'csBGA132': ('cs132', '132csBGA', 'M'),
    'csBGA144': ('cs144', '144csBGA', 'M'), 'ucBGA64': ('uc64', '64ucBGA', 'UM'),
    'ucBGA132': ('uc132', '132ucBGA', 'UM'),
}
SERIES = ['V', 'B', 'C', 'ZC', 'ZE']


class DataError(Exception):
    pass


def fail(message):
    raise DataError(message)


# ---------------------------------------------------------------------------
# RE4k data

TOKEN = re.compile(r'\(|\)|[^\s()]+')


def parse_sx(text, where):
    stack = [[]]
    for t in TOKEN.findall(text):
        if t == '(':
            stack.append([])
        elif t == ')':
            if len(stack) < 2:
                fail(f'{where}: unbalanced parentheses')
            x = stack.pop()
            stack[-1].append(x)
        else:
            stack[-1].append(int(t) if re.fullmatch(r'-?\d+', t) else t)
    if len(stack) != 1:
        fail(f'{where}: unbalanced parentheses')
    return stack[0]


class Fuse:
    __slots__ = ('row', 'col', 'weight', 'source')

    def __init__(self, row, col, weight, source):
        self.row, self.col, self.weight, self.source = row, col, weight, source


def walk(node, path, out, where):
    """Collect the fuses below node as (path, Fuse); path is a tuple of
    (kind, key) items: ('glb', n), ('mc', n), ('gi', n), ('pin', p), ('goe', n),
    ('clk', (a, b)) or (name,) for a named sub-feature."""
    for x in node:
        if not isinstance(x, list) or not x:
            continue
        head = x[0]
        if head == 'fuse':
            weight, source = 1, []
            for y in x[3:]:
                if isinstance(y, list) and y[0] == 'value' and len(y) == 2:
                    weight = y[1]
                else:
                    source.append(y)
            out.append((path, Fuse(x[1], x[2], weight, source)))
        elif head in ('value', 'name'):
            continue
        elif head in ('glb', 'mc', 'gi'):
            out_path = path + ((head, x[1]),)
            walk(x[2:], out_path, out, where)
        elif head == 'pin':
            walk([y for y in x[2:] if not (isinstance(y, list) and y[0] in ('glb', 'mc', 'clk', 'oe', 'info'))],
                 path + (('pin', x[1]),), out, where)
        elif head == 'clk':
            walk(x[3:], path + (('clk', (x[1], x[2])),), out, where)
        elif re.fullmatch(r'goe\d', head):
            walk(x[1:], path + (('goe', int(head[3:])),), out, where)
        elif head in ('enable', 'reset', 'timer_out', 'osc_out', 'timer_div'):
            walk(x[1:], path + ((head,),), out, where)
        elif head in ('row', 'column'):
            continue
        else:
            fail(f'{where}: unknown item {head}')


def values_of(node):
    return {x[1]: x[2] for x in node if isinstance(x, list) and x and x[0] == 'value' and len(x) == 3}


class Device:
    """One RE4k device directory."""

    def __init__(self, root, group, name):
        self.name = name
        self.dir = os.path.join(root, group, name)
        self.features = {}
        for f in sorted(os.listdir(self.dir)):
            if not f.endswith('.sx'):
                continue
            path = os.path.join(self.dir, f)
            top = parse_sx(open(path, encoding='utf-8').read(), path)
            if len(top) != 1 or top[0][0] != name:
                fail(f'{path}: not a {name} file')
            for feat in top[0][1:]:
                if feat[0] in self.features:
                    fail(f'{path}: {feat[0]} twice')
                self.features[feat[0]] = feat
        self.pins = []
        with open(os.path.join(self.dir, 'pins.csv'), encoding='utf-8') as fp:
            for row in csv.DictReader(fp):
                self.pins.append(row)
        self.pin = {p['pin']: p for p in self.pins}

    def fuses(self, feature):
        feat = self.features.get(feature)
        if feat is None:
            return None
        out = []
        walk(feat[1:], (), out, f'{self.name} {feature}')
        values = values_of(feat[1:])
        key = feature
        # a package without some pads lists the values it could check
        if feature in ENCODINGS and any(ENCODINGS[feature].get(k) != v for k, v in values.items()):
            fail(f'{self.name} {feature}: values {values} are not the known ones')
        return out, values

    def pin_cell(self, pin):
        p = self.pin[str(pin)]
        if p['type'] != 'io':
            return None
        return int(p['glb']) * 16 + int(p['mc'])


def bits_value(fuses, where):
    """order a field's fuses by weight; weights must be 1, 2, 4..."""
    fuses = sorted(fuses, key=lambda f: f.weight)
    if [f.weight for f in fuses] != [1 << i for i in range(len(fuses))]:
        fail(f'{where}: field weights {[f.weight for f in fuses]}')
    return [(f.row, f.col) for f in fuses]


# ---------------------------------------------------------------------------
# part list and array table

def read_parts(path):
    parts = []
    section = None
    for line in open(path, encoding='latin-1'):
        line = line.strip()
        if line.startswith('['):
            section = line
            continue
        if section != '[Generic Devices]' or not line or line.startswith(';'):
            continue
        key, value = line.split('=', 1)
        f = value.split(',')
        parts.append(dict(key=key, devfile=f[0], part=f[1], speed=f[2], package=f[3], temp=f[4]))
    return parts


def read_arrays(path):
    rows = {}
    with open(path, encoding='utf-8') as fp:
        for r in csv.DictReader(fp, delimiter='\t'):
            rows[r['device']] = r
    return rows


# ---------------------------------------------------------------------------
# dies

SRC_MC, SRC_IO, SRC_CLK, SRC_IN, SRC_NONE = 0x0000, 0x1000, 0x2000, 0x3000, 0xF000


class Die:
    def __init__(self, re4k, spec, arrays):
        self.cname, self.label, group, names, grp_ref, self.ze = spec
        self.devices = [Device(re4k, group, n) for n in names]
        self.ref = self.devices[0] if names[0].endswith(grp_ref.split('_')[1]) else None
        self.grp_dev = Device(re4k, group, grp_ref)
        size = int(group[2:]) % 1000
        self.n_glbs = size // 16
        self.build_columns()
        self.build_rows(arrays)
        self.build_inputs()
        self.build_grp()
        self.build_fields()
        self.build_glb_global()

    # PT columns and the column of each macrocell's configuration
    def build_columns(self):
        self.pt_col = None
        for d in self.devices + [self.grp_dev]:
            feat = d.features['product_terms']
            cols = {}
            for g in feat[1:]:
                if not isinstance(g, list):
                    continue
                if g[0] == 'gi':
                    gi = g[1]
                    if g[2] != ['row', 2 * gi, 'normal'] or g[3] != ['row', 2 * gi + 1, 'inverted']:
                        fail(f'{d.name}: GI {gi} rows')
                    continue
                if g[0] != 'glb':
                    continue
                glb = g[1]
                for item in g[2:]:
                    if item[0] == 'mc':
                        for c in item[2:]:
                            k = int(c[2][2:])
                            cols[(glb, item[1] * 5 + k)] = c[1]
                    elif item[0] == 'column':
                        k = {'shared_pt_init': 80, 'shared_pt_clk': 81, 'shared_pt_enable': 82}[item[2]]
                        cols[(glb, k)] = item[1]
            pt_col = []
            for glb in range(self.n_glbs):
                base = cols[(glb, 0)]
                for k in range(83):
                    if cols.get((glb, k)) != base + k:
                        fail(f'{d.name}: PT column of GLB {glb} PT {k}')
                pt_col.append(base)
            if self.pt_col is None:
                self.pt_col = pt_col
            elif pt_col != self.pt_col:
                fail(f'{d.name}: PT columns differ from the other packages')
        self.mc_col = [self.pt_col[g] + 5 * m + (0 if m & 1 else 4)
                       for g in range(self.n_glbs) for m in range(16)]

    def build_rows(self, arrays):
        maxrow = maxcol = 0
        for d in self.devices:
            for feat in d.features:
                if feat == 'product_terms':
                    continue
                got = d.fuses(feat)
                for _, f in got[0]:
                    maxrow, maxcol = max(maxrow, f.row), max(maxcol, f.col)
        self.rows = 100 if maxrow >= 95 else 95
        self.cols = None
        self.arrays = arrays
        self.width_check = maxcol

    def build_inputs(self):
        """pads: I/O cells, clock pins, dedicated inputs; each package pin
        is mapped to one of them."""
        self.clock_glb = [None] * 4
        self.goe_cell = [None, None]
        inputs = []         # dedicated inputs: (glb, pin number in the reference package)
        ref = self.grp_dev
        for p in ref.pins:
            if p['type'] == 'clock':
                self.clock_glb[int(p['clk'])] = int(p['glb'])
            if p['oe']:
                self.goe_cell[int(p['oe'])] = int(p['glb']) * 16 + int(p['mc'])
        # dedicated inputs of the reference package: those without an I/O
        # cell; a package whose input pin is an I/O cell maps it below
        self.inputs_ref = [p for p in ref.pins if p['type'] == 'input']
        if None in self.clock_glb:
            fail(f'{self.label}: clock pins')

    def source_of(self, dev, fuse, where):
        s = fuse.source
        if s == [['unused']]:
            return SRC_NONE
        attrs = {}
        pin = None
        items = s
        if len(s) == 1 and s[0][0] == 'pin':
            pin = s[0][1]
            items = s[0][2:]
        for y in items:
            if y[0] in ('glb', 'mc', 'clk', 'oe'):
                attrs[y[0]] = y[1]
            elif y[0] == 'info' and y[1] == 'input':
                attrs['input'] = 1
            elif y[0] == 'name':
                pass
            else:
                fail(f'{where}: source {s}')
        if pin is None:
            if set(attrs) != {'glb', 'mc'}:
                fail(f'{where}: source {s}')
            return SRC_MC | (attrs['glb'] * 16 + attrs['mc'])
        if 'clk' in attrs:
            return SRC_CLK | attrs['clk']
        if 'mc' in attrs:
            return SRC_IO | (attrs['glb'] * 16 + attrs['mc'])
        return ('pin', pin, attrs.get('glb'))

    def build_grp(self):
        fuses, _ = self.grp_dev.fuses('global_routing_pool')
        table = {}
        inputs = {}
        for path, f in fuses:
            (_, glb), (_, gi) = path
            src = self.source_of(self.grp_dev, f, f'{self.grp_dev.name} GLB {glb} GI {gi}')
            if isinstance(src, tuple):
                pin = str(src[1])
                if pin not in inputs:
                    inputs[pin] = len(inputs)
                src = SRC_IN | inputs[pin]
            table.setdefault((glb, gi), []).append((f.row, f.col, src))
        order = sorted(inputs, key=lambda p: int(p))
        renumber = {inputs[p]: i for i, p in enumerate(order)}
        self.inputs = []
        for p in order:
            pin = self.grp_dev.pin[p]
            if pin['type'] != 'input':
                fail(f'{self.label}: GRP pin {p} is not an input')
            self.inputs.append(int(pin['glb']))
        self.input_pin_ref = order
        sizes = {len(v) for v in table.values()}
        if len(sizes) != 1 or len(table) != self.n_glbs * 36:
            fail(f'{self.label}: GI multiplexer sizes {sizes}')
        self.mux = sizes.pop()
        self.gi = []
        positions = set()
        for glb in range(self.n_glbs):
            for gi in range(36):
                opts = []
                for r, c, s in table[(glb, gi)]:
                    if s & 0xF000 == SRC_IN:
                        s = SRC_IN | renumber[s & 0xFFF]
                    if (r, c) in positions:
                        fail(f'{self.label}: GI fuse {r} {c} twice')
                    positions.add((r, c))
                    if r >= 72:
                        fail(f'{self.label}: GI fuse row {r}')
                    opts.append((r, c, s))
                self.gi.append(opts)
        # every package must agree; record which pads its pins bond
        self.package_pads = {}
        for d in self.devices:
            fl, _ = d.fuses('global_routing_pool')
            got = {}
            for path, f in fl:
                (_, glb), (_, gi) = path
                got[(f.row, f.col)] = (glb, gi, f)
            if set(got) != positions:
                fail(f'{d.name}: GI fuses differ from {self.grp_dev.name}')
            pads = {}
            for glb in range(self.n_glbs):
                for gi in range(36):
                    for r, c, s in self.gi[glb * 36 + gi]:
                        g2, i2, f = got[(r, c)]
                        if (g2, i2) != (glb, gi):
                            fail(f'{d.name}: GI fuse {r} {c} in another GI')
                        mine = self.source_of(d, f, d.name)
                        if mine == SRC_NONE:
                            continue
                        if isinstance(mine, tuple):
                            # an input pin of this package: the pad of the
                            # die's source at this fuse
                            if s & 0xF000 not in (SRC_IO, SRC_IN):
                                fail(f'{d.name}: input pin {mine[1]} at {r} {c} is {s:#x}')
                            pads.setdefault(str(mine[1]), set()).add(s)
                        elif mine != s:
                            if s & 0xF000 == SRC_IO and mine & 0xF000 == SRC_IO:
                                fail(f'{d.name}: GI fuse {r} {c} selects {mine:#x}, not {s:#x}')
                            fail(f'{d.name}: GI fuse {r} {c} selects {mine:#x}, not {s:#x}')
            for pin, srcs in pads.items():
                if len(srcs) != 1:
                    fail(f'{d.name}: pin {pin} is several pads {srcs}')
            self.package_pads[d.name] = {p: s.pop() for p, s in pads.items()}

    def pad_of(self, dev, pin):
        """the pad of a package pin: (kind, index)"""
        p = dev.pin[pin]
        t = p['type']
        if t == 'io':
            return ('IO', int(p['glb']) * 16 + int(p['mc']))
        if t == 'clock':
            return ('CLK', int(p['clk']))
        if t == 'input':
            s = self.package_pads[dev.name].get(pin)
            if s is None:
                # an input pin that no GI reaches in this package's data:
                # the reference package's input at the same pin name
                if pin in self.input_pin_ref and dev.name.split('_')[1] == self.grp_dev.name.split('_')[1]:
                    return ('IN', self.input_pin_ref.index(pin))
                fail(f'{dev.name}: input pin {pin} has no GRP source')
            if s & 0xF000 == SRC_IO:
                return ('IO', s & 0xFFF)
            return ('IN', s & 0xFFF)
        return (PIN_KINDS[t], 0)

    def collect(self, feature, per, where_kind):
        """fuses of a per-macrocell or per-I/O feature, over all packages:
        {cell: [(row, col)...]} ordered by weight"""
        out = {}
        for d in self.devices:
            got = d.fuses(feature)
            if got is None:
                continue
            fl, _ = got
            groups = {}
            for path, f in fl:
                if per == 'mc':
                    (_, glb), (_, mc) = path
                    key = ('IO', glb * 16 + mc)
                else:
                    (_, pin), = path
                    key = self.pad_of(d, str(pin))
                groups.setdefault(key, []).append(f)
            for key, fs in groups.items():
                bits = bits_value(fs, f'{d.name} {feature} {key}')
                if key in out and out[key] != bits:
                    fail(f'{d.name} {feature} {key}: {bits} differs from {out[key]}')
                out[key] = bits
        return out

    def relative(self, feature, cells, where):
        """the fuses of a field relative to the configuration column of its
        macrocell: one pattern for the even and one for the odd macrocells"""
        pattern = [None, None]
        for cell, bits in sorted(cells.items()):
            col = self.mc_col[cell]
            rel = [(r, c - col) for r, c in bits]
            k = cell & 1
            if pattern[k] is None:
                pattern[k] = rel
            elif rel != pattern[k]:
                fail(f'{self.label} {feature}: cell {cell} has {rel}, others {pattern[k]}')
        return [p or [] for p in pattern]

    def build_fields(self):
        self.mc_fields = {}
        mcs = None
        for name, feature in MC_FIELDS:
            per = 'pin' if feature == 'macrocell_data' else 'mc'
            got = self.collect(feature, per, name)
            cells = {k[1]: v for k, v in got.items() if k[0] == 'IO'}
            if per == 'mc':
                if set(cells) != set(range(self.n_glbs * 16)):
                    fail(f'{self.label} {feature}: macrocells {sorted(cells)}')
            self.mc_fields[name] = self.relative(feature, cells, name)
        self.io_fields = {}
        io_cells = None
        self.input_fields = {}
        for name, feature in IO_FIELDS:
            if feature == 'bus_maintenance' and not self.ze:
                continue
            if feature == 'power_guard' and not self.ze:
                continue
            if feature == 'output_routing_mode' and self.ze:
                continue
            got = self.collect(feature, 'pin', name)
            cells = {k[1]: v for k, v in got.items() if k[0] == 'IO'}
            if io_cells is None:
                io_cells = set(cells)
            elif set(cells) != io_cells:
                fail(f'{self.label} {feature}: I/O cells {sorted(set(cells) ^ io_cells)}')
            self.io_fields[name] = self.relative(feature, cells, name)
            if name in INPUT_FIELDS:
                for k, v in got.items():
                    if k[0] != 'IO':
                        self.input_fields.setdefault(k, {})[name] = v
        masks = {sum(1 << (c % 16) for c in io_cells if c // 16 == g) for g in range(self.n_glbs)}
        if len(masks) != 1:
            fail(f'{self.label}: I/O cells differ between GLBs')
        self.io_mask = masks.pop()
        self.io_masks = [self.io_mask] * self.n_glbs
        self.orp_base = list(range(16))
        # input registers exist where there is an I/O cell
        mask = {c for c in range(self.n_glbs * 16)}
        if set(io_cells) - mask:
            fail(f'{self.label}: I/O cell out of range')
        want = ['THRESHOLD'] + (['PULL', 'POWER_GUARD'] if self.ze else [])
        for k in [('CLK', n) for n in range(4)] + [('IN', n) for n in range(len(self.inputs))]:
            got = self.input_fields.get(k, {})
            if sorted(got) != sorted(want):
                fail(f'{self.label}: input {k} has fields {sorted(got)}')
        # every relative fuse must fall on its own cell's column area
        used = {}
        for table in (self.mc_fields, self.io_fields):
            for name, pattern in table.items():
                for cell in range(self.n_glbs * 16):
                    if (table is self.io_fields or name == 'INPUT_REG') and \
                            not (self.io_mask >> (cell % 16)) & 1:
                        continue
                    if not pattern[cell & 1]:
                        fail(f'{self.label} {name}: no fuses for cell {cell}')
                    for r, dc in pattern[cell & 1]:
                        if r < 72 or r >= self.rows:
                            fail(f'{self.label} {name}: row {r}')
                        key = (r, self.mc_col[cell] + dc)
                        if key in used:
                            fail(f'{self.label}: fuse {key} is {used[key]} and {name}')
                        used[key] = name
        self.used = used

    def single(self, feature, where):
        got = None
        for d in self.devices:
            g = d.fuses(feature)
            if g is None:
                fail(f'{d.name}: no {feature}')
            fl, _ = g
            v = sorted((p, f.row, f.col, f.weight) for p, f in fl)
            if got is not None and v != got:
                fail(f'{d.name} {feature}: differs from the other packages')
            got = v
        return got

    def build_glb_global(self):
        glb = [dict() for _ in range(self.n_glbs)]

        def put(g, name, bits):
            if name in glb[g]:
                fail(f'{self.label}: GLB {g} {name} twice')
            glb[g][name] = bits

        groups = {}
        for p, r, c, w in self.single('bclk_polarity', ''):
            (_, g), (_, pair) = p
            name = {(0, 1): 'BCLK01', (2, 3): 'BCLK23'}[pair]
            groups.setdefault((g, name), []).append(Fuse(r, c, w, None))
        for feature, name in (('shared_pt_clk_polarity', 'CLK_POL'), ('shared_pt_init_polarity', 'INIT_POL')):
            for p, r, c, w in self.single(feature, ''):
                (_, g), = p
                groups.setdefault((g, name), []).append(Fuse(r, c, w, None))
        goes = self.single('goe_polarity', '')
        bus = [x for x in self.devices[0].fuses('shared_pt_oe_bus')[0]]
        for p, f in bus:
            (_, g), (_, k) = p
            groups.setdefault((g, f'OE_BUS{k}'), []).append(f)
        for (g, name), fs in groups.items():
            put(g, name, bits_value(fs, f'{self.label} GLB {g} {name}'))
        self.n_bus = 2 if self.n_glbs == 2 else 4
        for g in range(self.n_glbs):
            want = GLB_FIELDS[:4 + self.n_bus]
            if sorted(glb[g]) != sorted(want):
                fail(f'{self.label}: GLB {g} fields {sorted(glb[g])}')
        self.glb_fields = glb
        gl = {}
        for p, r, c, w in goes:
            (_, k), = p
            gl[f'GOE_POL{k}'] = [(r, c)]
        if self.n_glbs > 2:
            for p, r, c, w in self.single('goe_source', ''):
                (_, k), = p
                gl[f'GOE_SRC{k}'] = [(r, c)]
        elif self.devices[0].fuses('goe_source') is not None:
            fail(f'{self.label}: GOE source on the LC4032')
        (p, r, c, w), = self.single('zero_hold_time', '')
        gl['ZERO_HOLD'] = [(r, c)]
        if not self.ze:
            fs = [Fuse(r, c, w, None) for p, r, c, w in self.single('bus_maintenance', '')
                  if p == ()]
            gl['PULL'] = bits_value(fs, f'{self.label} pull')
            for d in self.devices:
                v = values_of(d.features['bus_maintenance'][1:])
                if v != {3: 'pullup', 2: 'keeper', 1: 'float', 0: 'pulldown'}:
                    fail(f'{d.name}: bus maintenance values {v}')
            self.pull_code = ['pulldown', 'float', 'keeper', 'pullup']
        else:
            for name in ('enable', 'reset', 'timer_out', 'osc_out', 'timer_div'):
                fs = []
                for p, r, c, w in self.single('osctimer', ''):
                    if p == ((name,),):
                        fs.append(Fuse(r, c, w, None))
                gl['OSC_' + {'enable': 'ENABLE', 'reset': 'RESET', 'timer_out': 'TIMER_OUT',
                             'osc_out': 'OUT', 'timer_div': 'DIV'}[name]] = bits_value(fs, name)
            for d in self.devices:
                feat = d.features['osctimer']
                for sub in feat[1:]:
                    want = ENCODINGS['osctimer.' + sub[0]]
                    if values_of(sub[1:]) != want:
                        fail(f'{d.name}: osctimer {sub[0]} values')
                v = values_of(d.features['bus_maintenance'][1:])
                if v != {0: 'pullup', 1: 'keeper', 2: 'float', 3: 'pulldown'}:
                    fail(f'{d.name}: bus maintenance values {v}')
            self.pull_code = ['pullup', 'keeper', 'float', 'pulldown']
        self.global_fields = gl
        # no fuse used twice
        used = dict(self.used)
        for g in range(self.n_glbs):
            for name, bits in glb[g].items():
                for b in bits:
                    if b in used:
                        fail(f'{self.label}: fuse {b} is {used[b]} and GLB {name}')
                    used[b] = name
        for name, bits in gl.items():
            for b in bits:
                if b in used:
                    fail(f'{self.label}: fuse {b} is {used[b]} and {name}')
                used[b] = name
        for k, fields in self.input_fields.items():
            for name, bits in fields.items():
                for b in bits:
                    if b in used:
                        fail(f'{self.label}: fuse {b} is {used[b]} and {k} {name}')
                    used[b] = name


# ---------------------------------------------------------------------------
# packages and parts

def ball_key(name):
    m = re.fullmatch(r'([A-Z]+)(\d+)', name)
    if not m:
        fail(f'ball {name}')
    return (len(m.group(1)), m.group(1), int(m.group(2)))


class Package:
    def __init__(self, die, dev, bsdldir):
        self.die = die
        pkg = dev.name.split('_')[1]
        self.name, self.list_name, self.letters = PACKAGES[pkg]
        self.suffix = ''
        names = [p['pin'] for p in dev.pins]
        self.balls = not names[0].isdigit()
        if self.balls:
            names.sort(key=ball_key)
        else:
            nums = sorted(int(n) for n in names)
            if nums != list(range(1, len(nums) + 1)):
                fail(f'{dev.name}: pin numbers')
            names = [str(n) for n in nums]
        self.pins = []
        self.goe = [0, 0]
        for n in names:
            p = dev.pin[n]
            kind, index = die.pad_of(dev, n)
            bank = int(p['bank']) if p['bank'] else 0
            # an I/O cell bonded to an input pin: its output is not
            only = int(kind == 'IO' and p['type'] == 'input')
            self.pins.append((n, kind, bank, index, only))
        size, series = dev.name[2:6], dev.name.split('_')[0][6:]
        self.check_bsdl(dev, bsdl_files(bsdldir, size, series, dev.name.split('_')[1]))

    def check_bsdl(self, dev, files):
        """the logic pins must be those of the boundary-scan description of
        every part in the package; power pins only need to be power pins"""
        for path in files:
            bsdl = read_bsdl(path)
            names = {p[0] for p in self.pins}
            if set(bsdl) != names:
                fail(f'{dev.name}: pins differ from {os.path.basename(path)}: '
                     f'{sorted(set(bsdl) ^ names)[:8]}')
            for name, kind, bank, index, only in self.pins:
                b = bsdl[name]
                where = f'{dev.name} pin {name} ({os.path.basename(path)} {b})'
                m = re.fullmatch(r'IO([A-P]X?)(\d+)(?:_G?OE(\d))?', b)
                if kind == 'IO':
                    if m:
                        glb = ord(m.group(1)[0]) - ord('A') + (16 if 'X' in m.group(1) else 0)
                        if glb * 16 + int(m.group(2)) != index:
                            fail(f'{where}: not I/O cell {index}')
                        if m.group(3) is not None and self.die.goe_cell[int(m.group(3))] != index:
                            fail(f'{where}: GOE pin')
                    elif not re.fullmatch(r'I\d*', b):
                        fail(where)
                elif kind == 'CLK':
                    if not re.fullmatch(f'CLK{index}(_I)?', b):
                        fail(where)
                elif kind == 'IN':
                    if not re.fullmatch(r'I\d*', b):
                        fail(where)
                elif kind in ('TCK', 'TDI', 'TDO', 'TMS'):
                    if b != kind:
                        fail(where)
                elif not re.fullmatch(r'(GND|GNDO?\d|VCC|VCCO\d|NC)', b):
                    fail(where)


def read_bsdl(path):
    text = open(path, encoding='latin-1').read()
    m = re.search(r'PIN_MAP_STRING\s*:=(.*?);', text, re.S)
    if not m:
        fail(f'{path}: no pin map')
    body = ''.join(re.findall(r'"([^"]*)"', m.group(1)))
    pins = {}
    for name, value in re.findall(r'(\w+)\s*:\s*(\([^)]*\)|\w+)', body):
        for pin in value.strip('()').split(','):
            pin = pin.strip()
            if pin in pins:
                fail(f'{path}: pin {pin} twice')
            pins[pin] = name
    return pins


def bsdl_files(bsdldir, size, series, pkg):
    """the boundary-scan descriptions of the parts of an RE4k device"""
    count = re.search(r'\d+', pkg).group(0)
    kind = re.match(r'[a-zA-Z]+', pkg).group(0).upper()
    out = []
    for f in sorted(os.listdir(bsdldir)):
        if series == 'ZE':
            if re.fullmatch(f'(bsdl_)?{size}ZE_{kind}_{count}\\.bsm', f):
                out.append(f)
            continue
        m = re.fullmatch(f'isc_{size}(V|B|C|Z|ZC)_{count}_(Pin_TQFP|Ball_csBGA).*\\.bsm', f)
        if not m or (m.group(2) == 'Pin_TQFP') != (kind == 'TQFP'):
            continue
        if (m.group(1) in ('Z', 'ZC')) == (series == 'ZC'):
            if series != 'ZC' and m.group(1) not in series.replace('x', 'VBC'):
                continue
            out.append(f)
    if not out:
        fail(f'LC{size}{series}_{pkg}: no boundary-scan description')
    return [os.path.join(bsdldir, f) for f in out]


def build(re4k, parts_file, arrays_file, bsdldir, grpdir, cfgdir, pindir):
    arrays = read_arrays(arrays_file)
    part_list = read_parts(parts_file)
    dies = [Die(re4k, spec, arrays) for spec in DIES]
    # the tables of the small dies must give what RE4k gives
    for die in dies:
        cfg_name, grp_name = CHECKED_DIES[die.cname]
        compare_dies(die, TableDie((die.cname, die.label, cfg_name, grp_name, die.ze), grpdir, cfgdir))
    table_dies = [TableDie(spec, grpdir, cfgdir) for spec in TABLE_DIES]
    parts = {}
    packages = {}
    for p in part_list:
        m = re.fullmatch(r'(L[CA])(4032|4064|4128)(V|B|C|ZC|ZE)', p['part'])
        if not m:
            continue
        prefix, size, series = m.groups()
        pkg = [k for k, v in PACKAGES.items() if v[1] == p['package']]
        if len(pkg) != 1:
            fail(f'{p["key"]}: package {p["package"]}')
        pkg = pkg[0]
        found = []
        for die in dies:
            if not die.label.startswith('LC' + size):
                continue
            if (series == 'ZE') != die.ze:
                continue
            for d in die.devices:
                dser = d.name.split('_')[0][6:]
                if d.name.split('_')[1] != pkg:
                    continue
                if dser == series or (dser == 'x' and series in 'VBC') or \
                        (dser == 'V' and series in 'VBC'):
                    found.append((die, d))
        if len(found) != 1:
            fail(f'{p["key"]}: {len(found)} RE4k devices')
        die, d = found[0]
        key = (die.cname, d.name)
        if key not in packages:
            packages[key] = Package(die, d, bsdldir)
        part = parts.setdefault((p['part'], die.cname), dict(name=p['part'], die=die, series=series,
                                                              packages=[]))
        if key not in part['packages']:
            part['packages'].append(key)
    # the large dies: the pins of a package from its pin file
    by_name = {die.cname: die for die in table_dies}
    table_parts = {}
    for p in part_list:
        m = re.fullmatch(r'LC(4256|4384|4512)(V|B|C|ZC|ZE)(/\d+)?', p['part'])
        if not m:
            if re.match(r'L[CA](4256|4384|4512)', p['part']):
                fail(f'{p["key"]}: part {p["part"]}')
            continue
        size, series = m.group(1), m.group(2)
        cname = next((c for r, c in PIN_FILE_DIES if re.fullmatch(r, p['devfile'])), None)
        if cname is None or not cname.startswith(size) or (series == 'ZE') != cname.endswith('ze'):
            fail(f'{p["key"]}: pin file {p["devfile"]}')
        die = by_name[cname]
        if p['package'] not in TABLE_PACKAGES:
            fail(f'{p["key"]}: package {p["package"]}')
        # the two 256-ball LC4256 dies: part number letter A (128 I/O) or B
        suffix = ''
        if size == '4256' and p['package'].startswith('256'):
            suffix = 'B' if cname == '4256_160' else 'A'
            if not re.search(f'256{suffix}[CIE]', p['key']):
                fail(f'{p["key"]}: not the {suffix} package')
        table_parts.setdefault((size, series, cname), {}).setdefault(
            (p['devfile'], p['package'], suffix), set()).add(p['key'])
    for (size, series, cname), pkgs in sorted(table_parts.items()):
        die = by_name[cname]
        name = f'LC{size}{series}'
        part = parts.setdefault((name, cname), dict(name=name, die=die, series=series, packages=[]))
        for (devfile, list_package, suffix) in sorted(pkgs):
            key = (cname, f'{devfile}_{list_package}')
            twin = PIN_FILE_TWINS.get(devfile)
            files = set()
            for (_, ser, c), keys in table_parts.items():
                if c != cname or not any(k[:2] == (devfile, list_package) for k in keys):
                    continue
                found = table_bsdl_files(bsdldir, size, ser, '100TQFP' if twin else list_package,
                                         cname == '4256_160')
                if not found:
                    fail(f'LC{size}{ser} {list_package}: no boundary-scan description')
                files.update(found)
            if key not in packages:
                packages[key] = TablePackage(die, pindir, devfile, list_package, suffix, sorted(files))
            part['packages'].append(key)
    for die in table_dies:
        if None in die.goe_cell:
            fail(f'{die.label}: GOE pins')
        die.finish()
    dies += table_dies
    # JTAG IDs and array sizes
    for (name, cname), part in parts.items():
        die = part['die']
        xname = name + {'4064s': ' (32 I/O)', '4256_160': ' (160 IO)'}.get(cname, '')
        x = arrays.get(xname)
        if x is None:
            fail(f'{xname}: no programming data')
        rows, cols = int(x['RowWidth']), int(x['ColWidth'])
        if rows != die.rows or int(x['TotalFuses']) != rows * cols:
            fail(f'{xname}: array {rows} x {cols}')
        if die.cols is None:
            die.cols = cols
        elif die.cols != cols:
            fail(f'{xname}: columns')
        part['idcode'] = int(x['JtagID'], 16)
        part['idmask'] = int(x['IDMask'], 16)
    for die in dies:
        if die.cols is None or die.width_check >= die.cols:
            fail(f'{die.label}: columns')
        if isinstance(die, TableDie) and die.cols != die.n_blocks * die.block_width:
            fail(f'{die.label}: {die.cols} columns, not {die.n_blocks} blocks of {die.block_width}')
        for glb in range(die.n_glbs):
            if die.pt_col[glb] + 83 > die.cols:
                fail(f'{die.label}: PT columns')
    return dies, packages, parts


# ---------------------------------------------------------------------------
# dies from the switch matrix and configuration tables

# C name, display name, configuration table, switch matrix table, ZE
TABLE_DIES = [
    ('4256', 'LC4256', 'LC4256', 'LC4256', False),
    ('4256ze', 'LC4256ZE', 'LC4256ZE', 'LC4256ZE', True),
    ('4256_160', 'LC4256 (160 I/O)', 'LC4256-160IO', 'LC4256-160IO', False),
    ('4384', 'LC4384', 'LC4384', 'LC4384', False),
    ('4512', 'LC4512', 'LC4512', 'LC4512', False),
    ('4512_128', 'LC4512 (128 I/O)', 'LC4512-128IO', 'LC4512', False),
]
# the RE4k dies and their tables, which must agree
CHECKED_DIES = {'4032': ('LC4032', 'LC4032'), '4032ze': ('LC4032ZE', 'LC4032ZE'),
                '4064s': ('LC4064-32IO', 'LC4064-32IO'), '4064': ('LC4064-64IO', 'LC4064-64IO'),
                '4064ze': ('LC4064ZE', 'LC4064ZE'), '4128': ('LC4128', 'LC4128'),
                '4128ze': ('LC4128ZE', 'LC4128ZE')}
# the die of each pin file of the part list (first match)
PIN_FILE_DIES = [(r'm4e_256_\w+', '4256ze'), (r'm4s_256_160f', '4256_160'),
                 (r'm4[sz]_256_\w+', '4256'), (r'm4s_384_\w+', '4384'),
                 (r'm4s_512_128', '4512_128'), (r'm4s_512_208f', '4512')]
# a pin file that lists the signals of another one line for line, with
# its I/O cells numbered by their index among the I/O cells of the GLB
PIN_FILE_TWINS = {'m4s_256_64c': 'm4s_256_64'}
# ZE: the GLB whose block input enable holds CLK0-3
CLOCK_GLBS = {'4256ze': (0, 7, 8, 15)}
# Boundary-scan descriptions that name a pad wrongly: die, port -> the
# port of the pad (its place in the boundary register and the pin files)
BSDL_ERRATA = {('4512', 'IOC1'): 'IOC2', ('4512_128', 'IOC1'): 'IOC2'}

TABLE_PACKAGES = {  # part list package -> (FuseCraft name, part number letters)
    '100TQFP': ('tq100', 'T'), '144TQFP': ('tq144', 'T'), '176TQFP': ('tq176', 'T'),
    '100caBGA': ('ca100', 'C'), '132csBGA': ('cs132', 'M'), '144csBGA': ('cs144', 'M'),
    '256fpBGA': ('fp256', 'F'), '256ftBGA': ('ft256', 'FT'),
}

# what the field values of the tables mean; the C code takes the raw values
TABLE_MEANINGS = {
    'pt0_xor': r'^0=PT0 drives XOR input, 1=not', 'invert': r'^1=invert the sum.*0=not$',
    'cluster_routing': r'0=to MC n-2, 1=own MC n, 2=to n\+1, 3=to n-1$',
    'wide_routing': r'^0=cluster sum to cluster n\+4 .*1=own$',
    'mc_func': r'0=combinatorial, 1=latch, 2=T FF, 3=D FF$',
    'clock_source': r'0\.\.3=BCLK0\.\.3, 4=PT1, 5=/PT1, 6=shared clock PT, 7=none',
    'ce_source': r'0=PT2, 1=/PT2, 2=shared clock PT, 3=always enabled$',
    'init_state': r'^0=init sets \(Q=1\), 1=init resets \(Q=0\)$',
    'init_source': r'^0=PT3, 1=shared init PT$', 'async_source': r'^0=PT2 drives the async .*1=off$',
    'pt4_oe': r'^0=PT4 is the OE term .*1=PT4 in the sum$',
    'input_bypass': r'^0=register D from the I/O pin .*1=from the logic$',
    'output_routing': r'ORP input v', 'output_routing_mode':
    r'0=5-PT fast bypass, 1=fast bypass inverted, 2=ORM, 3=ORM bypass$',
    'oe_source': r'0\.\.3=GOE0\.\.3, 4=PT4 via ORM active high, 5=PT4 via ORM active low, '
                 r'6=always on \(output\), 7=off \(input\)$',
    'slew': r'^0=fast, 1=slow$', 'drive': r'^0=open drain, 1=push-pull$',
    'threshold': r'^0=high .*1=low ', 'power_guard': r'^0=power guard from the GLB BIE .*1=off$',
    'bus_maintenance': r'0=pull-down, 1=float, 2=keeper, 3=pull-up$|'
                       r'0=pull-up, 1=keeper, 2=float, 3=pull-down$',
    'input_bus_maintenance': r'0=pull-up, 1=keeper, 2=float, 3=pull-down$',
    'input_power_guard': r'^0=from BIE, 1=off$', 'input_threshold': r'^0=high, 1=low',
    'bclk_polarity': r'1=true, 0=complement', 'shared_pt_clk_polarity': r'^1=positive, 0=negative$',
    'shared_pt_init_polarity': r'^1=active high, 0=active low$',
    'shared_pt_oe_bus': r'^0=shared enable PT drives OE bus bit, 1=not$',
    'goe_polarity': r'^0=active low, 1=active high$', 'goe_source': r'^0=pin, 1=shared PT OE bus$',
    'zero_hold_time': r'^0=on .*1=off$', 'osctimer_enable': r'^1=always on, 0=dynamic disable$',
    'osctimer_reset': r'^1=free run, 0=resettable$', 'osctimer_osc_out': r'^0=enabled, 1=disabled$',
    'osctimer_timer_out': r'^0=enabled, 1=disabled$',
    # the weights of the divider fuses are swapped below: these values
    # become 0 128, 2 1024, 1 1048576
    'osctimer_div': r'0=/128, 1=/1024, 2=/1048576', 'unused': r'',
}
TABLE_MC = {'pt0_xor': 'PT0_XOR', 'invert': 'INVERT', 'cluster_routing': 'CLUSTER',
            'wide_routing': 'WIDE', 'mc_func': 'FUNC', 'clock_source': 'CLOCK', 'ce_source': 'CE',
            'init_state': 'INIT_STATE', 'init_source': 'INIT_SOURCE', 'async_source': 'ASYNC',
            'pt4_oe': 'PT4_OE', 'input_bypass': 'INPUT_REG'}
TABLE_IO = {'output_routing': 'ORP', 'output_routing_mode': 'ORP_MODE', 'oe_source': 'OE',
            'slew': 'SLEW', 'drive': 'DRIVE', 'threshold': 'THRESHOLD', 'bus_maintenance': 'PULL',
            'power_guard': 'POWER_GUARD'}
TABLE_GLOBAL = {'zero_hold_time': 'ZERO_HOLD', 'bus_maintenance': 'PULL',
                'osctimer_enable': 'OSC_ENABLE', 'osctimer_reset': 'OSC_RESET',
                'osctimer_timer_out': 'OSC_TIMER_OUT', 'osctimer_osc_out': 'OSC_OUT',
                'osctimer_div': 'OSC_DIV'}
TABLE_INPUT = {'input_threshold': 'THRESHOLD', 'input_bus_maintenance': 'PULL',
               'input_power_guard': 'POWER_GUARD'}


def read_tsv(path):
    with open(path, encoding='utf-8') as fp:
        lines = [line for line in fp if not line.startswith('#')]
    return list(csv.DictReader(lines, delimiter='\t'))


def glb_number(name, where):
    m = re.fullmatch(r'([A-P])(X?)', name)
    if not m:
        fail(f'{where}: GLB {name}')
    return ord(m.group(1)) - ord('A') + (16 if m.group(2) else 0)


def cell_number(name, where):
    m = re.fullmatch(r'([A-P]X?)(\d+)', name)
    if not m or int(m.group(2)) > 15:
        fail(f'{where}: macrocell {name}')
    return glb_number(m.group(1), where) * 16 + int(m.group(2))


class TableDie:
    """A die from its switch matrix table (one row per GLB input option:
    GLB, input, option, row, column, kind and number of the source) and its
    configuration table (one row per fuse: row, column, scope, macrocell,
    I/O cell, GLB or pin, field, weight, meaning of the values)."""

    def __init__(self, spec, grpdir, cfgdir):
        self.cname, self.label, cfg_name, grp_name, self.ze = spec
        where = self.label
        cfg = read_tsv(os.path.join(cfgdir, cfg_name + '.tsv'))
        grp = read_tsv(os.path.join(grpdir, grp_name + '.tsv'))
        for r in cfg:
            pattern = TABLE_MEANINGS.get(r['feature'])
            if pattern is None:
                fail(f'{where}: unknown field {r["feature"]}')
            if r['value_meaning'] and not re.search(pattern, r['value_meaning']):
                fail(f'{where} {r["feature"]}: values "{r["value_meaning"]}"')
        self.n_glbs = 1 + max(int(r['glb']) for r in grp)
        self.rows = 100 if max(int(r['row']) for r in cfg) >= 95 else 95
        self.cols = None
        self.width_check = max(int(r['col']) for r in cfg + grp)
        self.build_grp(grp, where)
        self.build_columns(where)
        self.build_config(cfg, where)
        self.inputs = []
        self.inputs_ref = []
        self.clock_glb = list(CLOCK_GLBS.get(self.cname, (0, 0, 0, 0)))
        self.goe_cell = [None, None]
        self.n_bus = 2 if self.n_glbs == 2 else 4

    def build_grp(self, grp, where):
        table = {}
        for r in grp:
            glb, gi, k = int(r['glb']), int(r['gi']), int(r['k'])
            kind, num = r['kind'], int(r['src_num'])
            if kind == 'mc':
                src = SRC_MC | (glb_number(r['src_glb'], where) * 16 + num)
            elif kind == 'io':
                src = SRC_IO | (glb_number(r['src_glb'], where) * 16 + num)
            elif kind == 'clk':
                src = SRC_CLK | num
            elif kind == 'in':
                src = SRC_IN | num
            else:
                fail(f'{where}: source kind {kind}')
            opts = table.setdefault((glb, gi), {})
            if k in opts:
                fail(f'{where}: GLB {glb} GI {gi} option {k} twice')
            opts[k] = (int(r['row']), int(r['col']), src)
        sizes = {len(v) for v in table.values()}
        if len(sizes) != 1 or len(table) != self.n_glbs * 36:
            fail(f'{where}: GI multiplexer sizes {sizes}')
        self.mux = sizes.pop()
        self.gi = []
        positions = set()
        self.n_in = 0
        for glb in range(self.n_glbs):
            for gi in range(36):
                opts = table[(glb, gi)]
                if sorted(opts) != list(range(self.mux)):
                    fail(f'{where}: GLB {glb} GI {gi} options')
                srcs = [opts[k][2] for k in range(self.mux)]
                if len(set(srcs)) != len(srcs):
                    fail(f'{where}: GLB {glb} GI {gi} has a source twice')
                for r, c, s in opts.values():
                    if (r, c) in positions or r >= 72:
                        fail(f'{where}: GI fuse {r} {c}')
                    positions.add((r, c))
                    if s & 0xF000 == SRC_IN:
                        self.n_in = max(self.n_in, (s & 0xFFF) + 1)
                self.gi.append([opts[k] for k in range(self.mux)])
        self.grp_positions = positions

    def build_columns(self, where):
        """the product terms of a GLB: 83 columns after the GI multiplexer
        columns of its block; the blocks from the right, two GLBs each on
        the dies with eight GLBs or more (the second one first in every
        other pair). A multiplexer column holds an option of every input
        of both GLBs of a pair, or two options of every input of a GLB."""
        pair = self.n_glbs >= 8
        w = self.mux if pair else self.mux // 2
        width = w + (166 if pair else 83)
        blocks = self.n_glbs // (2 if pair else 1)
        self.block_width, self.n_blocks = width, blocks
        self.pt_col = []
        for g in range(self.n_glbs):
            b = g // 2 if pair else g
            start = (blocks - 1 - b) * width
            self.pt_col.append(start + w + (83 * ((g ^ (g >> 1)) & 1) if pair else 0))
            for gi in range(36):
                for r, c, s in self.gi[g * 36 + gi]:
                    if not start <= c < start + w:
                        fail(f'{where}: GI fuse {r} {c} of GLB {g} outside its block')
        self.mc_col = [self.pt_col[g] + 5 * m + (0 if m & 1 else 4)
                       for g in range(self.n_glbs) for m in range(16)]

    def build_config(self, cfg, where):
        mc, io, glb, gl, inp = {}, {}, {}, {}, {}
        orp = {}
        used = {}
        for r in cfg:
            row, col, w = int(r['row']), int(r['col']), int(r['bit'])
            if (row, col) in used or (row, col) in self.grp_positions or row < 72:
                fail(f'{where}: fuse {row} {col}')
            used[(row, col)] = r['feature']
            scope, index, feature = r['scope'], r['index'], r['feature']
            fuse = Fuse(row, col, w, None)
            if scope == 'MC':
                mc.setdefault(TABLE_MC[feature], {}).setdefault(cell_number(index, where), []).append(fuse)
            elif scope == 'IO':
                cell = cell_number(index, where)
                io.setdefault(TABLE_IO[feature], {}).setdefault(cell, []).append(fuse)
                if feature == 'output_routing' and w == 1:
                    m = re.search(r'orp=([M\d,]+)', r['extra'])
                    if not m:
                        fail(f'{where} {index}: no output routing list')
                    orp[cell] = [int(x[1:]) for x in m.group(1).split(',')]
            elif scope == 'GLB':
                g, _, line = index.partition('.')
                g = glb_number(g, where)
                if feature == 'bclk_polarity':
                    k = int(re.fullmatch(r'BCLK(\d)', line).group(1))
                    name, fuse.weight = ('BCLK01', 'BCLK23')[k // 2], 1 << (k & 1)
                elif feature == 'shared_pt_oe_bus':
                    name = 'OE_BUS' + re.fullmatch(r'GOE(\d)', line).group(1)
                else:
                    name = {'shared_pt_clk_polarity': 'CLK_POL',
                            'shared_pt_init_polarity': 'INIT_POL'}[feature]
                    if line:
                        fail(f'{where}: GLB field {index}')
                glb.setdefault((g, name), []).append(fuse)
            elif scope == 'global':
                if feature in TABLE_INPUT:
                    m = re.fullmatch(r'(CLK|IN)(\d+)', index)
                    if not m:
                        fail(f'{where}: input {index}')
                    key = (m.group(1), int(m.group(2)))
                    inp.setdefault(key, {}).setdefault(TABLE_INPUT[feature], []).append(fuse)
                    continue
                if feature in ('goe_polarity', 'goe_source'):
                    name = ('GOE_POL' if feature == 'goe_polarity' else 'GOE_SRC') + \
                        re.fullmatch(r'GOE(\d)', index).group(1)
                else:
                    name = TABLE_GLOBAL[feature]
                if name == 'OSC_DIV':
                    fuse.weight = 3 - fuse.weight
                gl.setdefault(name, []).append(fuse)
            elif scope != 'none':
                fail(f'{where}: scope {scope}')
        cells = self.n_glbs * 16
        self.mc_fields = {}
        for name, _ in MC_FIELDS:
            got = mc.get(name, {})
            if set(got) != set(range(cells)):
                fail(f'{where} {name}: macrocells')
            self.mc_fields[name] = self.relative(
                name, {c: bits_value(f, f'{where} {name}') for c, f in got.items()}, where)
        want = [n for n, _ in IO_FIELDS if not (n in ('PULL', 'POWER_GUARD') and not self.ze)
                and not (n == 'ORP_MODE' and self.ze)]
        if sorted(io) != sorted(want):
            fail(f'{where}: I/O cell fields {sorted(io)}')
        io_cells = set(io['ORP'])
        self.io_fields = {}
        for name in want:
            if set(io[name]) != io_cells:
                fail(f'{where} {name}: I/O cells')
            self.io_fields[name] = self.relative(
                name, {c: bits_value(f, f'{where} {name}') for c, f in io[name].items()}, where)
        self.io_masks = [sum(1 << (c % 16) for c in io_cells if c // 16 == g)
                         for g in range(self.n_glbs)]
        # the output routing of the I/O cell of macrocell n: eight
        # macrocells from orp_base[n] on, around the GLB
        self.orp_base = list(range(16))
        bases = {}
        for cell, lst in orp.items():
            n = cell % 16
            if lst != [(lst[0] + k) % 16 for k in range(8)]:
                fail(f'{where}: output routing of {cell} is {lst}')
            if bases.setdefault(n, lst[0]) != lst[0]:
                fail(f'{where}: output routing of macrocell {n} differs between GLBs')
            self.orp_base[n] = lst[0]
        for src in (s for opts in self.gi for _, _, s in opts):
            n = src & 0xFFF
            if src & 0xF000 == SRC_IO and n not in io_cells or \
                    src & 0xF000 == SRC_MC and n >= cells:
                fail(f'{where}: GI source {src:#x}')
        self.glb_fields = []
        for g in range(self.n_glbs):
            fields = {name: bits_value(f, f'{where} GLB {g} {name}')
                      for (gg, name), f in glb.items() if gg == g}
            for name, bits in fields.items():
                # on the dies with GLB pairs: at the first or the last
                # term of the GLB
                cols = (self.pt_col[g], self.pt_col[g] + 82)
                if self.n_glbs >= 8 and any(c not in cols for _, c in bits):
                    fail(f'{where}: GLB {g} {name} not at a column of its terms')
            self.glb_fields.append(fields)
        self.global_fields = {name: bits_value(f, f'{where} {name}') for name, f in gl.items()}
        want = ['GOE_POL0', 'GOE_POL1', 'GOE_POL2', 'GOE_POL3', 'ZERO_HOLD'] + \
            (['GOE_SRC0', 'GOE_SRC1'] if self.n_glbs > 2 else []) + \
            (['OSC_ENABLE', 'OSC_RESET', 'OSC_TIMER_OUT', 'OSC_OUT', 'OSC_DIV'] if self.ze else ['PULL'])
        if sorted(self.global_fields) != sorted(want):
            fail(f'{where}: device fields {sorted(self.global_fields)}')
        self.input_fields = {k: {name: bits_value(f, f'{where} {k} {name}') for name, f in v.items()}
                             for k, v in inp.items()}
        self.pull_code = ['pullup', 'keeper', 'float', 'pulldown'] if self.ze else \
            ['pulldown', 'float', 'keeper', 'pullup']

    def relative(self, name, cells, where):
        pattern = [None, None]
        for cell, bits in sorted(cells.items()):
            rel = [(r, c - self.mc_col[cell]) for r, c in bits]
            k = cell & 1
            if pattern[k] is None:
                pattern[k] = rel
            elif rel != pattern[k]:
                fail(f'{where} {name}: cell {cell} has {rel}, others {pattern[k]}')
        return [p or [] for p in pattern]

    def finish(self):
        """after the packages: the dedicated inputs and their fields"""
        want = ['THRESHOLD'] + (['PULL', 'POWER_GUARD'] if self.ze else [])
        keys = [('CLK', n) for n in range(4)] + [('IN', n) for n in range(len(self.inputs))]
        if sorted(self.input_fields) != sorted(keys):
            fail(f'{self.label}: inputs {sorted(self.input_fields)}')
        for k in keys:
            if sorted(self.input_fields[k]) != sorted(want):
                fail(f'{self.label}: input {k} has fields {sorted(self.input_fields[k])}')


def compare_dies(a, b):
    """a die from RE4k against the same die from the tables"""
    where = f'{a.label}: RE4k and the tables differ in'
    for attr in ('n_glbs', 'mux', 'pt_col', 'mc_col', 'io_masks', 'orp_base', 'glb_fields',
                 'global_fields', 'pull_code'):
        if getattr(a, attr) != getattr(b, attr):
            fail(f'{where} {attr}')
    if [sorted(x) for x in a.gi] != [sorted(x) for x in b.gi]:
        fail(f'{where} the GLB inputs')
    for name, pattern in a.mc_fields.items():
        # RE4k has the input register of the macrocells with an I/O cell
        mine = b.mc_fields[name]
        if any(p and p != q for p, q in zip(pattern, mine)) or \
                (name != 'INPUT_REG' and pattern != mine):
            fail(f'{where} macrocell field {name}')
    for name, pattern in a.io_fields.items():
        if b.io_fields.get(name) != pattern:
            fail(f'{where} I/O field {name}')
    if set(b.io_fields) != set(a.io_fields):
        fail(f'{where} the I/O fields')
    for k, fields in a.input_fields.items():
        if b.input_fields.get(k) != fields:
            fail(f'{where} input {k}')


# ---------------------------------------------------------------------------
# packages of the dies from the tables

def read_pin_file(path):
    """the [Pin Information] lines of a pin file: (pin, [type, -, GLB, MC, bank])"""
    pins = []
    section = None
    for line in open(path, encoding='latin-1'):
        line = line.strip()
        if line.startswith('['):
            section = line
        elif section == '[Pin Information]' and '=' in line:
            name, value = line.rstrip(';').split('=', 1)
            pins.append((name.strip(), [x.strip() for x in value.split(',')]))
    return pins


def read_bsdl_ports(path):
    """pin -> port of a boundary-scan description; the pins of a vector
    port are PORT(0), PORT(1)..."""
    text = open(path, encoding='latin-1').read()
    m = re.search(r'PIN_MAP_STRING\s*:=(.*?);', text, re.S)
    if not m:
        fail(f'{path}: no pin map')
    body = ''.join(re.findall(r'"([^"]*)"', m.group(1)))
    pins = {}
    for name, value in re.findall(r'(\w+)\s*:\s*(\([^)]*\)|\w+)', body):
        vector = value.startswith('(') and name not in ('GND', 'VCC', 'NC') and \
            not re.fullmatch(r'(GNDO?|VCCO)\d*', name)
        for i, pin in enumerate(p.strip() for p in value.strip('()').split(',')):
            if pin in pins:
                fail(f'{path}: pin {pin} twice')
            pins[pin] = f'{name}({i})' if vector else name
    return pins, text


def bsdl_slots(path, text, io_mcs):
    """port -> I/O cell from the order of the boundary register: the cells
    of the I/O cells in runs of one GLB in macrocell order, a bonded one a
    BIDIR port, one not bonded two INTERNAL cells; every run is the GLB its
    named ports give (a run without one is not bonded)"""
    body = text[text.index('BOUNDARY_REGISTER'):]
    cells = re.findall(r'"\s*(\d+)\s*\(\s*(BC_\d+)\s*,\s*([^,]+?)\s*,\s*(\w+)', body)
    slots = []
    pending = 0
    for _, _, port, function in cells:
        if function == 'INTERNAL':
            pending += 1
            if pending == 2:
                slots.append(None)
                pending = 0
        elif function == 'BIDIR':
            if pending:
                fail(f'{path}: boundary register')
            slots.append(port)
    n = len(io_mcs)
    if len(slots) % n:
        fail(f'{path}: {len(slots)} I/O cells in the boundary register')
    out = {}
    for start in range(0, len(slots), n):
        run = slots[start:start + n]
        glbs = set()
        for port in run:
            m = port and re.fullmatch(r'IO([A-P]X?)(\d+)(_G?OE\d)?', port)
            if m:
                glbs.add(m.group(1))
        if len(glbs) > 1:
            fail(f'{path}: boundary register run {run}')
        if not glbs:
            continue            # a GLB the package does not bond
        glb = glb_number(glbs.pop(), path)
        for i, port in enumerate(run):
            if port:
                out[port] = glb * 16 + io_mcs[i]
    return out


def table_bsdl_files(bsdldir, size, series, list_package, io160):
    """the boundary-scan descriptions of a part in a package"""
    count = re.match(r'\d+', list_package).group(0)
    tqfp = list_package.endswith('TQFP')
    out = []
    for f in sorted(os.listdir(bsdldir)):
        if series == 'ZE':
            if re.fullmatch(f'bsdl_{size}ZE_{"TQFP" if tqfp else "CSBGA"}_{count}\\.bsm', f):
                out.append(f)
            continue
        letter = 'Z' if series == 'ZC' else series
        m = re.fullmatch(f'isc_{size}{letter}_(160_IO_)?{count}_(Pin_TQFP|Ball_(?:fpBGA|fpGBA|csBGA))'
                         r'(_ver_\d+_\d+)?\.bsm', f)
        if not m or (m.group(2) == 'Pin_TQFP') != tqfp or (m.group(1) is not None) != io160:
            continue
        if count == '256' and m.group(2) == 'Ball_csBGA':
            continue
        out.append(f)
    return [os.path.join(bsdldir, f) for f in out]


class TablePackage:
    """A package of a die from the tables: the pins from its pin file,
    checked against the boundary-scan descriptions of its parts, which
    also give the clock pins and the I/O cells of the input-only pins."""

    def __init__(self, die, pindir, devfile, list_package, suffix, bsdl_paths):
        self.die = die
        self.name, self.letters = TABLE_PACKAGES[list_package]
        self.suffix = suffix
        self.name += suffix.lower()
        where = f'{die.label} {self.name} ({devfile})'
        lines = read_pin_file(os.path.join(pindir, devfile + '.dev'))
        keys = [name for name, _ in lines]
        twin = PIN_FILE_TWINS.get(devfile)
        if twin:
            other = read_pin_file(os.path.join(pindir, twin + '.dev'))
            if len(other) != len(lines):
                fail(f'{where}: not the signals of {twin}')
            for (_, mine), (key, theirs) in zip(lines, other):
                if mine[0] in ('I/O', 'OE/IO'):
                    glb = glb_number(mine[2], where)
                    mcs = [m for m in range(16) if die.io_masks[glb] >> m & 1]
                    mine = mine[:3] + [str(mcs[int(mine[3])])] + mine[4:]
                if mine != theirs and not (mine[0] == theirs[0] == 'I' and mine[2:] == theirs[2:]):
                    fail(f'{where}: pin {mine} is {theirs} in {twin}')
            keys = [key for key, _ in other]
            lines = [(name, f) for (name, _), (_, f) in zip(lines, other)]
        self.balls = not lines[0][0].isdigit()
        bsdls = []
        for path in bsdl_paths:
            ports, text = read_bsdl_ports(path)
            ports = {k: BSDL_ERRATA.get((die.cname, v), v) for k, v in ports.items()}
            if set(ports) != set(keys):
                fail(f'{where}: pins differ from {os.path.basename(path)}: '
                     f'{sorted(set(ports) ^ set(keys))[:8]}')
            masks = set(die.io_masks)
            slots = None
            if len(masks) == 1:
                mask = next(iter(masks))
                slots = bsdl_slots(path, text, [m for m in range(16) if mask >> m & 1])
                slots = {BSDL_ERRATA.get((die.cname, k), k): v for k, v in slots.items()}
            # ports that name macrocells without an I/O cell: the file
            # numbers the I/O cells of a GLB from 0
            names = [re.fullmatch(r'IO([A-P]X?)(\d+)(_G?OE\d)?', p) for p in ports.values()]
            by_index = any(m and not die.io_masks[glb_number(m.group(1), path)] >> int(m.group(2)) & 1
                           for m in names)
            bsdls.append((os.path.basename(path), ports, slots, by_index))
        if not bsdls:
            fail(f'{where}: no boundary-scan description')
        pins = []
        for (name, f), key in zip(lines, keys):
            t = f[0]
            bank = int(f[4]) if len(f) > 4 and f[4].isdigit() else 0
            only = 0
            if t in ('I/O', 'OE/IO'):
                kind, index = 'IO', glb_number(f[2], where) * 16 + int(f[3])
                if not die.io_masks[index // 16] >> (index % 16) & 1:
                    fail(f'{where}: pin {name} is no I/O cell')
            elif t in ('C/I', 'I'):
                kind, index = ('CLK' if t == 'C/I' else 'IO'), None
                only = int(t == 'I')
            else:
                kind = {'GND': 'GND', 'VCC': 'VCC', 'NC': 'NC', 'TCK': 'TCK', 'TDI': 'TDI', 'TDO': 'TDO',
                        'TMS': 'TMS', 'GNDIO0': 'GNDIO', 'GNDIO1': 'GNDIO', 'VCCIO0': 'VCCIO',
                        'VCCIO1': 'VCCIO'}.get(t)
                if kind is None:
                    fail(f'{where}: pin {name} type {t}')
                index = 0
                if t[-1].isdigit():
                    bank = int(t[-1])
            got = set()
            for file, ports, slots, by_index in bsdls:
                port = ports[key]
                w = f'{where} pin {name} ({file} {ports[key]})'
                m = re.fullmatch(r'IO([A-P]X?)(\d+)(?:_G?OE(\d))?', port)
                if kind == 'IO' and not only:
                    cell = m and glb_number(m.group(1), w) * 16 + int(m.group(2))
                    if m and by_index:
                        mcs = [k for k in range(16) if die.io_masks[cell // 16] >> k & 1]
                        cell = cell // 16 * 16 + (mcs[cell % 16] if cell % 16 < len(mcs) else 16)
                    if not m or cell != index:
                        fail(f'{w}: not I/O cell {index}')
                    if slots and slots[ports[key]] != index:
                        fail(f'{w}: boundary register place')
                    if m.group(3) is not None:
                        got.add(int(m.group(3)))
                elif kind == 'IO':
                    # an I/O cell bonded as an input: its place in the
                    # boundary register, or the I/O cell the port names
                    if m and not by_index and (not slots or slots[port] == glb_number(m.group(1), w) * 16 +
                                                int(m.group(2))):
                        got.add(glb_number(m.group(1), w) * 16 + int(m.group(2)))
                    elif re.fullmatch(r'I(\(\d+\)|\d*)', port) and slots and port in slots:
                        got.add(slots[port])
                    else:
                        fail(w)
                elif kind == 'CLK':
                    m = re.fullmatch(r'CLK(\d)(_I)?', port)
                    if not m:
                        fail(w)
                    got.add(int(m.group(1)))
                elif kind in ('TCK', 'TDI', 'TDO', 'TMS'):
                    if port != kind:
                        fail(w)
                elif not re.fullmatch(r'(GND|GNDO?\d|VCC|VCCO\d|NC)', port):
                    fail(w)
            if kind == 'CLK' or only:
                if len(got) != 1:
                    fail(f'{where} pin {name}: {got}')
                index = got.pop()
            if t == 'OE/IO':
                if got - {bank} or bank not in (0, 1):
                    fail(f'{where} pin {name}: GOE{bank}')
                if die.goe_cell[bank] not in (None, index):
                    fail(f'{where}: GOE{bank} pins differ')
                die.goe_cell[bank] = index
            elif got:
                fail(f'{where} pin {name}: not a GOE pin')
            pins.append((name, kind, bank, index, only))
        if self.balls:
            pins.sort(key=lambda p: ball_key(p[0]))
        else:
            pins.sort(key=lambda p: int(p[0]))
            if [int(p[0]) for p in pins] != list(range(1, len(pins) + 1)):
                fail(f'{where}: pin numbers')
        self.pins = pins


# ---------------------------------------------------------------------------
# C output

def field_c(bits, relative=False):
    if not bits:
        return '{0}'
    rows = ', '.join(str(r) for r, _ in bits)
    cols = ', '.join(str(c) for _, c in bits)
    return f'{{{len(bits)}, {{{rows}}}, {{{cols}}}}}'


def src_c(s):
    kind = s & 0xF000
    if kind == SRC_NONE:
        return 'NONE'
    n = s & 0xFFF
    return {SRC_MC: 'MC', SRC_IO: 'IO', SRC_CLK: 'CLK', SRC_IN: 'IN'}[kind] + f'({n})'


def write_c(out, dies, packages, parts):
    w = out.write
    w('/* SPDX-License-Identifier: BSD-2-Clause AND MIT\n'
      ' * Generated by tools/lc4k_tables.py; do not edit.\n'
      ' *\n'
      ' * The fuse layout of the LC4032, LC4064 and LC4128 dies follows RE4k,\n'
      f' * https://github.com/bcrist/re4k, commit {RE4K_COMMIT}:\n'
      ' * Copyright 2022 - 2026 Benjamin M. Crist, MIT license (see\n'
      ' * third_party/re4k/LICENSE-MIT.txt).\n'
      ' */\n'
      '#include "lc4k_dev.h"\n\n'
      '#define MC(n) (LC4K_SRC_MC | (n))\n'
      '#define IO(n) (LC4K_SRC_IO | (n))\n'
      '#define CLK(n) (LC4K_SRC_CLK | (n))\n'
      '#define IN(n) (LC4K_SRC_IN | (n))\n'
      '#define NONE LC4K_SRC_NONE\n\n')
    emitted = {}

    def table(kind, name, items, per_line, fmt):
        key = (kind, tuple(items))
        if key in emitted:
            return emitted[key]
        w(f'static const {kind} {name}[] = {{\n')
        for i in range(0, len(items), per_line):
            w('    ' + ' '.join(fmt(x) + ',' for x in items[i:i + per_line]) + '\n')
        w('};\n\n')
        emitted[key] = name
        return name

    die_names = {}
    for die in dies:
        c = die.cname
        gi = [x for opts in die.gi for x in opts]
        gi_name = table('Lc4kGiFuse', f'gi_{c}', gi, 4, lambda x: f'{{{x[0]}, {x[1]}, {src_c(x[2])}}}')
        pt_name = table('uint16_t', f'pt_col_{c}', die.pt_col, 16, str)
        mc_name = table('uint16_t', f'mc_col_{c}', die.mc_col, 16, str)
        glb_items = []
        w(f'static const Lc4kGlbFields glb_{c}[] = {{\n')
        for g in range(die.n_glbs):
            fields = ', '.join(f'[LC4K_GF_{n}] = {field_c(b)}' for n, b in sorted(die.glb_fields[g].items(),
                                                                               key=lambda x: GLB_FIELDS.index(x[0])))
            w(f'    {{{{{fields}}}}},\n')
        w('};\n\n')
        w(f'static const Lc4kInput inputs_{c}[] = {{\n')
        keys = [('CLK', n) for n in range(4)] + [('IN', n) for n in range(len(die.inputs))]
        for k in keys:
            glb = die.clock_glb[k[1]] if k[0] == 'CLK' else die.inputs[k[1]]
            fields = ', '.join(f'[LC4K_INF_{n}] = {field_c(b)}' for n, b in
                               sorted(die.input_fields[k].items(), key=lambda x: INPUT_FIELDS.index(x[0])))
            w(f'    {{LC4K_PAD_{k[0]}, {k[1]}, {glb}, {{{fields}}}}},\n')
        w('};\n\n')
        die_names[c] = (gi_name, pt_name, mc_name)
    for die in dies:
        c = die.cname
        gi_name, pt_name, mc_name = die_names[c]
        w(f'const Lc4kDie lc4k_die_{c} = {{\n')
        w(f'    "{die.label}", {die.n_glbs}, {die.rows}, {die.cols}, {die.mux}, {int(die.ze)}, '
          f'{die.n_bus},\n')
        masks = ', '.join(f'0x{m:04X}' for m in die.io_masks)
        w(f'    {{{masks}}},\n')
        w(f'    {{{", ".join(str(b) for b in die.orp_base)}}},\n')
        w(f'    {pt_name}, {mc_name}, {gi_name},\n')
        w('    {\n')
        for n, _ in MC_FIELDS:
            p = die.mc_fields[n]
            w(f'        [LC4K_MF_{n}] = {{{field_c(p[0])}, {field_c(p[1])}}},\n')
        w('    },\n    {\n')
        for n, _ in IO_FIELDS:
            if n in die.io_fields:
                p = die.io_fields[n]
                w(f'        [LC4K_IF_{n}] = {{{field_c(p[0])}, {field_c(p[1])}}},\n')
        w('    },\n')
        w(f'    glb_{c},\n    {{\n')
        for n in GLOBAL_FIELDS:
            if n in die.global_fields:
                w(f'        [LC4K_XF_{n}] = {field_c(die.global_fields[n])},\n')
        w('    },\n')
        w(f'    inputs_{c}, {4 + len(die.inputs)}, {{{die.goe_cell[0]}, {die.goe_cell[1]}}},\n')
        codes = ', '.join('LC4K_PULL_' + PULLS[PULLS.index(x)].upper() for x in die.pull_code)
        w(f'    {{{codes}}},\n')
        osc = OSCTIMER.get(c)
        if die.ze != (osc is not None):
            fail(f'{die.label}: oscillator')
        if osc:
            w(f'    {osc[0][0] * 16 + osc[0][1]}, {osc[1][0] * 16 + osc[1][1]}\n')
        else:
            w('    -1, -1\n')
        w('};\n\n')
    # packages
    pkg_names = {}
    for key, pkg in sorted(packages.items(), key=lambda x: (x[0][0], x[1].name)):
        items = list(pkg.pins)
        name = f'pins_{key[0]}_{pkg.name}'
        pins_name = table('Lc4kPin', name, items, 4,
                          lambda x: f'{{"{x[0]}", LC4K_PAD_{x[1]}, {x[2]}, {x[4]}, {x[3]}}}')
        pkg_names[key] = (pkg, pins_name)
    # parts
    order = sorted(parts.values(), key=lambda p: (p['name'][2:6], p['name'][:2] == 'LA',
                                                  SERIES.index(p['series']), p['die'].cname))
    for i, part in enumerate(order):
        w(f'static const Lc4kPackage packages_{i}[] = {{\n')
        for key in sorted(part['packages'], key=lambda k: (packages[k].balls, len(packages[k].pins))):
            pkg, pins_name = pkg_names[key]
            w(f'    {{"{pkg.name}", "{pkg.letters}", "{pkg.suffix}", {len(pkg.pins)}, {int(pkg.balls)}, '
              f'{pins_name}}},\n')
        w('};\n\n')
    w('const Lc4kDevice lc4k_devices[] = {\n')
    for i, part in enumerate(order):
        w(f'    {{"{part["name"]}", &lc4k_die_{part["die"].cname}, LC4K_SERIES_{part["series"]}, '
          f'0x{part["idcode"]:08X}, 0x{part["idmask"]:08X},\n'
          f'     packages_{i}, {len(part["packages"])}}},\n')
    w('};\n\n')
    w(f'const int lc4k_n_devices = {len(order)};\n')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('re4k')
    ap.add_argument('parts')
    ap.add_argument('arrays')
    ap.add_argument('bsdldir')
    ap.add_argument('grpdir')
    ap.add_argument('cfgdir')
    ap.add_argument('pindir')
    ap.add_argument('-o', '--output', required=True)
    a = ap.parse_args()
    try:
        dies, packages, parts = build(a.re4k, a.parts, a.arrays, a.bsdldir, a.grpdir, a.cfgdir,
                                      a.pindir)
    except (DataError, OSError, KeyError, ValueError) as e:
        print(f'lc4k_tables.py: {e}', file=sys.stderr)
        return 1
    with open(a.output, 'w', encoding='utf-8', newline='\n') as out:
        write_c(out, dies, packages, parts)
    return 0


if __name__ == '__main__':
    sys.exit(main())
