# SPDX-License-Identifier: BSD-2-Clause
"""Exercise both ends of the interconnect and registered feedback."""
from pathlib import Path
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
from jedsim_classic import crc, packet

# Cell count, bit length, order-code packages
DIES = {
    '7032S': (32, 15033, 'LC44 TC44'), '7032AE': (32, 15106, 'LC44 TC44'),
    '7032B': (32, 15464, 'TC44'),
    '7064S': (64, 30609, 'LC44 LC84 TC44 TC100'),
    '7064AE': (64, 30746, 'FC100 LC44 TC44 TC100'),
    '7064B': (64, 31440, 'FC100 TC44 TC100'),
    '7128S': (128, 62703, 'LC84 QC100 QC160 TC100'),
    '7128AE': (128, 62936, 'FC100 TC100 TC144'), '7128B': (128, 64142, 'TC100 TC144'),
    '7160S': (160, 78963, 'LC84 QC160 TC100'), '7192S': (192, 96045, 'QC160'),
    '7256S': (256, 131505, 'QC208 RC208'),
    '7256AE': (256, 131930, 'FC100 FC256 QC208 TC100 TC144'),
    '7256B': (256, 134160, 'FC256 TC100 TC144'),
    '7512AE': (512, 282952, 'FC256 QC208 TC144 BC256'),
    '7512B': (512, 286838, 'FC256 QC208 TC144 UC169 BC256'),
}

# PIA select offsets, input pins, I/O indices, LC indices and output pins.
ROUTES = {
    (32, 'LC44'): ((1, 6, 10), (2, 29, 28), (0, 1, 2), (0, 1, 2), (4, 5, 6)),
    (32, 'TC44'): ((1, 6, 10), (40, 23, 22), (0, 1, 2), (0, 1, 2), (42, 43, 44)),
    (64, 'FC100'): ((3, 12, 20), (18, 59, 8), (0, 1, 2), (0, 1, 2), (54, 42, 41)),
    (64, 'LC44'): ((4, 12, 22), (32, 31, 14), (0, 2, 3), (0, 2, 3), (12, 11, 9)),
    (64, 'LC84'): ((3, 12, 20), (76, 60, 75), (0, 1, 2), (0, 1, 2), (22, 21, 20)),
    (64, 'TC44'): ((4, 12, 22), (26, 25, 8), (0, 2, 3), (0, 2, 3), (6, 5, 3)),
    (64, 'TC100'): ((3, 12, 20), (80, 60, 79), (0, 1, 2), (0, 1, 2), (14, 13, 12)),
    (128, 'FC100'): ((7, 21, 36), (5, 7, 10), (0, 1, 3), (0, 2, 4), (21, 11, 12)),
    (128, 'LC84'): ((7, 21, 36), (2, 77, 71), (1, 3, 4), (2, 4, 5), (12, 11, 10)),
    (128, 'TC100'): ((7, 21, 36), (90, 81, 73), (0, 1, 3), (0, 2, 4), (2, 1, 100)),
    (128, 'TC144'): ((7, 21, 35), (128, 114, 116), (0, 1, 2), (0, 2, 3), (143, 142, 141)),
    (128, 'QC100'): ((7, 21, 36), (92, 83, 75), (0, 1, 3), (0, 2, 4), (4, 3, 2)),
    (128, 'QC160'): ((7, 21, 35), (142, 132, 134), (0, 1, 2), (0, 2, 3), (160, 159, 158)),
    (160, 'LC84'): ((8, 25, 41), (2, 77, 73), (0, 1, 4), (0, 2, 7), (11, 10, 9)),
    (160, 'TC100'): ((8, 25, 41), (90, 81, 76), (0, 1, 3), (0, 2, 5), (100, 99, 98)),
    (160, 'QC160'): ((8, 25, 41), (142, 132, 122), (0, 1, 2), (0, 2, 4), (158, 153, 152)),
    (192, 'QC160'): ((10, 30, 49), (131, 122, 142), (0, 1, 2), (0, 2, 4), (156, 154, 153)),
    (256, 'FC100'): ((15, 39, 66), (9, 5, 47), (0, 2, 6), (0, 4, 10), (21, 11, 12)),
    (256, 'FC256'): ((14, 39, 65), (10, 56, 28), (0, 1, 2), (0, 2, 4), (35, 36, 69)),
    (256, 'TC100'): ((15, 39, 66), (78, 90, 68), (4, 5, 6), (7, 8, 10), (2, 1, 100)),
    (256, 'TC144'): ((14, 39, 66), (119, 128, 97), (1, 2, 3), (2, 4, 5), (2, 1, 143)),
    (256, 'QC208'): ((14, 39, 65), (192, 181, 201), (0, 1, 2), (0, 2, 4), (153, 154, 159)),
    (512, 'FC256'): ((2, 43, 86), (250, 235, 215), (0, 1, 2), (0, 4, 8), (55, 39, 23)),
    (512, 'QC208'): ((2, 44, 86), (68, 53, 89), (0, 2, 3), (0, 8, 10), (173, 175, 176)),
    (512, 'TC144'): ((2, 44, 86), (63, 72, 46), (0, 3, 4), (0, 10, 13), (134, 133, 132)),
    (512, 'UC169'): ((2, 44, 86), (138, 141, 162), (0, 3, 4), (0, 10, 13), (32, 19, 6)),
    # the FC256 routes; BGA256 pins count 400 positions, 20 to a row
    (512, 'BC256'): ((2, 43, 86), (258, 278, 158), (0, 1, 2), (0, 4, 8), (143, 142, 141)),
}
ROUTES[256, 'RC208'] = ROUTES[256, 'QC208']
PADS = {32: 32, 64: 64, 128: 96, 160: 100, 192: 120, 256: 160, 512: 208}


def pad_fields(die):
    """The pads, their stride, and the distance of the last pad's enable
    field from the end. The 512-cell die has one more bit after the field
    (set for enables 7 to 10), which a written field clears."""
    n, _, _ = DIES[die]
    kind = die[4]
    wide = n == 512
    return (PADS[n], dict(S=6, A=7, B=12)[kind] + wide,
            dict(S=33, A=39, B=55)[kind] + wide, '0' if wide else '')


def names():
    for die, (_, _, packages) in DIES.items():
        for pkg in packages.split():
            kind = dict(L='plcc', T='tqfp', Q='pqfp', R='rqfp', F='fbga', U='ubga', B='bga')[pkg[0]]
            yield 'epm'+die.lower()+kind+pkg[2:], die, pkg


