#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Write the ispMACH 4000 device tables (src/lc4k/lc4k_tables.c).

    python3 tools/lc4k_tables.py RE4K PARTS ARRAYS BSDLDIR -o src/lc4k/lc4k_tables.c

RE4K is a checkout of RE4k (see third_party/re4k/README.lincupl.md); the
fuse layout, the GLB input multiplexers and the pins of the packages come
from its directories LC4032, LC4064 and LC4128. PARTS is the part list
(an INI file whose section [Generic Devices] has lines
key=pinfile,part,speed,package,temperature), ARRAYS a tab-separated table
of the parts' array sizes and JTAG IDs (columns device, RowWidth,
ColWidth, TotalFuses, JtagID, IDMask) and BSDLDIR a directory of the
parts' boundary-scan description files (*.bsm), against which the pins of
every package are checked.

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
            '4128ze': ((0, 15), (6, 15))}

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
PACKAGES = {  # RE4k package -> (lincupl name, part list name, part number letters)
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


def build(re4k, parts_file, arrays_file, bsdldir):
    arrays = read_arrays(arrays_file)
    part_list = read_parts(parts_file)
    dies = [Die(re4k, spec, arrays) for spec in DIES]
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
    # JTAG IDs and array sizes
    for (name, cname), part in parts.items():
        die = part['die']
        xname = name + (' (32 I/O)' if cname == '4064s' else '')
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
        for glb in range(die.n_glbs):
            if die.pt_col[glb] + 83 > die.cols:
                fail(f'{die.label}: PT columns')
    return dies, packages, parts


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
      ' * The fuse layout follows RE4k, https://github.com/bcrist/re4k, commit\n'
      f' * {RE4K_COMMIT}:\n'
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
          f'{die.n_bus}, 0x{die.io_mask:04X},\n')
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
            w(f'    {{"{pkg.name}", "{pkg.letters}", {len(pkg.pins)}, {int(pkg.balls)}, {pins_name}}},\n')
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
    ap.add_argument('-o', '--output', required=True)
    a = ap.parse_args()
    try:
        dies, packages, parts = build(a.re4k, a.parts, a.arrays, a.bsdldir)
    except (DataError, OSError, KeyError, ValueError) as e:
        print(f'lc4k_tables.py: {e}', file=sys.stderr)
        return 1
    with open(a.output, 'w', encoding='utf-8', newline='\n') as out:
        write_c(out, dies, packages, parts)
    return 0


if __name__ == '__main__':
    sys.exit(main())
