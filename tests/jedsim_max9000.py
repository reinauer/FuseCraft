# SPDX-License-Identifier: BSD-2-Clause
"""Generate MAX 9000 images: direct paths through the four rows, and
routed logic through pads, row and column channels, expanders, XOR,
T flip-flops, product clocks, the global clear and the dedicated output
enable."""
import json
import os
from pathlib import Path
import random
import re
import struct
import subprocess
import sys
import tempfile

from jedsim_classic import packet, crc

PARTS = ('epm9320lc84', 'epm9320rc208', 'epm9320gc280', 'epm9320bc356',
         'epm9320alc84', 'epm9320arc208', 'epm9320abc356')
BALLS = {'gc280': 'V10 V17 U10 W2 D18 G16 J16 L17',
         'bc356': 'AD13 AD1 AF14 AC24 G5 J2 M3 P3'}
CONTROL, LOCAL, PAD, COLPAD, GLOBAL = 182400, 190080, 194040, 196664, 201464
IDLE = '11010100000110'

# Leads or balls of the side pads, the column pads and the dedicated
# inputs, as in the decoder; '-' marks a pad without a lead.
PADS = {
    'lc84': """- - - - - - - - 27 58 - - 26 59 - - - - - - - - - - 23 62 - - 22 63 - - - - - - - -
        - - 20 65 - - 19 66 - - - - - - - - - - 17 68 - - 16 69 - - - - 31 12 - - 32 11 - -
        - - - - 33 10 - - 34 9 - - 35 8 - - 36 7 - - - - - - 38 5 - - 39 4 - - 40 3 - - 41
        2 - - - - - - 44 83 - - 45 82 - - 46 81 - - 47 80 - - - - - - 49 78 - - 50 77 - -
        51 76 - - 52 75 - - - - - - 53 74 - - 54 73 13 1 84 72""",
    'rc208': """- - - - - - - - 117 40 - 39 119 38 120 37 - - - - - - 123 - 124 34 125 33 126 32 -
        - - - - - - - - 29 129 28 130 27 131 26 - - - - - - - - 134 - 135 23 136 22 137 21
        - - 107 154 106 155 105 156 104 157 103 158 101 160 100 161 99 162 98 163 97 164 96
        165 95 166 94 167 93 168 92 169 90 171 89 172 88 173 87 174 86 175 84 177 83 178 82
        179 81 180 80 181 77 184 76 185 75 186 74 187 73 188 71 190 70 191 69 192 68 193 67
        194 65 196 64 197 63 198 62 199 61 200 60 201 59 202 58 203 57 204 56 205 54 207 53
        208 52 1 51 2 50 3 153 182 183 4""",
    'gc280': """C18 C2 A19 C3 D17 D3 B18 B1 D18 D2 B19 C1 E17 E3 C19 D1 F16 E2 D19 E1 F17 F4 E18 F2
        G16 F3 E19 F1 G17 G4 F18 G2 H16 G3 F19 G1 H17 H4 G18 H2 J16 H3 G19 H1 J17 J4 H18 J2
        K16 J3 H19 J1 K17 K3 J18 K1 L17 K4 J19 K2 L16 L3 K18 L1 C17 W19 A17 U16 B17 V18 A16
        V16 C16 W18 B16 W17 A15 U15 C15 W16 B14 V15 B15 W15 A14 U14 C14 W14 B13 V14 D13 W13
        A13 T12 B12 U13 D12 V12 A12 V13 C13 W12 B11 T11 A11 U12 C12 V11 A10 T10 D11 W11 B10
        U11 C10 W10 A8 U9 D10 W9 A7 T9 B9 V9 B8 W8 A6 V8 C9 W7 A5 U8 D9 W6 C8 V6 A4 V7 B7
        W5 B5 T8 C7 V5 A3 U7 D8 W4 B4 T7 D7 V4 A2 U6 B3 U5 C6 W3 A1 T6 C5 V3 B2 U4 V17 V10
        U10 W2""",
    'bc356': """E3 F26 F5 F22 E2 F24 F3 F25 G5 G24 G3 G22 G2 G23 H5 H25 H3 H22 J5 H24 J4 J24 J3 J22
        J2 K25 K5 K24 K3 K23 L5 K22 L3 L25 L2 L24 M5 L22 M4 M24 M3 M23 L1 M22 N5 N24 M2 N23
        N3 N22 M1 P25 P5 P24 N2 P22 P3 R25 P2 R24 R5 R23 R4 R22 E5 AC4 C1 AC5 D5 AC3 C2 AD2
        C3 AD3 B2 AD5 C5 AE2 B3 AE3 A3 AD6 C6 AF3 C7 AD7 C8 AD8 A4 AF6 C9 AD9 A5 AE8 A6 AF9
        A7 AD10 C10 AE10 A8 AF10 A10 AD11 C11 AF11 A11 AD12 C12 AF12 A12 AF13 C13 AE13 C14
        AD14 A14 AF15 A15 AD15 C15 AF16 A16 AD16 C16 AF17 A17 AE17 B17 AD17 C17 AF18 A19
        AF21 A20 AD18 C18 AF22 A23 AF23 A24 AD19 C19 AD20 C20 AD21 C21 AF24 C24 AE24 C22
        AD22 C25 AE25 C26 AD24 D24 AD25 D22 AC22 D25 AD26 E24 AB22 AD1 AD13 AF14 AC24"""}