def design(die, pkg, invert=2):
    n, size, _ = DIES[die]
    indices, _, pads, cells, _ = ROUTES[n, pkg]
    count, step, end, hi = pad_fields(die)
    kind = die[4]
    stride = dict(S=13, A=14, B=15)[kind]
    b = list('1' * size)
    pos = 440*n
    for j in range(n):
        code = '1111010000011'
        if j in cells:
            i = cells.index(j)
            code = '0011110001100' if invert & (1 << i) else '0011110000100'
            start = j*440
            b[start+2*i] = b[start+2*((i+1) % 3)+1] = '0'
            b[start+88+2*((i+2) % 3)] = '0'
            b[start+176:start+440] = '0'*264
        b[pos:pos+13] = code
        pos += stride
    for j, selector in enumerate(indices):
        b[pos+selector+(2*j if kind == 'B' else 0)] = '0'
    last = size-end
    for j in range(count):
        pos = last-step*(count-1-j)
        field = '111' if j in pads else '001' if kind == 'S' else '100'
        b[pos:pos+3+len(hi)] = field+hi
        if kind == 'S':
            b[pos+3] = '0'
    if kind == 'S':
        b[-27] = b[-17] = '0'
    else:
        b[-36] = b[-33] = '0'
    return b


def pof(die, pkg, bits, design=b'\0', high=None):
    """high replaces the high half of the bit count that MAX+PLUS II
    writes beside the count (Quartus II writes 0)"""
    data = b'POF\0'+struct.pack('<II', 65536, 6)
    data += packet(1, b'test\0')+packet(2, ('EPM'+die+pkg+'-10\0').encode())
    data += packet(3, design)+packet(5, b'\0\0')
    raw = int(''.join(reversed(bits)), 2).to_bytes((len(bits)+7)//8, 'little')
    data += packet(17, struct.pack('<IHIH', 0, len(bits) >> 16 if high is None else high, len(bits), 1)+raw)+struct.pack('<HI', 8, 2)
    return data+struct.pack('<H', crc(data))


def vectors(die, pkg, invert=2):
    _, ins, _, _, outs = ROUTES[DIES[die][0], pkg]
    steps = [f'{i:03b}' for i in range(8)]
    expected = []
    for step in steps:
        a = list(map(int, step))*2
        expected.append(''.join('LH'[bool((a[j] and not a[j+1]) or a[j+2]) ^
                                     bool(invert & (1 << j))] for j in range(3)))
    return dict(pins=dict(zip('abcxyz', ins+outs)), inputs=list('abc'), outputs=list('xyz'),
                bidir=[], steps=steps, expect=expected)


# Pad used for the first bonded output in the final LAB.
LAST = {
    32: dict(LC44=41, TC44=35),
    64: dict(FC100=57, LC44=33, TC100=63, TC44=27, LC84=63),
    128: dict(FC100=30, TC100=75, TC144=106, LC84=73, QC100=77, QC160=121),
    160: dict(LC84=74, QC160=123, TC100=77),
    192: dict(QC160=125),
    256: dict(FC100=77, FC256=235, QC208=65, RC208=65, TC100=46, TC144=66),
    512: dict(FC256=58, QC208=192, TC144=118, UC169=73, BC256=241),
}


def last_lab(die, pkg):
    n, size, _ = DIES[die]
    kind = die[4]
    width = dict(S=13, A=14, B=15)[kind]
    nc, stride, end, hi = pad_fields(die)
    first = size-end-(nc-1)*stride
    slot = nc-nc*16//n
    cell = n-16
    if n == 128 and pkg == 'LC84':
        cell += 2
        slot += 1
    bits = design(die, pkg)
    pia = n*(440+width)
    bits[:pia] = '1'*(440*n)+'1111010000011'.ljust(width, '1')*n
    bits[pia:first] = '1'*(first-pia)
    for i in range(nc):
        pos = first+stride*i
        bits[pos:pos+3+len(hi)] = ('111' if i == slot else '001' if kind == 'S' else '100')+hi
    pos = 440*n+width*cell
    bits[pos:pos+13] = '0011110000100'
    # Use one dedicated input directly. On larger parts, select
    # the other through the two-by-two switch in the opposite bank.
    a, b = dict(LC44=(2, 1), LC84=(2, 1), TC44=(40, 39), TC100=(90, 89),
                QC100=(92, 91), QC160=(142, 141), FC100=(5, 15),
                TC144=(128, 127), FC256=(57, 73), RC208=(184, 183),
                QC208=(184, 183), UC169=(59, 45), BC256=(183, 182))[pkg]
    if n == 256 and pkg in ('FC100', 'TC100', 'TC144'):
        a, b = (6, 16) if pkg == 'FC100' else (a-3, b-1)
    if n == 512:
        # the first and second dedicated inputs: D8 and E8 on the FBGA
        # (K3 and K2 on the BGA, as above)
        a, b = dict(FC256=(56, 72), QC208=(181, 182)).get(pkg, (a, b))
    line, selector, step = {32: (0, 1, 4), 64: (6, 3, 8), 128: (0, 7, 14), 160: (0, 8, 16),
                            192: (2, 11, 19), 256: (28, 14, 25), 512: (0, 0, 42)}[n]
    if kind == 'B':
        step += 2
    lab = n//16-1
    other = {128: 9, 160: 9, 192: 10, 256: 20, 512: 9}.get(n, line)
    if n >= 128:
        # Route the local source via its other dedicated tap to avoid
        # selecting the same line for both product inputs.
        local, tap = {128: (15, 7), 160: (14, 9), 192: (15, 10), 256: (25, 14), 512: (10, 0)}[n]
        bits[pia+(lab*36+other+1)*step-1-(2 if kind == 'B' else 0)] = '0'
        bits[pia+((3 if n == 256 else 0)*36+line)*step+selector] = '0'
    else:
        local, tap = line+9, selector
        bits[pia+(lab*36+line)*step+selector] = '0'
    bits[pia+(lab*36+local)*step+tap] = '0'
    bits[440*cell+other*2] = bits[440*cell+local*2+1] = '0'
    bits[440*cell+88:440*(cell+1)] = '0'*352
    return bits, dict(pins=dict(a=a, b=b, y=LAST[n][pkg]), inputs=['a', 'b'],
                      outputs=['y'], bidir=[], steps=['00', '01', '10', '11'],
                      expect=['L', 'L', 'H', 'L'])


def single_product(die, pkg):
    # Move the final LAB's product to the direct data path. Use a
    # register on the largest die, with the local line as its data.
    bits, meta = last_lab(die, pkg)
    n = DIES[die][0]
    cell = n-16 + (2 if n == 128 and pkg == 'LC84' else 0)
    start = 440*cell
    width = dict(S=13, A=14, B=15)[die[4]]
    cfg = 440*n+width*cell
    product = bits[start:start+88]
    mode = 0x14bf
    if n == 256:
        mode = 0x108f
        product = list('1'*88)
        product[2*25] = '0'
        pins = meta['pins']
        meta.update(pins=dict(data=pins['b'], clk=pins['a'], y=pins['y']),
                    inputs=['data', 'clk'], registered=True,
                    steps=['00', '10', '11', '01', '00', '01'], expect=list('LLHHHL'))
    bits[cfg:cfg+13] = f'{mode:013b}'[::-1]
    bits[start:start+440] = list('1'*88)+product+list('1'*264)
    if n == 256:
        bits[start+176:start+264] = '0'*88  # inactive clear
    return bits, meta


def registered():
    # Route pin 2 through buried LC4 in LAB A into a flip-flop in
    # LAB B (LC17). Pin 43 clocks the data onto pin 41.
    bits, _ = last_lab('7032S', 'LC44')
    pia = 32*453
    bits[pia:pia+288] = '1'*288
    bits[pia+1] = bits[pia+144] = '0'
    for cell, mode in [(3, 0x142d), (16, 0x100d)]:
        cfg = 440*32+13*cell
        bits[cfg:cfg+13] = f'{mode:013b}'[::-1]
        start = 440*cell
        bits[start:start+440] = '1'*88+'0'+'1'*87+'0'*88+'1'*88+'0'*88
    meta = dict(pins=dict(a=2, clk=43, y=41), inputs=['a', 'clk'], outputs=['y'],
                bidir=[], registered=True, steps=['00', '10', '11', '01', '00', '01'],
                expect=list('LLHHHL'))
    return bits, meta


def term(*lines):
    """A product of the given LAB lines, all true."""
    return ''.join('0' if j % 2 == 0 and j // 2 in lines else '1' for j in range(88))


def modes():
    # LC17 modes from a fitted 7064S image. LAB B line 0 is pin 2
    # through buried LC4, line 1 is pin 29 and line 4 is pin 31.
    pia = 32*453
    unused = '0'*88
    for mode, rows, meta in [
            (0x002d, (term(0), term(4), term(1), unused),
             dict(pins=dict(a=2, ck=29, clr=31, y=41), registered=True,
                  steps='000 100 110 010 011 010 110 100 110 111 101 100'.split(),
                  expect=list('LLHHLLLLHLLL'))),
            (0x1301, (term(0), unused, unused, unused),
             dict(pins=dict(a=2, clk=43, y=41), registered=True,
                  steps='00 01 00 01 00 10 11 10 00 01 11 10 00 01'.split(),
                  expect=list('LHHLLLLLLHHHHL'))),
            (0x1623, (term(0), unused, term(1), unused),
             dict(pins=dict(a=2, b=29, y=41), steps=['00', '01', '10', '11'],
                  expect=list('LHHL'))),
            # Direct data with the global clear from GCLRn (pin 1), as
            # MAX+PLUS II fits a register cleared from a dedicated pin.
            (0x10df, (term(0), unused, '1'*88, unused),
             dict(pins=dict(a=2, clk=43, nclr=1, y=41), registered=True,
                  steps='001 101 111 011 010 011 001 101 111 110'.split(),
                  expect=list('LLHHLLLLHL')))]:
        bits, _ = registered()
        bits[pia+(36+1)*4+2] = bits[pia+(36+4)*4+2] = '0'
        cfg = 440*32+13*16
        bits[cfg:cfg+13] = f'{mode:013b}'[::-1]
        bits[440*16:440*17] = '1'*88+''.join(rows)
        names = list(meta['pins'])
        meta.update(inputs=names[:-1], outputs=names[-1:], bidir=[])
        yield mode, bits, meta


def control(die, pkg, mode=0x008b, second=True, high=False):
    """LC17 of a 32-cell AE or B die as a register with direct data from
    the dedicated pin of PIA line 9. The second global clock is GCLK2
    (the other dedicated pin of line 0) or, without second, GCLK1
    inverted, as MAX+PLUS II fits them. high makes it power up high."""
    bits, meta = last_lab(die, pkg)
    width = dict(A=14, B=15)[die[4]]
    cfg = 440*32+width*16
    bits[cfg:cfg+width] = f'{mode:013b}'[::-1]+('0' if high else '1')+'1'*(width-14)
    bits[440*16:440*17] = '1'*88+term(9)+'1'*264
    bits[-35] = '0' if second else '1'
    pins = meta['pins']
    clk = pins['a'] if second else dict(LC44=43, TC44=37)[pkg]
    steps = ['00', '10', '11', '01', '00', '01'] if second else ['01', '11', '10', '00', '01', '00']
    meta.update(pins=dict(data=pins['b'], clk=clk, y=pins['y']), inputs=['data', 'clk'],
                registered=True, steps=steps, expect=list('HHHHHL' if high else 'LLHHHL'))
    if high:
        meta['portable'] = False
    return bits, meta


def enabled(die, pkg):
    """The last-LAB output of a 32-cell AE or B die enabled by the
    second global enable, which selects the pin of input a."""
    bits, meta = last_lab(die, pkg)
    kind = die[4]
    b = 2*(kind == 'B')
    oe = 32*(440+dict(A=14, B=15)[kind])+72*(4+b)
    bits[oe+5+b+1] = '0'                   # second selector, position 1 (pin a)
    bits[oe+5+b+4] = '0'                   # not inverted
    field = len(bits)-dict(A=39, B=55)[kind]-dict(A=7, B=12)[kind]*15
    bits[field:field+3] = '110'            # the second enable, in reverse order
    meta.update(expect=['Z', 'Z', 'H', 'L'], portable=False)
    return bits, meta


def drained(die, pkg):
    """The last-LAB output of a 32-cell AE or B die as an open drain."""
    bits, meta = last_lab(die, pkg)
    kind = die[4]
    field = len(bits)-dict(A=39, B=55)[kind]-dict(A=7, B=12)[kind]*15
    bits[field-2] = '0'                    # pad bit 2 on AE, bit 1 on B
    meta.update(expect=['L', 'L', 'Z', 'L'], portable=False)
    return bits, meta


def enabled64():
    """The last-LAB output of an EPM7064SLC44 enabled by the first
    global enable, whose fifth position selects pin 11, as in MAX+PLUS II
    fits; the reader took that position for a pad no 44-pin package
    bonds."""
    bits, meta = last_lab('7064S', 'LC44')
    oe = 64*(440+13)+4*36*8
    bits[oe+4] = bits[oe+8] = '0'          # position 4, not inverted
    field = len(bits)-33-6*(64-1-48)        # the pad of the first cell of LAB D
    bits[field:field+3] = '101'            # the first enable
    pins = meta['pins']
    meta.update(pins=dict(a=pins['a'], b=pins['b'], e=11, y=pins['y']), inputs=['a', 'b', 'e'],
                steps=['100', '101', '111', '001'], expect=['Z', 'H', 'L', 'L'], portable=False)
    two = bits.copy()
    two[oe+5] = '0'                        # a second position of the same selector
    return bits, meta, [(two, 'global route')]


def enabled512(die, pkg='FC256'):
    """The last-LAB output of a 512-cell FBGA256 enabled by the seventh
    global enable, which selects pin 52 (F4) at position 20 as in
    MAX+PLUS II fits (the same pad is ball A2, pin 2, of the BGA256).
    The pad's enable field is zero with the bit after it set."""
    bits, meta = last_lab(die, pkg)
    width = dict(A=14, B=15)[die[4]]
    step = 42 + 2*(die[4] == 'B')
    oe = 512*(440+width)+1152*step+6*step
    bits[oe+20] = bits[oe+41] = '0'        # position 20, not inverted
    nc, stride, end, _ = pad_fields(die)
    field = len(bits)-end-stride*(nc-1-202)
    bits[field:field+4] = '0001'
    pins = meta['pins']
    meta.update(pins=dict(a=pins['a'], b=pins['b'], e=dict(FC256=52, BC256=2)[pkg], y=pins['y']),
                inputs=['a', 'b', 'e'],
                steps=['100', '101', '111', '001'], expect=['Z', 'H', 'L', 'L'], portable=False)
    # A second position of the same selector, and a field the set bit
    # leaves unused.
    route = bits.copy()
    route[oe+19] = '0'
    pad = bits.copy()
    pad[field:field+4] = '1001'
    return bits, meta, [(route, 'global route'), (pad, 'pad mode')]


def fed512(die):
    """The same output enabled by the sixth global enable, whose position
    32 selects the feedback of LC512, as in MAX+PLUS II fits that lock
    the enabling register to that cell. LC512 copies the output's logic,
    so the output drives high or floats."""
    bits, meta = last_lab(die, 'FC256')
    width = dict(A=14, B=15)[die[4]]
    step = 42 + 2*(die[4] == 'B')
    bits[440*511:440*512] = bits[440*496:440*497]
    cfg = 512*440
    bits[cfg+511*width:cfg+512*width] = bits[cfg+496*width:cfg+497*width]
    oe = 512*(440+width)+1152*step+5*step
    bits[oe+32] = bits[oe+41] = '0'        # position 32, not inverted
    nc, stride, end, _ = pad_fields(die)
    field = len(bits)-end-stride*(nc-1-202)
    bits[field:field+4] = '0110'           # the sixth enable, in reverse order
    meta.update(expect=['Z', 'Z', 'H', 'Z'], portable=False)
    # Position 34 has shown no source yet.
    route = bits.copy()
    route[oe+32] = '1'
    route[oe+34] = '0'
    return bits, meta, [(route, 'global route')]


def cleared256(die='7256AE', pkg='TC144'):
    """A register of the last LAB of a 256-cell die cleared from GCLRn,
    which is pin 127 of the TQFP144, the third dedicated input in the
    order of the smaller dies' fourth to first."""
    bits, meta = single_product(die, pkg)
    width = dict(S=13, A=14, B=15)[die[4]]
    cfg = 440*256+width*240
    bits[cfg:cfg+13] = f'{0x10df:013b}'[::-1]   # GCLK1, global clear, direct data
    bits[440*240+352:440*241] = '0'*88          # inactive preset
    pins = meta['pins']
    meta.update(pins=dict(data=pins['data'], clk=pins['clk'], nclr=127, y=pins['y']),
                inputs=['data', 'clk', 'nclr'],
                steps='001 101 111 011 010 011 111 101 111'.split(), expect=list('LLHHLLLLH'))
    other = bits.copy()
    other[cfg:cfg+13] = f'{0x10df ^ 0x80:013b}'[::-1]
    return bits, meta, [(other, 'mode')]


def quartus(die, pkg, mode):
    """LC17 of a 32-cell die in a setting of the Quartus II fits of
    designs on S, AE and B parts. Line 0 is pin a (GCLK2), line 9 pin b
    (GCLRn): the registers count on GCLK1 with a clear from b."""
    bits, meta = last_lab(die, pkg)
    width = dict(S=13, A=14, B=15)[die[4]]
    cfg = 440*32+width*16
    bits[cfg:cfg+13] = f'{mode:013b}'[::-1]
    none, true = '0'*88, '1'*88
    pins = meta['pins']
    clk = dict(LC44=43, TC44=37)[pkg]
    rows, update = {
        # XOR of row 1 with the sum of the others
        0x1622: ((none, term(0), term(9), none, none), dict(expect=list('LHHL'))),
        # sum of rows 1 and 4
        0x142d: ((true, term(0), none, true, term(9)), dict(expect=list('LHHH'))),
        # T register, rows 1 and 4 its data, row 3 the clock enable
        0x114d: ((true, term(0), none, true, none),
                 dict(pins=dict(a=pins['a'], nclr=pins['b'], clk=clk, y=pins['y']),
                      inputs=['a', 'nclr', 'clk'], registered=True,
                      steps='010 110 111 010 011 001 011 010 110 111 101'.split(),
                      expect=list('LLHHHLLLLHL'))),
        # T register toggling while row 3 enables it
        0x11cf: ((true, true, none, term(0), none),
                 dict(pins=dict(en=pins['a'], nclr=pins['b'], clk=clk, y=pins['y']),
                      inputs=['en', 'nclr', 'clk'], registered=True,
                      steps='110 111 110 111 010 011 010 110 111 101 111'.split(),
                      expect=list('LHHLLLLLHLL'))),
        # T register toggling while row 3 enables it, row 4 a preset
        # from b
        0x119f: ((none, none, none, term(0), term(9)),
                 dict(pins=dict(a=pins['a'], pre=pins['b'], clk=clk, y=pins['y']),
                      inputs=['a', 'pre', 'clk'], registered=True,
                      steps='000 010 000 101 100 101 001 000 001 100 101 111 110'.split(),
                      expect=list('LHHLLHHHHHLHH'))),
    }[mode]
    bits[440*16:440*17] = ''.join(rows)
    meta.update(update)
    return bits, meta


# Settings MAX+PLUS II fits produced on S, AE and B parts alike for
# sums that fill all five terms, inverted or through the XOR input, and
# for registers with one control each, a product clock with clear and
# preset, or a toggle register with clock enable and global clear.
PROBED = (0x0001, 0x0101, 0x0201, 0x1004, 0x1010, 0x1041, 0x1101, 0x1104, 0x1139, 0x1141,
          0x1148, 0x1179, 0x1201, 0x123b, 0x123e, 0x127b, 0x1421, 0x1621,
          # and the ones S images of other fitters had shown: registers on
          # either global clock with clock enable, global or product
          # clear or product preset, sums of up to five terms, inverted or
          # through the XOR input
          0x0000, 0x0009, 0x000d, 0x0041, 0x0049, 0x0100, 0x0109, 0x010d, 0x0141, 0x0202, 0x0203,
          0x020d, 0x0300, 0x0301, 0x0309, 0x030d, 0x1005, 0x1009, 0x100d, 0x1100, 0x1105, 0x1109,
          0x110d, 0x1140, 0x1200, 0x1204, 0x1207, 0x1208, 0x120b, 0x120d, 0x1210, 0x1212, 0x1301,
          0x130d, 0x1623,
          # and ones Quartus II EPM7512AE fits had shown first: registers
          # on GCLK1 with clock enable, with or without a product clear,
          # inverted or through the XOR input
          0x1008, 0x100c, 0x1108, 0x110c, 0x1209, 0x120a, 0x120c, 0x120e, 0x1309, 0x130c)


# Settings of Quartus II fits that no MAX+PLUS II fit has shown: those of
# Quartus II S and AE fits only (01af, 032d and 0329, once here, the
# probe fits below show on all three families).
QUARTUS_SA = (0x0129, 0x10a0)
QUARTUS_AE = ()
# Those that Quartus II 13.0 fits of probe designs showed on S, AE and
# B parts alike: registers on GCLK1, the second global clock or a
# product clock with global or product clear, product preset or clock
# enable, sums of one to five products, plain, inverted or through the
# XOR input, direct toggles, lending cells and combinational outputs.
QUARTUS_ALL = (0x002d, 0x012d, 0x018f, 0x0228, 0x101d, 0x10a9, 0x10ad, 0x118f, 0x1429, 0x1629,
               0x162b, 0x162d,
               0x0004, 0x0005, 0x0008, 0x000c, 0x0028, 0x0029, 0x002c, 0x0038, 0x0039, 0x003c,
               0x003d, 0x0040, 0x0104, 0x0128, 0x012c, 0x0140, 0x0149, 0x019f, 0x01cf, 0x0200,
               0x0208, 0x0209, 0x020e, 0x0210, 0x0219, 0x0229, 0x022b, 0x022c, 0x022d, 0x022e,
               0x023d, 0x023e, 0x0240, 0x0242, 0x0243, 0x024d, 0x119f, 0x1202, 0x1203, 0x1241,
               # first in Quartus II refits of recovered EPM7160S projects,
               # then in probe fits on all three families: on the second
               # global clock, a toggle register with clock enable (0108),
               # an inverted D register with the global clear (0241) and
               # inverted toggle registers, with a product clear or none
               0x0108, 0x0241, 0x0304, 0x0305, 0x0308)
# Those of MAX+PLUS II images of the max7 corpus that MAX+PLUS II fits of
# control probes then showed on S, AE and B alike.
MAXPLUS_CORPUS = (0x008f, 0x00cb, 0x00db, 0x00df, 0x0115, 0x0119, 0x011d, 0x0216, 0x0217, 0x021d,
                  0x031d, 0x1019, 0x1029, 0x102c, 0x1039, 0x10db, 0x10fb, 0x10ff, 0x1111, 0x112c,
                  0x112d, 0x1159, 0x122b, 0x122e, 0x123d, 0x133d, 0x1431, 0x1631, 0x1633, 0x1639)
# Those of Quartus II images of the max7 corpus that a probe design then
# showed on S, AE and B alike: product-clock, GCLK2 and GCLK1 registers
# with clears, presets and enables, and 016d, before accepted on S only.
QUARTUS_CORPUS = (0x0015, 0x001d, 0x0059, 0x0069, 0x0105, 0x0110, 0x0138, 0x0139, 0x013c, 0x013d,
                  0x016d, 0x0206, 0x020b, 0x022a, 0x0238, 0x0239, 0x023c, 0x024b, 0x0268, 0x026a,
                  0x0328, 0x032c, 0x033c, 0x033d, 0x0349, 0x1040, 0x1048, 0x1049, 0x1059, 0x105d,
                  0x1205, 0x1206, 0x1242, 0x1249, 0x124b, 0x1300, 0x1305, 0x1340, 0x1341, 0x1349,
                  # and of a second probe design; 0329 before on AE only,
                  # 026d on S, 032d on S and AE
                  0x0207, 0x020c, 0x0215, 0x0329, 0x1149, 0x124d, 0x1304, 0x026d, 0x032d,
                  # and of two more, 006d and 0169 before on S only, 01af on
                  # S and AE
                  0x014d, 0x01bf, 0x01ef, 0x022f, 0x026b, 0x033f, 0x034d, 0x036d, 0x1240, 0x1243,
                  0x124a, 0x134d, 0x006d, 0x0169, 0x01af)


def flip(mode):
    """The bits that make a refused neighbour of a setting: bit 7, and
    bit 8 too where bit 7 alone gives a setting (1029 and 10a9, 1631 and
    16b1)"""
    return 0x180 if mode in (0x1029, 0x10a9, 0x1631, 0x16b1) else 0x80


def probed(die, pkg, mode):
    """LC17 of a 32-cell die in setting mode, every row reading pin a,
    and the controls the setting gives its register"""
    bits, _ = last_lab(die, pkg)
    width = dict(S=13, A=14, B=15)[die[4]]
    cfg = 440*32+width*16
    bits[cfg:cfg+13] = f'{mode:013b}'[::-1]
    bits[440*16:440*17] = term(0)*5
    if mode & 0x400 or mode & 0x182 == 0x80:
        return bits, set()
    ext = {'t' if mode & 0x100 else 'd', 'ck'}
    if mode & 8 and not mode & 0x20:
        ext.add('ce')
    if mode & 0x10:
        ext.add('ap')
    if mode & 0x44:
        ext.add('ar')
    return bits, ext


def lender(die, pkg):
    """LC17 of a 32-cell die lends its rows to the sum of LC18, which
    drives the pin of LC18, in the setting of the Quartus II fits."""
    bits, meta = last_lab(die, pkg)
    kind = die[4]
    width = dict(S=13, A=14, B=15)[kind]
    for cell, mode in ((16, 0x10a1), (17, 0x1420)):
        cfg = 440*32+width*cell
        bits[cfg:cfg+13] = f'{mode:013b}'[::-1]
    bits[440*16:440*18] = '1'*88+term(0)+'0'*264 + term(9)+'0'*352
    stride = dict(S=6, A=7, B=12)[kind]
    first = len(bits)-dict(S=33, A=39, B=55)[kind]-31*stride
    bits[first+stride*16:first+stride*16+3] = '001' if kind == 'S' else '100'
    bits[first+stride*17:first+stride*17+3] = '111'
    meta['pins']['y'] = dict(LC44=40, TC44=34)[pkg]
    meta.update(expect=list('LHHH'))
    return bits, meta


def direct_lender(die, pkg, mode):
    """LC17 of a 32-cell die a direct product (row 1, pin b) in setting
    mode, which passes row 4 (pin a) to the sum of LC18 (pin b), which
    drives the pin of LC18: the settings of the Quartus II 9.1 and 13.0
    images of the max7 corpus whose other rows feed the next cell."""
    bits, meta = last_lab(die, pkg)
    kind = die[4]
    width = dict(S=13, A=14, B=15)[kind]
    for cell, m in ((16, mode), (17, 0x1420)):
        cfg = 440*32+width*cell
        bits[cfg:cfg+13] = f'{m:013b}'[::-1]
    none, true = '0'*88, '1'*88
    rows = [true if mode & 1 else none, term(9), none, true if mode & 8 else none, term(0)]
    bits[440*16:440*18] = ''.join(rows) + term(9)+'0'*352
    stride = dict(S=6, A=7, B=12)[kind]
    first = len(bits)-dict(S=33, A=39, B=55)[kind]-31*stride
    bits[first+stride*16:first+stride*16+3] = '001' if kind == 'S' else '100'
    bits[first+stride*17:first+stride*17+3] = '111'
    meta['pins']['y'] = dict(LC44=40, TC44=34)[pkg]
    meta.update(expect=list('LHHH'))
    return bits, meta


def chained(die, pkg):
    """The shared expander of LC20 reads that of LC19 and pin b, as
    MAX+PLUS II and Quartus II fits chain them, and LC17 sums LC20's: a
    or not b. Returns the image, its metadata and the same with LC19
    reading LC20 back, a loop."""
    bits, meta = last_lab(die, pkg)
    width = dict(S=13, A=14, B=15)[die[4]]
    for cell in (18, 19):
        cfg = 440*32+width*cell
        bits[cfg:cfg+13] = f'{0x102f:013b}'[::-1]

    def expander(row, cell):
        return row[:72+cell]+'0'+row[73+cell:]

    bits[440*18:440*19] = term(0)+'1'*352
    bits[440*19:440*20] = expander(term(9), 2)+'1'*352
    bits[440*16:440*16+88] = expander('1'*88, 3)
    meta.update(expect=list('HLHH'))
    loop = bits.copy()
    loop[440*18:440*18+88] = expander(term(0), 3)
    return bits, meta, loop


def unused512(die, pkg='TC144'):
    """A 512-cell image with an unused pad as Quartus II writes it, the
    bit after the enable field clear, and as MAX+PLUS II does, that bit
    set; and a pad that sets it with an enable field it leaves unused."""
    bits = design(die, pkg)
    nc, stride, end, _ = pad_fields(die)
    field = len(bits)-end-stride*(nc-1-200)
    if die[4] == 'B':
        raw = 0x1fbb                       # enable field from bit 3
        start = field-3
    else:
        raw = 0x77                         # enable field from bit 4
        start = field-4
    n = stride
    quartus = bits.copy()
    quartus[start:start+n] = f'{raw:0{n}b}'[::-1]
    maxplus = bits.copy()
    maxplus[start:start+n] = f'{raw | 1 << (field-start+3):0{n}b}'[::-1]
    bad = maxplus.copy()
    bad[field:field+3] = '101'
    return quartus, maxplus, bad


def fitted():
    """Controls from MAX+PLUS II fits, each with a refused neighbour:
    (die, package, image, metadata, refusals)."""
    yield ('7064S', 'LC44', *enabled64())
    yield ('7256AE', 'TC144', *cleared256())
    yield ('7512AE', 'FC256', *fed512('7512AE'))
    yield ('7512B', 'FC256', *fed512('7512B'))
    yield ('7512AE', 'FC256', *enabled512('7512AE'))
    yield ('7512B', 'FC256', *enabled512('7512B'))
    yield ('7512AE', 'BC256', *enabled512('7512AE', 'BC256'))
    # The settings of the Quartus II fits, on each family; flipping bit 7
    # gives a setting that no fit has produced.
    for die, pkg in (('7032S', 'LC44'), ('7032AE', 'LC44'), ('7032B', 'TC44')):
        width = dict(S=13, A=14, B=15)[die[4]]
        for mode in (0x1622, 0x142d, 0x114d, 0x11cf, 0x119f):
            bits, meta = quartus(die, pkg, mode)
            other = bits.copy()
            cfg = 440*32+width*16
            # (16a2, 1622 with bit 7, is a setting of Quartus II 9.1)
            other[cfg:cfg+13] = f'{mode ^ (0x180 if mode == 0x1622 else 0x80):013b}'[::-1]
            yield die, pkg, bits, meta, [(other, 'mode')]
            if mode == 0x142d:
                # Quartus II 3.0 ties row 2, which the setting leaves
                # out of the sum, low through both polarities of the
                # first line; erased, the row stays refused.
                tied, erased = bits.copy(), bits.copy()
                tied[440*16+176:440*16+264] = '00'+'1'*86
                erased[440*16+176:440*16+264] = '1'*88
                yield die, pkg, tied, meta, [(erased, 'product allocation')]
            if width == 15 and mode == 0x1622:
                # Quartus II clears the last bit of a combinational B cell
                # (a register keeps it erased, see control() below)
                bits = bits.copy()
                bits[cfg+14] = '0'
                yield die, pkg, bits, meta, []
        bits, meta, loop = chained(die, pkg)
        yield die, pkg, bits, meta, [(loop, 'expander loop')]
        bits, meta = lender(die, pkg)
        other = bits.copy()
        cfg = 440*32+width*16
        other[cfg:cfg+13] = f'{0x10a1 ^ 0x100:013b}'[::-1]
        yield die, pkg, bits, meta, [(other, 'mode')]
        for mode in (0x14a7, 0x16a2, 0x16ae, 0x108b):
            bits, meta = direct_lender(die, pkg, mode)
            # a direct product no fit has shown passing a row on
            other = direct_lender(die, pkg, 0x10cb)[0]
            yield die, pkg, bits, meta, [(other, 'product allocation')]
    for die, pkg in (('7032AE', 'LC44'), ('7032B', 'TC44')):
        width = dict(A=14, B=15)[die[4]]
        cfg = 440*32+width*16
        bits, meta = control(die, pkg)
        # A setting no fit has produced.
        other = bits.copy()
        other[cfg:cfg+13] = f'{0x008b ^ 0x80:013b}'[::-1]
        yield die, pkg, bits, meta, [(other, 'mode')]
        bits, meta = control(die, pkg, second=False)
        yield die, pkg, bits, meta, []
        bits, meta = control(die, pkg, high=True)
        # A combinational cell cannot power up high, and the last bit
        # of a B cell stays erased.
        comb = bits.copy()
        comb[cfg:cfg+13] = f'{0x14bf:013b}'[::-1]
        refused = [(comb, 'storage')]
        if width == 15:
            last = control(die, pkg)[0]
            last[cfg+14] = '0'
            refused.append((last, 'storage'))
        yield die, pkg, bits, meta, refused
        bits, meta = enabled(die, pkg)
        refused = []
        if die[4] == 'B':
            # The two bits after a B enable selector stay erased.
            extra = bits.copy()
            extra[32*(440+15)+72*6+7+5] = '0'
            refused.append((extra, 'global'))
        yield die, pkg, bits, meta, refused
        bits, meta = drained(die, pkg)
        yield die, pkg, bits, meta, []


def images():
    for name, die, pkg in names():
        Path('m7.pof').write_bytes(pof(die, pkg, design(die, pkg)))
        yield name, vectors(die, pkg)
        bits, meta = last_lab(die, pkg)
        Path('m7.pof').write_bytes(pof(die, pkg, bits))
        yield name, meta
        bits, meta = single_product(die, pkg)
        Path('m7.pof').write_bytes(pof(die, pkg, bits))
        yield name, meta
        if (die, pkg) == ('7032S', 'LC44'):
            bits, meta = registered()
            Path('m7.pof').write_bytes(pof(die, pkg, bits))
            yield name, meta
            for _, bits, meta in modes():
                Path('m7.pof').write_bytes(pof(die, pkg, bits))
                yield name, meta
    # Without the enables, the open drain and the high power-up, which
    # some portable exports cannot keep; check() simulates those.
    for die, pkg, bits, meta, _ in fitted():
        if meta.get('portable', True):
            Path('m7.pof').write_bytes(pof(die, pkg, bits))
            yield 'epm'+die.lower()+dict(L='plcc', T='tqfp')[pkg[0]]+pkg[2:], meta


def check(tool):
    def run(data, *args, error=None):
        Path('m7.pof').write_bytes(data)
        p = subprocess.run([tool, '--equations', '--format=graph-json', *args, 'm7.pof'],
                           text=True, capture_output=True, timeout=10)
        if error:
            assert p.returncode == 2 and error in p.stderr and not p.stdout, (name, p.stderr)
            return
        assert not p.returncode, (name, p.stderr)
        return json.loads(p.stdout)

    for name, die, pkg in names():
        bits = design(die, pkg)
        image = pof(die, pkg, bits)
        g = run(image, '--strict')
        assert g == run(image, '-d', name) == run(image, '-d', 'EPM'+die+pkg)
        assert g['device'] == name and not g['storage']
        if DIES[die][0] == 512 and pkg == 'TC144':
            quartus, maxplus, bad = unused512(die, pkg)
            assert run(pof(die, pkg, quartus)) == run(pof(die, pkg, maxplus))
            run(pof(die, pkg, bad), error='pad mode')
        if len(bits) >> 16:
            # the header of Quartus II, and a count that is neither
            assert run(pof(die, pkg, bits, high=0)) == g
            run(pof(die, pkg, bits, high=(len(bits) >> 16)+1), error='does not match')
        assert {p['pin'] for p in g['ports']} == set(vectors(die, pkg)['pins'].values())
        if pkg[0] in 'FUB':
            assert all(p['ball'] for p in g['ports'])
        if pkg == 'BC256':
            # pins past 256: N18 and P18
            assert {p['pin']: p['ball'] for p in g['ports'] if p['pin'] > 256} == \
                {258: 'N18', 278: 'P18'}, g['ports']
        last, meta = last_lab(die, pkg)
        g = run(pof(die, pkg, last))
        assert {p['pin'] for p in g['ports']} == set(meta['pins'].values()), (name, g['ports'])
        direct, meta = single_product(die, pkg)
        g = run(pof(die, pkg, direct))
        assert {p['pin'] for p in g['ports']} == set(meta['pins'].values())
        assert len(g['storage']) == int(DIES[die][0] == 256)
        if (die, pkg) in (('7032S', 'LC44'), ('7032AE', 'LC44'), ('7032B', 'TC44')):
            width = dict(S=13, A=14, B=15)[die[4]]
            for mode in PROBED:
                cell, ext = probed(die, pkg, mode)
                Path('m7.pof').write_bytes(pof(die, pkg, cell))
                p = subprocess.run([tool, '--equations', 'm7.pof'], text=True, capture_output=True, timeout=10)
                assert not p.returncode, (name, hex(mode), p.stderr)
                got = set(re.findall(r'(?m)^LC17\.(\w+)\s+=>', p.stdout))
                assert got == ext, (name, hex(mode), got, ext)
                # bit 7 flipped: a setting no fit has produced
                cfg = 440*32+width*16
                cell[cfg:cfg+13] = f'{mode ^ flip(mode):013b}'[::-1]
                run(pof(die, pkg, cell), error='mode')
            for mode in QUARTUS_SA + QUARTUS_AE + QUARTUS_ALL + QUARTUS_CORPUS + MAXPLUS_CORPUS:
                cell, ext = probed(die, pkg, mode)
                if mode & 0x400:
                    # a combinational cell ties row 2 low and leaves
                    # row 3 erased when it takes them out of the sum
                    if mode & 4:
                        cell[440*16+176:440*16+264] = '0'*88
                    if mode & 8:
                        cell[440*16+264:440*16+352] = '1'*88
                # a direct product leaves the rows it does not use erased:
                # row 4 with a clear and an enable, rows 2 and 4 with an
                # enable alone
                for row in {0x108f: (4,), 0x108b: (2, 4)}.get((mode | 0x1000) & ~0x40, ()):
                    cell[440*16+88*row:440*16+88*row+88] = '1'*88
                Path('m7.pof').write_bytes(pof(die, pkg, cell))
                p = subprocess.run([tool, '--equations', 'm7.pof'], text=True, capture_output=True, timeout=10)
                if not (mode in QUARTUS_ALL + QUARTUS_CORPUS + MAXPLUS_CORPUS or
                        (die[4] != 'B' and mode in QUARTUS_SA) or
                        (die[4] == 'A' and mode in QUARTUS_AE)):
                    # not seen on that family
                    assert p.returncode == 2 and 'mode' in p.stderr, (name, hex(mode), p.stderr)
                    continue
                assert not p.returncode, (name, hex(mode), p.stderr)
                got = set(re.findall(r'(?m)^LC17\.(\w+)\s+=>', p.stdout))
                assert got == ext, (name, hex(mode), got, ext)
                cfg = 440*32+width*16
                cell[cfg:cfg+13] = f'{mode ^ flip(mode):013b}'[::-1]
                run(pof(die, pkg, cell), error='mode')
        if (die, pkg) == ('7032S', 'LC44'):
            # Zeros may pad a text; nothing else may follow its end.
            assert run(pof(die, pkg, bits, b'\0\0\0\0')) == run(image)
            run(pof(die, pkg, bits, b'\0a\0'), error='invalid POF text')
            # A reserved pad on an idle cell must not become an output.
            cfg = 32*440+3*13
            direct[cfg:cfg+13] = f'{0x102f:013b}'[::-1]
            pos = len(direct)-27-6*(32-3)
            direct[pos:pos+6] = '111011'
            direct[-17] = '1'
            assert run(pof(die, pkg, direct)) == g
            direct[-17] = '0'
            run(pof(die, pkg, direct), error='enable')
            reg, meta = registered()
            g = run(pof(die, pkg, reg))
            assert len(g['storage']) == 1 and not g['storage'][0]['initial']
            assert {p['pin'] for p in g['ports']} == set(meta['pins'].values())
            reg[440*3:440*4] = '1'*440
            reg[440*32+13*3:440*32+13*4] = '1111010000011'
            run(pof(die, pkg, reg), error='feedback from inactive cell')
            for mode, cell, meta in modes():
                g = run(pof(die, pkg, cell))
                assert len(g['storage']) == ('registered' in meta), hex(mode)
                assert {p['pin'] for p in g['ports']} == set(meta['pins'].values()), hex(mode)
                # Turning the turbo bit off (bit 11 set) keeps the logic.
                cfg = 440*32+13*16
                cell[cfg:cfg+13] = f'{mode | 0x800:013b}'[::-1]
                assert run(pof(die, pkg, cell)) == g, hex(mode)
                # A neighbouring mode that no fit has produced is refused.
                cfg = 440*32+13*16
                cell[cfg:cfg+13] = f'{mode ^ 0x80:013b}'[::-1]
                run(pof(die, pkg, cell), error='mode')
        run(image, '-d', 'epm9320lc84', error='mismatch')
        if (die, pkg) == ('7032S', 'LC44'):
            for die2, pkg2, ok, meta, refused in fitted():
                g = run(pof(die2, pkg2, ok))
                pins = meta['pins']
                y = next(n for n in pins if n not in meta['inputs'])
                script = ';'.join('set '+' '.join(f'P{pins[n]}={v}' for n, v in zip(meta['inputs'], step))+';step'
                                  for step in meta['steps'])
                out = subprocess.run([tool, '-e', script, 'm7.pof'], capture_output=True, text=True).stdout
                got = [line.split(f'P{pins[y]}=')[1][0] for line in out.splitlines() if 'out:' in line]
                assert got == meta['expect'], (die2, got, meta['expect'])
                assert {p['pin'] for p in g['ports']} == set(meta['pins'].values()), (die2, g['ports'])
                if meta.get('registered'):
                    assert len(g['storage']) == 1, (die2, g['storage'])
                    assert bool(g['storage'][0]['initial']) == (meta['expect'][0] == 'H')
                for bad, msg in refused:
                    run(pof(die2, pkg2, bad), error=msg)
        if pkg != DIES[die][2].split()[0]:
            continue
        n = DIES[die][0]
        kind = die[4]
        width = dict(S=13, A=14, B=15)[kind]
        pia = (440+width)*n
        pad = len(bits)-pad_fields(die)[2]
        cell = ROUTES[n, pkg][3][0]
        # A device bit with no known use (the last 16 hold the user code on
        # S, the last 32 on AE and B).
        for pos, msg in [(-20 if kind == 'S' else -34, 'global'), (440*n+cell*width, 'mode'),
                         (440*cell+176, 'product'), (440*cell+72, 'expander'),
                         (pia, 'PIA'), (pad, 'enable')]:
            mutated = bits.copy()
            mutated[pos] = '0' if mutated[pos] == '1' else '1'
            run(pof(die, pkg, mutated), error=msg)
        if kind == 'S':
            # the user code (A5C3) does not change the logic
            coded = bits.copy()
            coded[-16:] = f'{0xa5c3:016b}'[::-1]
            assert run(pof(die, pkg, coded)) == run(pof(die, pkg, bits))
        else:
            # nor the 32-bit user code of AE and B (12345678 and 0)
            for code in (0x12345678, 0):
                coded = bits.copy()
                coded[-32:] = f'{code:032b}'[::-1]
                assert run(pof(die, pkg, coded)) == run(pof(die, pkg, bits)), (name, hex(code))


if __name__ == '__main__':
    tool = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        prev = os.getcwd()
        try:
            os.chdir(tmp)
            check(tool)
        finally:
            os.chdir(prev)
