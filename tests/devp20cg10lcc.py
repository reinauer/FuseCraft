#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Hold p20cg10lcc to the PEEL20CG10 map under the 28-pin PLCC numbering.

The entry is p20cg10 in the PLCC package: pins 1, 8, 15 and 22 are not
connected and the 24 signals follow in DIP order. The image audit states
every record in which the generated images of the two names differ. Each
source below is written once with DIP pin numbers; the PLCC numbers come
from the package map. Both names must give the same fuse map, the archival
image gives it for the DIP numbers only, and simulations agree vector by
vector and pin by pin.
"""
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import catalog
from defects import fuses

# The PLCC pin of each DIP pin. The pin configuration of the ICT PEEL20CG10
# data sheet gives the function of every PLCC pin: I/CLK on 2, inputs on 3-7,
# 9-13 and 16, ground 14, I/O on 17-21 and 23-27, supply 28. Within a group
# the signals keep their DIP order.
PLCC = [2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14, 16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]
UNCONNECTED = [1, 8, 15, 22]
INPUTS = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 13]
CELLS = [23, 22, 21, 20, 19, 18, 17, 16, 15, 14]
# Array columns in pairs, true then complement, in this pin order.
COLUMNS = [1, 23, 2, 22, 3, 21, 4, 20, 5, 19, 6, 18, 7, 17, 8, 16, 9, 15, 10, 14, 11, 13]
WIDTH, FUSES, CONFIG = 44, 4088, 4048
IMAGE = 'f872a24c016079765ab9b53bdbe9e018dba28a739b0482d92f1a5584d8dfbede'
NOT_CONNECTED, PLOT_SET = 19, 14


def pins(names, numbers, low=()):
    return ''.join(f'pin {{{n}}} = {"!" if name in low else ""}{name}; '
                   for name, n in zip(names, numbers))


Q = [f'q{i}' for i in range(10)]
Y = [f'y{i}' for i in range(10)]
I = [f'i{n}' for n in INPUTS]
CLOCKED = pins(['clk', 'a', 'b', 'en', 'rst', 'pre'], [1, 2, 3, 4, 5, 6])
# name: (source with DIP pin numbers in braces, fuse digest)
MAPS = {
    'registers': (CLOCKED + pins(Q, CELLS, low=Q[1::2]) +
                  ''.join(f'{q}.d = {("a & !b", "!a # b", "a $ b")[i % 3]}; {q}.oe = en; '
                          f'{q}.ar = rst; {q}.sp = pre; ' for i, q in enumerate(Q)),
                  'c78a242b49c4eb14f8ad918598419fa10a3bbd1d8893bb0a9dbe43f926ea4309'),
    'combinational': (pins(I, INPUTS) + pins(Y, CELLS) +
                      'y0 = i1 & i2; y1 = i3 # i4; y2 = !i5 & i6; y3 = i7 $ i8; y4 = i9 & !i10; '
                      'y5 = i11 # i13; y6 = i1 & i13; y7 = !i2 & !i11; y8 = i3 & i5 & i7 & i9; '
                      'y9 = i4 # i6 # i8 # i10; y0.oe = i13; y5.oe = i1 & i2; y9.oe = !i11;',
                      '750abca20f0753f4d0e87e4a3c5cc6e40e11424e4d61ee7e5946a53d2ffddb5c'),
    'feedback': (pins(['clk', 'a', 'b'], [1, 2, 3]) +
                 pins(['q0', 'q1', 'q2', 'c0', 'c1', 'y0', 'y1', 'y2', 'y3', 'y4'], CELLS) +
                 'q0.d = a; q1.d = b; q2.d = a & b; c0 = a # b; c1 = a & !b; y0 = q0 & b; '
                 'y1 = q1.io & a; y2 = q2.dfb # a; y3 = c0 & b; y4 = c1.int # b;',
                 '69e48f75f27a4ee608384d0274d92b7b25e4b36872129d37f462cf40e3213e0b'),
    'io_inputs': (pins(['x0', 'x1', 'x2', 'x3', 'x4', 's'], [14, 15, 16, 17, 18, 13]) +
                  pins(['z0', 'z1', 'z2', 'z3', 'z4'], [19, 20, 21, 22, 23]) +
                  'z0 = x0 $ x1 $ x2 $ x3; z1 = x4 & s # x0 & !s; z2 = !(x0 # x1); '
                  'z3 = x2 & x3 & x4; z4 = x0 & !x1 # !x0 & x1 # x2 & s;',
                  '84834421337057df5acce88355ee979e23e90a3bccbcccdee36b19ef08087ee0'),
    'counter': (pins(['clk', 'en', 'clr', 'oe'], [1, 2, 3, 4]) +
                pins(['c0', 'c1', 'c2', 'c3', 'tc'], [23, 22, 21, 20, 14], low=['tc']) +
                'c0.d = c0 $ en; c1.d = c1 $ (en & c0); c2.d = c2 $ (en & c0 & c1); '
                'c3.d = c3 $ (en & c0 & c1 & c2); tc = c0 & c1 & c2 & c3 & en; ' +
                ''.join(f'c{i}.ar = clr; c{i}.oe = oe; ' for i in range(4)),
                'd16de47abbdf8234851829bc17245cae7b9ce4bcaee5b375d3e4649ee438aa8b'),
    'polarity': (pins(['clk', 'a', 'b', 'c', 'd'], [1, 7, 8, 9, 10], low=['a', 'c']) +
                 pins(['r0', 'r1', 'k0', 'k1'], [17, 16, 15, 14], low=['r0', 'k0']) +
                 'r0.d = a & b; r1.d = !(c # d); k0 = a $ c; k1 = !(b & d); r0.ar = d; r1.ar = d; '
                 'r0.sp = c & b; r1.sp = c & b;',
                 '5e81ad008c0334fa6df7ebe6cf06a037c10b7af28e150f4ef2288b8d85706a3b'),
    'enables': (pins(['clk', 'a', 'b', 'c', 'd', 'e'], [1, 2, 3, 4, 5, 6]) +
                pins(['q0', 'y1', 'y2', 'q3'], [23, 22, 21, 20]) +
                'q0.d = a; q0.oe = b & c; y1 = a # b; y1.oe = !d; y2 = c & d; y2.oe = q0 & e; '
                'q3.d = !a; q3.oe = d & !e;',
                'cd1966d111c9107c77de040a53608e0c9e4e92dd4eb87e947aaf880ae67e8bac'),
    'product_terms': (pins(['clk', 'a', 'b', 'c', 'd'], [1, 2, 3, 4, 5]) +
                      pins(['p', 'n'], [19, 18], low=['n']) +
                      'p.d = a $ b $ c $ d; n = a & b # c & d # a & !c # !b & d;',
                      '8a5266b5b8a8cb0327bc19d822b4d3d7ecb51cb9795352296842ab163ef10380'),
}

# name: (signal order, number of inputs, vectors with the simulated outputs)
SIMULATIONS = {
    'registers': ('clk, a, b, en, rst, pre, ' + ', '.join(Q), 6,
                 ['000110LLLLLLLLLL', '010100LLLLLLLLLL', 'C10100HLHHLHHLHH', 'C01100LHHLHHLHHL',
                  'C11100LHLLHLLHLL', 'C10000ZZZZZZZZZZ', 'C00101HHHHHHHHHH', '000110LLLLLLLLLL']),
    'combinational': (', '.join(I + Y), 12,
                      ['000000000000ZLLLLZLHLL', '110000000001HLLLLHHLLL',
                       '110000000000ZLLLLLLLLL', '001010101000ZHLHHZLHHL',
                       '000101010100ZHHHLZLHLH', '101010010011LHLHLZHLLZ',
                       '011001100110ZHHHLZLLLZ', '111111111111HHLLLHHLHZ',
                       '000000000010ZLLLLZLLLZ', '010110001101LHLLLZLLLH']),
    'feedback': ('clk, a, b, q0, q1, q2, c0, c1, y0, y1, y2, y3, y4', 3,
                ['000LLLLLLLLLL', 'C10HLLHHLLHLH', 'C01LHLHLLLLHH', 'C11HHHHLHHHHH',
                 '010HHHHHLHHLH', '001HHHHLHLHHH', 'C00LLLLLLLLLL', '011LLLHLLLHHH']),
    'io_inputs': ('x0, x1, x2, x3, x4, s, z0, z1, z2, z3, z4', 6,
                 ['000000LLHLL', '100000HHLLH', '110000LHLLL', '111000HHLLL', '111100LHLLL',
                  '000011LHHLL', '100010HHLLH', '011011LHLLH']),
    'counter': ('clk, en, clr, oe, c0, c1, c2, c3, tc', 4,
               ['0010ZZZZL', 'C101HLLLL', 'C101LHLLL', 'C101HHLLL', 'C100ZZZZL', 'C001LLHLL',
                'C011LLLLL', 'C101HLLLL']),
    'enables': ('clk, a, b, c, d, e, q0, y1, y2, q3', 6,
               ['000000ZLZZ', 'C11100HHZZ', 'C00010ZZZH', '001101LHZZ', 'C10011ZZLZ',
                'C01100LHZZ']),
}


def numbered(source, plcc):
    return re.sub(r'\{(\d+)\}', lambda m: str(PLCC[int(m[1]) - 1] if plcc else int(m[1])), source)


def check_image(image, peer):
    """State p20cg10lcc as p20cg10 with its package differences, record by record."""
    assert hashlib.sha256(image).hexdigest() == IMAGE
    mine, base = catalog.records(image), catalog.records(peer)
    expected = [[bytearray(r) for r in section] for section in base]
    header = expected[3][0]
    assert (header[2], header[3], header[8], header[11]) == (12, 24, 24, 0)
    assert struct.unpack_from('<H', header, 41)[0] == 25
    header[2], header[3], header[8], header[11] = PLCC[11], PLCC[23], 28, 4
    struct.pack_into('<H', header, 41, 29)                        # input-line slots: pins + 1
    moved = 0
    for section in (6, 7, 10):                                    # pins, nodes and connections
        for row in expected[section]:
            pin = struct.unpack_from('<H', row, 2)[0]
            if pin:                                               # the two shared arrays have none
                struct.pack_into('<H', row, 2, PLCC[pin - 1])
                moved += 1
    assert moved == 64 + 90 + 81
    for line, pin in enumerate(UNCONNECTED, 25):
        row = bytearray(16)
        struct.pack_into('<HH', row, 0, line, pin)
        row[5] = NOT_CONNECTED
        expected[6].append(row)
    labels = [row for row in expected[8]
              if row[9] == PLOT_SET and struct.unpack_from('<I', row, 11)[0] == 2]
    assert [struct.unpack_from('<I', row, 15)[0] for row in labels] == CELLS
    for row in labels:                                            # "Pin #" of the fuse plot
        struct.pack_into('<I', row, 15, PLCC[struct.unpack_from('<I', row, 15)[0] - 1])
    assert mine == expected
    return sum(map(len, mine))


def check_archival(archival, peer):
    """The archival entry is the DIP entry apart from its drawing style."""
    old, dip = catalog.records(archival), catalog.records(peer)
    assert (old[3][0][2], old[3][0][3], old[3][0][8], old[3][0][11]) == (12, 24, 24, 4)
    assert dip[3][0][11] == 0
    old[3][0][11] = 0
    assert old == dip
    assert sorted({struct.unpack_from('<H', row, 2)[0] for row in old[6]}) == list(range(1, 25))


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    installed = {e['name']: e for e in catalog.entries(library.read_bytes())}
    archival = {e['name']: e for e in catalog.entries(devcompile.compile_directory(
        ROOT / 'devices', ['p20cg10', 'p20cg10lcc'], hardware=False))}
    records = check_image(installed['p20cg10lcc']['image'], installed['p20cg10']['image'])
    check_archival(archival['p20cg10lcc']['image'], archival['p20cg10']['image'])
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    suffix = '.exe' if os.name == 'nt' else ''
    maps = walked = refusals = simulations = 0
    with tempfile.TemporaryDirectory(prefix='devp20cg10lcc-') as temp:
        root = Path(temp)
        archive = root / 'archive.dl'
        archive.write_bytes(catalog.pack_library([archival['p20cg10lcc']]))

        def compile_source(label, device, source, flags='-jam1', vectors=None, lib=None):
            work = root / label
            work.mkdir()
            head = ('Name test;\nPartno X;\nDate 01/01/00;\nRevision 01;\nDesigner X;\n'
                    f'Company X;\nAssembly X;\nLocation X;\nDevice {device};\n')
            (work / 'test.pld').write_text(head + source.replace('; ', ';\n') + '\n')
            if vectors:
                order, rows = vectors
                (work / 'test.si').write_text(head + f'ORDER: {order};\nVECTORS:\n' +
                                              '\n'.join(rows) + '\n')
            args = [flags] + (['-u', str(lib)] if lib else []) + ['test.pld']
            result = subprocess.run([str(bindir / ('cupl' + suffix)), *args], cwd=work,
                                    env=env, capture_output=True, text=True, timeout=60)
            output = result.stdout + result.stderr
            diagnostics = [line.strip() for line in output.splitlines()
                           if re.search(r'\[\d{4}\w\w\]', line) and '[0016cb]' not in line]
            return work, result.returncode, diagnostics, output

        def three_maps(label, source):
            """PLCC numbers, DIP numbers and the archival image with DIP numbers."""
            result = []
            for tag, device, plcc, lib in (('plcc', 'p20cg10lcc', True, None),
                                           ('dip', 'p20cg10', False, None),
                                           ('archival', 'p20cg10lcc', False, archive)):
                work, code, diagnostics, output = compile_source(
                    f'{label}-{tag}', device, numbered(source, plcc), lib=lib)
                assert code == 0 and not diagnostics, (label, tag, output)
                text = (work / 'test.jed').read_text(encoding='latin1')
                assert f'*QP{28 if tag == "plcc" else 24}' in text, (label, tag)
                bits = fuses(work / 'test.jed')
                assert len(bits) == FUSES, (label, tag)
                result.append(bits)
            assert result[0] == result[1] == result[2], label
            return result[0]

        for name, (source, expected) in MAPS.items():
            bits = three_maps(name, source)
            assert hashlib.sha256(bytes(bits)).hexdigest() == expected, name
            maps += 1

        # Every signal pin as an input and every macrocell as an output. The
        # whole map follows from the array coordinates: the enable term of
        # the output is left on, its first product holds the one input, the
        # macrocell bypasses its register and nothing else is programmed.
        def placed(signal, output, low):
            expected = [0] * FUSES
            first = 2 + 9 * CELLS.index(output)
            expected[(first - 1) * WIDTH:first * WIDTH] = [1] * WIDTH
            expected[first * WIDTH:(first + 1) * WIDTH] = [1] * WIDTH
            expected[first * WIDTH + 2 * COLUMNS.index(signal)] = 0
            for cell, polarity in [(output, int(not low))] + [(signal, 0)] * (signal in CELLS):
                config = CONFIG + 4 * CELLS.index(cell)
                expected[config:config + 2] = [polarity, 1]
            return expected

        for signal in INPUTS + CELLS:
            output = 22 if signal == 23 else 23
            bits = three_maps(f'input-{signal}',
                              f'pin {{{signal}}} = a; pin {{{output}}} = y; y = a;')
            assert bits == placed(signal, output, False), signal
            walked += 1
        for output in CELLS:
            bits = three_maps(f'output-{output}', f'pin {{2}} = a; pin {{{output}}} = !y; y = a;')
            assert bits == placed(2, output, True), output
            walked += 1

        # The unconnected pins take no signal. The archival image has no pin
        # above 24, so it cannot take a design with PLCC numbers.
        for pin in UNCONNECTED:
            for label, source in (('input', f'pin {pin} = a; pin 27 = y; y = a;'),
                                  ('output', f'pin 3 = a; pin {pin} = y; y = a;')):
                work, code, diagnostics, output = compile_source(
                    f'refused-{label}-{pin}', 'p20cg10lcc', source)
                expected = ('[0014cb] invalid input:  a' if label == 'input' else
                            f'[0010cb] pin/node {pin} invalid output:  y')
                assert code == 1 and diagnostics == [expected], (pin, label, output)
                assert not (work / 'test.jed').exists() and not (work / 'test.abs').exists()
                refusals += 1
        # The refusal names the input, also when it is complemented or its
        # name is longer than two characters.
        for label, source, name in (
                ('negated', 'pin 1 = a; pin 3 = b; pin 27 = y; y = !a & b;', 'a'),
                ('long', 'pin 8 = abcdef; pin 3 = b; pin 27 = y; y = b & abcdef;', 'abcdef')):
            work, code, diagnostics, output = compile_source(f'refused-{label}', 'p20cg10lcc', source)
            assert code == 1 and diagnostics == [f'[0014cb] invalid input:  {name}'], (label, output)
            refusals += 1
        for pin in (25, 26, 27, 28):
            work, code, diagnostics, output = compile_source(
                f'refused-archival-{pin}', 'p20cg10lcc', f'pin 3 = a; pin {pin} = y; y = a;',
                lib=archive)
            assert code == 1 and diagnostics == [
                f'[0012cb] pin/node {pin} invalid usage:  y'], (pin, output)
            assert not (work / 'test.jed').exists()
            refusals += 1

        signals = [p for p in range(1, 29) if p not in UNCONNECTED]
        simulated = set()
        for name, (order, inputs, expected) in SIMULATIONS.items():
            source = MAPS[name][0]
            simulated.update(int(n) for n in re.findall(r'\{(\d+)\}', source))
            stimulus = [r[:inputs] + '*' * (len(r) - inputs) for r in expected]
            listings, tests = [], []
            for device, plcc in (('p20cg10lcc', True), ('p20cg10', False)):
                work, code, diagnostics, output = compile_source(
                    f'sim-{name}-{device}', device, numbered(source, plcc), '-jasm1',
                    (order, stimulus))
                assert code == 0 and not diagnostics, (name, device, output)
                listing = (work / 'test.so').read_text(encoding='latin1')
                listings.append(re.findall(r'^\d{4}: (\S+)$', listing, re.M))
                text = (work / 'test.jed').read_text(encoding='latin1')
                tests.append(re.findall(r'^\*?V\d{4} (\S+)', text, re.M))
            assert listings[0] == listings[1] == expected, (name, listings)
            # JEDEC test vectors are per package pin: the PLCC vector is the
            # DIP vector with N on each unconnected pin.
            assert len(tests[0]) == len(tests[1]) == len(expected), name
            for plcc, dip in zip(*tests):
                assert len(plcc) == 28 and len(dip) == 24, name
                assert all(plcc[p - 1] == 'N' for p in UNCONNECTED), (name, plcc)
                assert ''.join(plcc[p - 1] for p in signals) == dip, (name, plcc, dip)
            simulations += 1
        assert simulated == set(INPUTS + CELLS)                   # every signal pin
    print(f'PASS: p20cg10lcc image of {records} records audited against p20cg10, '
          f'{maps} designs and {walked} pin placements with equal maps under three numberings, '
          f'{refusals} refusals, {simulations} simulations equal pin for pin')


if __name__ == '__main__':
    main()