ROWS = 'A B C D E F G H J K L M N P R T U V W Y AA AB AC AD AE AF'.split()
GRIDS = {'gc280': (19, 5), 'bc356': (26, 3)}


def balls(package):
    """Balls of a grid package in ball order."""
    size, full = GRIDS[package]
    return [f'{ROWS[r]}{c+1}' for r in range(size) for c in range(size)
            if r < full or r >= size-full or c < 5 or c >= size-5]


def leads(part):
    """Pin numbers of the 164 pads and four dedicated inputs."""
    package = part[-5:] if part[-5:] in PADS else part[-4:]
    names = PADS[package].split()
    if package in GRIDS:
        order = balls(package)
        return [order.index(n)+1 if n != '-' else 0 for n in names]
    return [int(n) if n != '-' else 0 for n in names]


def pins(part):
    direct = leads(part)
    return dict(zip('cabdyzuv', [direct[164+j] for j in (1, 0, 2, 3)] +
                    [direct[16*row+8] for row in range(4)]))


def ball_names(part, numbers):
    """Ball labels of pin numbers in a grid package, else None."""
    if part[-5:] not in GRIDS:
        return None
    order = balls(part[-5:])
    return [order[n-1] for n in numbers]


def blank(part):
    enhanced = part.startswith('epm9320a')
    b = bytearray([1]) * (201567 if enhanced else 201551)
    for i in range(320):
        base = CONTROL + 24*i
        b[base:base+14] = bytes(map(int, IDLE))
    for k, lead in enumerate(leads(part)[:164]):
        base = PAD + 41*k if k < 64 else COLPAD + 48*(k-64)
        b[base] = b[base+1] = 0
        if lead:
            b[base+27] = b[base+28] = 0
    return b


def design(part, controls=False):
    b = blank(part)
    b[201541] = 0  # clock
    for row, (lab, tap) in enumerate([(0, 32), (5, 32), (11, 34), (17, 33)]):
        cell = lab*16+8
        pad = PAD + 41*(16*row+8)
        b[pad+27] = 1
        b[pad+tap] = 0
        cfg = CONTROL+24*cell
        b[cfg:cfg+15] = bytes(map(int, '110100010000000'))
        # Each tuple names a product and its direct source.
        products = [(1, (row+1) % 3)]
        if controls:
            if row == 0:
                # XOR of the second product with the sum, here the third
                # product; the fifth goes to the preset, tied low.
                b[cfg+4] = b[cfg+9] = 1
                b[cfg+7] = 0
                b[cell*570 + 4*114:cell*570 + 5*114] = bytes(114)
                products.append((2, 0))
            if row == 1:
                b[cfg+2] = 1
                products.append((2, 1))
            if row == 2:
                b[cfg+4] = 1
                products.append((4, 2))
            if row == 3:
                products.append((3, 0))
        for term, source in products:
            local, line, bus = [(189, 62, 0), (130, 42, 2), (148, 48, 3)][source]
            b[cell*570 + term*114 + line] = 0
            b[LOCAL + lab*198 + local] = 0
            b[GLOBAL + row*4 + bus] = 0
    return b


# Routed design in the first LAB. Inputs: a on side pad 12 through row
# channel 92 to line 20, b on column pad 2 through column channel 2 and
# the switch of cell 0 into row channel 0 and line 0, c on dedicated
# input 2 through channel 70 to line 7, d on column pad 22 through
# column channel 2 of the second column into extra channel 58 and
# line 16. Pin 1 clocks, dedicated input 0 is the active-low clear and
# dedicated input 3 enables the output of cell 10.
LINES = {'a': (20, 5), 'b': (0, 0), 'c': (7, 4), 'd': (16, 3)}
# Cell, mode, products as {term: literals}, expanders by product, and
# the output: ('side', pad, select) or ('column', pad, channel, select).
CELLS = [
    (1, 0x363b, {1: 'c', 2: 'a b'}, {}, ('column', 64+3, 3, 1)),
    (2, 0x102b, {0: 'a !c'}, {}, None),
    (3, 0x3439, {1: 'b', 2: '!a c'}, {1: 2}, ('column', 64+6, 9, 3)),
    (4, 0x00cb, {1: 'b'}, {}, ('column', 64+7, 12, 4)),
    (5, 0x10ab, {1: 'a', 3: 'c'}, {}, ('column', 64+14, 16, 5)),
    (6, 0x113d, {1: None, 2: '0', 3: 'b', 4: '0'}, {}, ('column', 64+15, 19, 6)),
    (7, 0x363d, {1: 'a c'}, {}, ('column', 64+18, 22, 7)),
    (8, 0x34bf, {1: '!a !b'}, {}, ('side', 8, 1)),
    (10, 0x3622, {0: 'a', 1: 'b', 2: 'c', 3: 'a d', 4: '!a !b !c'}, {}, ('side', 13, 1)),
]
INPUTS = 'kracbde'  # clock, clear, data, output enable
OUTPUTS = 'zvutsqyw'


def routed(part):
    b = blank(part)
    pins_of = leads(part)

    def side_input(k, select):
        base = PAD + 41*k
        b[base:base+28] = b'\1'*28
        b[base+28] = 0
        b[base+select] = 0

    def column_input(k, select):
        base = COLPAD + 48*(k-64)
        b[base:base+28] = b'\1'*28
        b[base+28] = 0
        b[base+select] = 0

    side_input(12, 30)                    # a: row channel 92
    b[LOCAL + 6*20 + 5] = 0
    column_input(64+2, 29)                # b: column channel 2
    b[CONTROL + 24*0 + 17] = 0            # cell 0 passes it to row channel 0
    b[LOCAL + 6*0 + 0] = 0
    b[GLOBAL + 2] = 0                     # c: channel 70
    b[LOCAL + 6*7 + 4] = 0
    column_input(64+22, 29)               # d: column channel 2, second column
    b[CONTROL + 24*16 + 23] = 0           # extra channel 58
    b[LOCAL + 6*16 + 3] = 0
    b[201541] = 0                         # global clock
    b[GLOBAL + 73] = 0                    # global clear, active low
    for cell, mode, terms, expanders, out in CELLS:
        cfg = CONTROL + 24*cell
        b[cfg:cfg+14] = [(mode >> i) & 1 for i in range(14)]
        for t, lits in terms.items():
            row = cell*570 + 114*t
            if lits == '0':
                b[row:row+114] = bytes(114)
                continue
            for lit in (lits or '').split():
                line = LINES[lit.lstrip('!')][0]
                b[row + 2*line + lit.startswith('!')] = 0
            if t in expanders:
                b[row + 98 + expanders[t]] = 0
        if out and out[0] == 'side':
            _, k, select = out
            b[cfg+14] = 0
            base = PAD + 41*k
            b[base] = b[base+1] = 0
            b[base+27], b[base+28] = 1, 0
            b[base+31+select] = 0
            if cell == 10:
                # Dedicated input 3 enables the buffer.
                b[base], b[base+2] = 1, 0
                b[GLOBAL + 67] = b[GLOBAL + 84] = 0
        elif out:
            _, k, channel, select = out
            b[cfg+18 + channel - 3*cell] = 0
            base = COLPAD + 48*(k-64)
            b[base] = b[base+1] = 0
            b[base+27], b[base+28] = 1, 0
            b[base+31+select] = 0
    names = dict(zip(INPUTS, [pins_of[164+1], pins_of[164], pins_of[12], pins_of[164+2],
                              pins_of[64+2], pins_of[64+22], pins_of[164+3]]))
    for (cell, mode, terms, expanders, out), name in zip([c for c in CELLS if c[4]], OUTPUTS):
        names[name] = pins_of[out[1]]
    return b, names


def model(steps):
    """Expected outputs of the routed design."""
    q = {4: 0, 5: 0, 6: 0}
    prev = None
    expect = []
    for step in steps:
        v = dict(zip(INPUTS, map(int, step)))
        k, r, a, c, b, d, e = (v[x] for x in INPUTS)
        if prev:
            if not prev['k'] and k:
                q[4] = b
            if not prev['c'] and c:
                q[5] = a
            if not prev['b'] and b:
                q[6] ^= 1
        if not r:
            q[4] = 0
        x2 = not (a and not c)
        out = [c ^ (a & b), (b and x2) or (not a and c), q[4], q[5], q[6], not (a and c),
               not a and not b, (a or c or (a and d) or (not a and not b and not c)) ^ b]
        levels = ['LH'[int(bool(o))] for o in out]
        if not e:
            levels[-1] = 'Z'
        expect.append(''.join(levels))
        prev = v
    return expect


def stimulus(seed=9):
    rnd = random.Random(seed)
    state = [0]*7
    steps = [''.join(map(str, state))]
    state[1] = state[6] = 1
    steps.append(''.join(map(str, state)))
    for _ in range(80):
        i = rnd.randrange(7)
        if i == 1 and rnd.random() < 0.7:
            i = 0
        state[i] ^= 1
        steps.append(''.join(map(str, state)))
    return steps


# Peripheral design in the first LAB. Inputs: k on dedicated input 1
# clocks, r on dedicated input 0 and n on dedicated input 3 drive the
# clear lines CLR0 and CLR1 directly, b reaches line 0 as in the routed
# design, a reaches line 23 from side pad 7 where that is bonded and
# line 20 from side pad 12 otherwise, and column pad 22 holds an input
# register whose output reaches line 16. Cell 15 drives row channel 89
# into line OE4.
PERIPHERAL_INPUTS = 'krnabd'
PERIPHERAL_OUTPUTS = 'yogqpw'
# Cell, mode, products and output, as in CELLS.
PERIPHERAL_CELLS = [
    (15, 0x34bf, {1: 'a b'}, None),                     # OE4, low enables
    (8, 0x34bf, {1: '!a !b'}, ('side', 8, 1)),          # y, enabled by OE4
    (5, 0x34bf, {1: 'd'}, ('column', 64+14, 16, 5)),    # q, the input register
    (6, 0x009f, {1: 'd', 2: 'b', 4: 'a'}, ('column', 64+15, 19, 6)),  # p
    (3, 0x34bf, {1: 'a !b'}, ('column', 64+6, 9, 3)),   # w, into the output register
]


def peripheral(part, route=None):
    """The peripheral design. route takes b over another path: a side
    pad 'side' through an input switch, a column pad 'column' through
    switch 30 and a column-to-row switch, or a cell of another LAB that
    copies b onto its own row channel ('cell')."""
    b = blank(part)
    pins_of = leads(part)
    # a: row channel 7 through switch 29 of side pad 7, or row channel
    # 92 through switch 30 of side pad 12.
    pad, switch, line, option = (7, 29, 23, 0) if pins_of[7] else (12, 30, 20, 5)
    lines = {'a': line, 'b': 0, 'd': 16}
    b_pin = pins_of[64+2]
    side = PAD + 41*pad
    b[side:side+28] = b'\1'*28
    b[side+28] = b[side+switch] = 0
    b[LOCAL + 6*line + option] = 0
    col = COLPAD + 48*2                   # b: column channel 2, row channel 0
    b[col:col+28] = b'\1'*28
    b[col+28] = b[col+29] = 0
    b[CONTROL + 17] = 0
    b[LOCAL + 0] = 0
    if route and route[0] != 'cell':
        b[col:col+48] = blank(part)[col:col+48]
        b[CONTROL + 17] = b[LOCAL + 0] = 1
    if route and route[0] == 'side':
        # ('side', pad, switch, line, option)
        _, pad_b, sw, lines['b'], opt = route
        base = PAD + 41*pad_b
        b[base:base+28] = b'\1'*28
        b[base+28] = b[base+sw] = 0
        b[LOCAL + 6*lines['b'] + opt] = 0
        b_pin = pins_of[pad_b]
    elif route and route[0] == 'column':
        # ('column', column pad p of column 0, column channel n, line, option):
        # cell n // 3 of LAB A1 passes it to its own row channel.
        _, pad_b, n, lines['b'], opt = route
        base = COLPAD + 48*pad_b
        b[base:base+28] = b'\1'*28
        b[base+28] = b[base+30] = 0
        b[CONTROL + 24*(n // 3) + 15 + n % 3] = 0
        b[LOCAL + 6*lines['b'] + opt] = 0
        b_pin = pins_of[64+pad_b]
    elif route:
        # ('cell', cell m of LAB A(c+1), line, option): the cell reads b on
        # line 0 of its own LAB and drives its own row channel.
        _, m, c, lines['b'], opt = route
        cell = c*16 + m
        cfg = CONTROL + 24*cell
        b[cfg:cfg+14] = [(0x34bf >> i) & 1 for i in range(14)]
        b[cfg+14] = 0
        b[cell*570 + 114] = 0
        b[LOCAL + 198*c] = 0
        b[LOCAL] = 1
        b[LOCAL + 6*lines['b'] + opt] = 0
    # d: column pad 22 through column channel 2 and extra channel 58,
    # registered in its I/O cell: clock k, clear from CLR0 while r is
    # low, clock enable from OE4 (high while a and b are).
    col = COLPAD + 48*22
    b[col:col+28] = b'\1'*28
    b[col+28] = b[col+29] = 0
    for bit in (11, 23, 19, 26, 25, 18, 16):
        b[col+bit] = 0
    b[CONTROL + 24*16 + 23] = 0
    b[LOCAL + 6*16 + 3] = 0
    b[GLOBAL + 77] = 0                    # dedicated input 1, the clock
    b[GLOBAL + 61] = b[GLOBAL + 73] = 0   # dedicated input 0 onto CLR0
    b[GLOBAL + 67] = b[GLOBAL + 83] = 0   # dedicated input 3 onto CLR1
    b[GLOBAL + 46] = 0                    # row channel 89 onto OE4
    for cell, mode, terms, out in PERIPHERAL_CELLS:
        cfg = CONTROL + 24*cell
        b[cfg:cfg+14] = [(mode >> i) & 1 for i in range(14)]
        for t, lits in terms.items():
            row = cell*570 + 114*t
            for lit in lits.split():
                b[row + 2*lines[lit.lstrip('!')] + lit.startswith('!')] = 0
        if cell == 15:
            b[cfg+14] = 0
        elif out[0] == 'side':
            _, k, select = out
            b[cfg+14] = 0
            base = PAD + 41*k
            b[base], b[base+1], b[base+27], b[base+28] = 1, 0, 1, 0
            b[base+31+select] = 0
            b[base+2+5] = 0               # output enable from OE4
        else:
            _, k, channel, select = out
            b[cfg+18 + channel - 3*cell] = 0
            base = COLPAD + 48*(k-64)
            b[base] = b[base+1] = 0
            b[base+27], b[base+28] = 1, 0
            b[base+31+select] = 0
    # Side pad 13 is open drain: no output select, enabled by OE4.
    base = PAD + 41*13
    b[base], b[base+1], b[base+27], b[base+28] = 1, 0, 1, 0
    b[base+2+5] = 0
    # Column pad 3 drives low: no output select.
    base = COLPAD + 48*3
    b[base+27], b[base+28] = 1, 0
    # Column pad 6 drives its register: clock k, clear from CLR1.
    base = COLPAD + 48*6
    b[base+27] = 0
    for bit in (10, 11, 23, 19, 26, 24):
        b[base+bit] = 0
    names = dict(zip(PERIPHERAL_INPUTS, [pins_of[164+1], pins_of[164], pins_of[164+3],
                                         pins_of[pad], b_pin, pins_of[64+22]]))
    names.update(zip(PERIPHERAL_OUTPUTS, [pins_of[8], pins_of[13], pins_of[64+3],
                                          pins_of[64+14], pins_of[64+15], pins_of[64+6]]))
    return b, names


def peripheral_model(steps):
    """Expected outputs; X where the clear and preset of cell 6 meet."""
    q = cell = reg = 0
    prev = None
    expect = []
    for step in steps:
        v = dict(zip(PERIPHERAL_INPUTS, map(int, step)))
        k, r, n, a, b, d = (v[x] for x in PERIPHERAL_INPUTS)
        if prev and not prev['k'] and k:
            # Each register samples its data from before the edge.
            q, cell, reg = d if a and b else q, q, int(a and not b)
        if not r:
            q = 0
        if not n:
            reg = 0
        if a and b:
            cell = None
        elif b or a:
            cell = int(a)
        enabled = not (a and b)
        out = ['LH'[(not a) and (not b)] if enabled else 'Z', 'L' if enabled else 'Z', 'L',
               'LH'[q], 'X' if cell is None else 'LH'[cell], 'LH'[reg]]
        expect.append(''.join(out))
        prev = v
    return expect


def peripheral_stimulus(seed=5):
    rnd = random.Random(seed)
    state = [0]*6
    steps = [''.join(map(str, state))]
    state[1] = state[2] = 1
    steps.append(''.join(map(str, state)))
    for _ in range(120):
        i = rnd.randrange(6)
        if i in (1, 2) and rnd.random() < 0.7:
            i = 0
        state[i] ^= 1
        steps.append(''.join(map(str, state)))
    return steps


def peripheral_vectors(part):
    steps = peripheral_stimulus()
    names = peripheral(part)[1]
    return dict(pins=names, inputs=list(PERIPHERAL_INPUTS), outputs=list(PERIPHERAL_OUTPUTS),
                bidir=[], steps=steps, expect=peripheral_model(steps), registered=True,
                balls=ball_names(part, names.values()),
                refusal='simultaneous asynchronous controls')


def pof(part, b, security=0):
    name = part.upper() + '-15'
    data = b'POF\0' + struct.pack('<II', 65536, 6)
    data += packet(1, b'fixture\0') + packet(2, name.encode()+b'\0') + packet(3, b'\0')
    data += packet(5, struct.pack('<H', security))
    raw = int(b.translate(bytes.maketrans(b'\0\1', b'01'))[::-1], 2).to_bytes((len(b)+7)//8, 'little')
    data += packet(17, struct.pack('<IHIH', 0, 3, len(b), 1)+raw)
    data += struct.pack('<HI', 8, 2)
    return data + struct.pack('<H', crc(data))


def vectors(part, controls):
    q = [0]*4
    steps, expect = [], []
    for n in range(8):
        a, b, d = map(int, f'{n:03b}')
        for clk in (0, 1):
            if clk:
                q[0] = b ^ (a if controls else 0)
                q[1] = d
                q[2] = a
                if not controls or a:
                    q[3] = b
            if controls and b:
                q[1] = 0
            if controls and d:
                q[2] = 1
            steps.append(f'{clk}{a}{b}{d}')
            expect.append(''.join('LH'[v] for v in q))
    return dict(pins=pins(part), inputs=list('cabd'), outputs=list('yzuv'), bidir=[],
                steps=steps, expect=expect, balls=ball_names(part, pins(part).values()))


def routed_vectors(part):
    steps = stimulus()
    names = routed(part)[1]
    return dict(pins=names, inputs=list(INPUTS), outputs=list(OUTPUTS), bidir=[],
                steps=steps, expect=model(steps), registered=True,
                balls=ball_names(part, names.values()))


def images():
    for part in PARTS:
        for controls in (False, True):
            Path('m9.pof').write_bytes(pof(part, design(part, controls)))
            yield part, vectors(part, controls)
        Path('m9.pof').write_bytes(pof(part, routed(part)[0]))
        yield part, routed_vectors(part)
        Path('m9.pof').write_bytes(pof(part, peripheral(part)[0]))
        yield part, peripheral_vectors(part)


def check(tool):
    def run(data, *args, error=None):
        Path('m9.pof').write_bytes(data)
        p = subprocess.run([tool, '--equations', '--format=graph-json', *args, 'm9.pof'],
                           text=True, capture_output=True, timeout=10)
        if error:
            assert p.returncode == 2 and error in p.stderr and not p.stdout, (part, error, p.stderr)
            return
        assert not p.returncode, (part, p.stderr)
        return json.loads(p.stdout)

    for part in PARTS:
        b = design(part)
        image = pof(part, b)
        g = run(image, '--strict')
        assert g == run(image, '-d', part) and g['device'] == part
        assert len(g['storage']) == 4
        assert {p['pin'] for p in g['ports']} == set(pins(part).values())
        if part[-5:] in BALLS:
            labels = {p['pin']: p['ball'] for p in g['ports']}
            assert [labels[i] for i in pins(part).values()] == BALLS[part[-5:]].split()
        run(image[:-1], error='POF')
        run(pof(part, b, 1), error='security')
        run(image, '-d', 'epm9320rc208' if part.endswith('84') else 'epm9320lc84', error='mismatch')
        for pos, msg in [(201541, 'clock switch'), (LOCAL+130, 'unconnected'), (CONTROL, 'mode'),
                         (LOCAL+1, 'interconnect'), (PAD+40, 'pad')]:
            b[pos] ^= 1
            run(pof(part, b), error=msg)
            b[pos] ^= 1
        if part.startswith('epm9320a'):
            b[-1] = 0
            run(pof(part, b), error='user code')

        b, names = routed(part)
        g = run(pof(part, b), '--strict')
        assert len(g['storage']) == 3
        ports = {p['pin']: p for p in g['ports']}
        assert set(ports) == set(names.values()), (part, sorted(ports))
        for n, pin in names.items():
            assert ports[pin]['output'] == (n in OUTPUTS), (part, n)
        side, column = PAD + 41*8, COLPAD + 48*3
        for pos, msg in [
                (side+2, 'output enable'), (side+29, 'bidirectional'),
                (column+31, 'output selects'),
                (8*570 + 114 + 2*42, 'unused cell'), (CONTROL+24*0+14, 'conflicting'),
                (LOCAL+6*20+4, 'line options'), (LOCAL+6*20+5, 'unconnected'),
                (LOCAL+6*1+3, 'interconnect'), (CONTROL+24*1+11, 'mode'),
                (GLOBAL+74, 'clear switch'), (GLOBAL+84, 'polarity switch'),
                (PAD+41*13+2, 'output enable line'),
                (3*570 + 114 + 98 + 2, 'unused MAX 9000 expander'),
                (CONTROL+24*21+21, 'interconnect')]:
            b[pos] ^= 1
            run(pof(part, b), error=msg)
            b[pos] ^= 1
        row = 6*570 + 2*114
        b[row:row+114] = b'\1'*114
        run(pof(part, b), error='clear or preset')
        b[row:row+114] = bytes(114)
        # A LAB line option no fit has used.
        b[LOCAL + 6*20 + 5] = 1
        b[LOCAL + 6*31 + 0] = 0
        for cell in range(16):
            for t in range(5):
                row = cell*570 + 114*t + 2*20
                for phase in (0, 1):
                    if not b[row+phase] and b[row+phase+1-2*phase]:
                        b[row+phase], b[row+phase+22] = 1, 0
        run(pof(part, b), error='LAB line option')
        check_peripheral(tool, part, run)


def equations(data, tool):
    Path('m9.pof').write_bytes(data)
    p = subprocess.run([tool, '--equations', 'm9.pof'], text=True, capture_output=True, timeout=10)
    assert not p.returncode, p.stderr
    text = p.stdout.split('Expanded Product Terms', 1)[1]
    return {m[1]: ' '.join(m[2].split())
            for m in re.finditer(r'^(\S+)\s+=>\n(.*?)\n\n', text, re.M | re.S)}


def check_peripheral(tool, part, run):
    b, names = peripheral(part)
    g = run(pof(part, b), '--strict')
    assert len(g['storage']) == 3
    ports = {p['pin']: p for p in g['ports']}
    assert set(ports) == set(names.values()), (part, sorted(ports))
    P = {n: f'P{pin}' for n, pin in names.items()}
    eqs = eqs_base = equations(pof(part, b), tool)
    ioc_q, ioc_w = f'IOC{names["d"]}', f'IOC{names["w"]}'
    want = {
        P['y'] + '.oe': '!LC16', P['o']: '0', P['o'] + '.oe': '!LC16', P['g']: '0',
        P['q']: ioc_q, ioc_q + '.d': P['d'], ioc_q + '.ck': P['k'], ioc_q + '.ar': '!' + P['r'],
        ioc_q + '.ce': 'LC16', P['w']: ioc_w, ioc_w + '.d': 'LC4', ioc_w + '.ck': P['k'],
        ioc_w + '.ar': '!' + P['n'], 'LC7.d': ioc_q, 'LC7.ar': P['b'], 'LC7.ap': P['a']}
    for k, v in want.items():
        assert eqs.get(k) == v, (part, k, eqs.get(k), v)
    assert P['g'] + '.oe' not in eqs and P['w'] + '.oe' not in eqs
    # Other routes for b: the LAB line options and pad input switches
    # found last, each against the equations of the base design.
    routes = [('cell', 8, 2, 1, 3), ('cell', 13, 4, 1, 5), ('cell', 10, 4, 11, 3),
              ('cell', 14, 4, 14, 5), ('cell', 13, 1, 30, 4)]
    leads_of = leads(part)
    routes += [r for r in [('side', 2, 29, 1, 0), ('side', 4, 29, 13, 0), ('side', 5, 29, 3, 0)]
               if leads_of[r[1]]]
    if leads_of[64+9]:
        routes.append(('column', 9, 36, 9, 4))
    for route in routes:
        c, moved = peripheral(part, route)
        got = equations(pof(part, c), tool)
        copy = f'LC{route[2]*16 + route[1] + 1}' if route[0] == 'cell' else None
        # The decoder folds the copying cell into its readers.
        if copy in got:
            assert got.pop(copy) == P['b'], (part, route)
        rename = {f'P{moved["b"]}': P['b']}
        if copy:
            rename[copy] = P['b']
        got = {k: re.sub(r'\b(P\d+|LC\d+)\b', lambda m: rename.get(m[1], m[1]), v)
               for k, v in got.items()}
        def norm(eqs):
            return {k: sorted(sorted(t.split(' & ')) for t in v.split(' # '))
                    for k, v in eqs.items()}
        assert norm(got) == norm(eqs_base), (part, route)
        # The same route with the line on an option no fit has used.
        if route[0] == 'cell':
            c[LOCAL + 6*route[3] + route[4]] = 1
            c[LOCAL + 6*28 + 4] = 0
            for row in range(0, 16*570, 114):
                if not c[row + 2*route[3]] or not c[row + 2*route[3] + 1]:
                    c[row + 56], c[row + 57] = c[row + 2*route[3]], c[row + 2*route[3] + 1]
                    c[row + 2*route[3]] = c[row + 2*route[3] + 1] = 1
            run(pof(part, c), error='unverified MAX 9000 LAB line option')
    # Global clear with a product preset.
    c = b[:]
    cfg = CONTROL + 24*6
    c[cfg:cfg+14] = [(0x00db >> i) & 1 for i in range(14)]
    c[6*570 + 2*114:6*570 + 3*114] = b'\1'*114
    eqs = equations(pof(part, c), tool)
    assert eqs['LC7.ar'] == '!' + P['r'] and eqs['LC7.ap'] == P['a'], (part, eqs)
    # With a clear product as well, the global clear is refused.
    c[cfg:cfg+14] = [(0x00df >> i) & 1 for i in range(14)]
    c[6*570 + 2*114 + 2*0] = 0
    run(pof(part, c), error='clear combination')
    # Modes of MAX+PLUS II fits (max9_controls probes tw, gw, gy, xc and
    # xd): the global clear with a product preset and a sum of products
    # 1 and 2 (0x0059) or 1 to 3 (0x0051, product 3 tied low); a T
    # register with a product clock and preset (0x1139); the XOR of
    # product 1 with a product clock (0x122b, 0x123b with a preset).
    # The same without the global clear (0x0019, 0x0011; probes pq, pp),
    # with a product clock and clear (0x102d, probe pc), and a register on
    # dedicated input 2 (bit 12 without bit 5, global bit 80; 0x108b,
    # probe kf). Product 1 reads the input register of d; product 3,
    # where it clocks, reads a as product 4 does.
    sop = lambda e: sorted(e.split(' # '))
    k2 = f'P{leads(part)[164+2]}'
    for mode, want in [
            (0x0019, {'LC7.d': sorted([P['b'], ioc_q]), 'LC7.ap': P['a'], 'LC7.ck': P['k']}),
            (0x0011, {'LC7.d': sorted([P['b'], ioc_q]), 'LC7.ap': P['a'], 'LC7.ck': P['k']}),
            (0x102d, {'LC7.d': sorted([P['a'], ioc_q]), 'LC7.ar': P['b'], 'LC7.ck': P['a']}),
            (0x108b, {'LC7.d': ioc_q, 'LC7.ck': k2}),
            (0x0059, {'LC7.d': sorted([P['b'], ioc_q]), 'LC7.ar': '!' + P['r'], 'LC7.ap': P['a'],
                      'LC7.ck': P['k']}),
            (0x0051, {'LC7.d': sorted([P['b'], ioc_q]), 'LC7.ar': '!' + P['r'], 'LC7.ap': P['a'],
                      'LC7.ck': P['k']}),
            (0x1139, {'LC7.t': sorted([P['b'], ioc_q]), 'LC7.ap': P['a'], 'LC7.ck': P['a']}),
            (0x122b, {'LC7.d': f'( {P["b"]} # {P["a"]} ) $ ( {ioc_q} )', 'LC7.ck': P['a']}),
            (0x123b, {'LC7.d': f'( {P["b"]} ) $ ( {ioc_q} )', 'LC7.ap': P['a'], 'LC7.ck': P['a']})]:
        c = b[:]
        c[cfg:cfg+14] = [(mode >> i) & 1 for i in range(14)]
        row = 6*570
        if mode in (0x0051, 0x0011):
            c[row + 3*114:row + 4*114] = bytes(114)
        if mode & 0x1020 == 0x1020:
            c[row + 3*114:row + 4*114] = c[row + 4*114:row + 5*114]
        if mode == 0x108b:
            for t in (2, 4):
                c[row + t*114:row + (t+1)*114] = b'\1'*114
            c[GLOBAL + 80] = 0
        eqs = equations(pof(part, c), tool)
        for k, v in want.items():
            got = eqs.get(k)
            assert (sop(got) if got and isinstance(v, list) else got) == v, (part, hex(mode), k, eqs)
        assert ('LC7.ar' in eqs) == (mode & 0x44 != 0) and ('LC7.ce' not in eqs), (part, hex(mode), eqs)
        assert ('LC7.ap' in eqs) == (mode & 0x10 != 0), (part, hex(mode), eqs)
        if mode == 0x108b:
            # Its falling edge through bit 81; both switches are refused.
            c[GLOBAL + 80], c[GLOBAL + 81] = 1, 0
            assert equations(pof(part, c), tool)['LC7.ck'] == '!' + k2, part
            c[GLOBAL + 80] = 0
            run(pof(part, c), error='global clock switch')
    # The falling edge of dedicated input 1 clocks the cell and I/O
    # registers through global bit 78; with bit 77 as well it is refused.
    c = b[:]
    c[GLOBAL + 77], c[GLOBAL + 78] = 1, 0
    eqs = equations(pof(part, c), tool)
    assert eqs['LC7.ck'] == '!' + P['k'] and eqs[ioc_q + '.ck'] == '!' + P['k'], (part, eqs)
    c[GLOBAL + 77] = 0
    run(pof(part, c), error='global clock switch')
    oe = PAD + 41*8
    reg = COLPAD + 48*6
    inreg = COLPAD + 48*22
    cases = [
        # Output enables: no line, two lines, a line on an output that
        # is always enabled, and the dedicated input or channel drivers.
        ([(oe+7, 1)], 'missing MAX 9000 output enable line'),
        ([(oe+3, 0)], 'conflicting MAX 9000 output enable lines'),
        ([(COLPAD+48*3+2, 0)], 'output enable select'),
        ([(GLOBAL+46, 1)], 'undriven MAX 9000 peripheral line'),
        ([(GLOBAL+47, 0)], 'conflicting MAX 9000 peripheral line drivers'),
        ([(GLOBAL+73, 1)], 'dedicated input polarity switch'),
        ([(GLOBAL+84, 0)], 'dedicated input polarity switch'),
        ([(GLOBAL+68, 0)], 'conflicting MAX 9000 peripheral line drivers'),
        # I/O cell registers.
        ([(inreg+23, 1)], 'I/O register mode'),
        ([(inreg+19, 1)], 'without a clock'),
        ([(inreg+20, 0)], 'conflicting MAX 9000 I/O register clocks'),
        ([(GLOBAL+77, 1)], 'global clock switch'),
        ([(inreg+26, 1)], 'I/O register clear'),
        ([(inreg+24, 0)], 'conflicting MAX 9000 I/O register clears'),
        ([(inreg+18, 1)], 'I/O register clock enable'),
        ([(inreg+12, 0)], 'conflicting MAX 9000 I/O register clock enables'),
        ([(inreg+2, 0)], 'input pad with an output enable'),
        ([(reg+31+3, 1)], 'output register without a source'),
        ([(reg+27, 1)], 'output source'),
        ([(reg+10, 1)], 'unused pad'),
        ([(COLPAD+48*3+10, 0)], 'unsupported MAX 9000 I/O register'),
    ]
    for flips, msg in cases:
        c = b[:]
        for pos, v in flips:
            c[pos] = v
        run(pof(part, c), error=msg)


if __name__ == '__main__':
    tool = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        previous = os.getcwd()
        try:
            os.chdir(tmp)
            check(tool)
        finally:
            os.chdir(previous)
