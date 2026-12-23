#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Hold p7c335 to its archival image, compiler results and simulation.

The entry has the array and configuration layout of p7c330 with 17082 fuses.
The image audit states every record in which the two differ. The generated
image adds one record to the archival image: the .iockmux view of pin 16,
which programs the fuse that .ckmux reaches there. Fuse digests,
diagnostics and simulation vectors are frozen from the established compiler
interface; a source that both names accept gives the same fuse map and the
same simulation. csim treats the name like p7c330: a state register is
clocked from pin 1, also when its I/O macrocell carries .ckmux, which selects
the clock of the input register.
"""
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import catalog
from devlang.syntax import Error
from defects import fuses

IMAGE = 'b142b2a9856507e280fb754ad4ae14bb83895afba04820e5ef266dbe336755ab'
EXTENSIONS = ['d', 'dq', 'iod', 'oe', 'sr', 'sp', 'iockmux', 'ckmux', 'oemux', 'imux']
ALIASES = [('ap', 'ap'), ('ar', 'ar'), ('ck', 'c'), ('d', 'D'), ('t', 'T'), ('l', 'G'), ('dq', 'R'),
           ('tq', 'R'), ('lq', 'L'), ('oe', 'OE'), ('ar', 'AR'), ('ap', 'AP'), ('sp', 'PR'),
           ('sr', 'RE'), ('ck', 'C'), ('le', 'LH'), ('io', 'PIN'), ('iod', 'R'), ('iol', 'L'),
           ('ioar', 'AR'), ('ioap', 'AP'), ('iosp', 'PR'), ('iosr', 'RE'), ('iock', 'C'), ('int', 'X'),
           ('ckmux', 'C'), ('lemux', 'LH'), ('oemux', 'OE'), ('j', 'J'), ('k', 'K'), ('ce', 'CE'),
           ('reg', 'Q')]
IOCK, IOCKMUX, CKMUX, NOT_CONNECTED = 0x3a, 0x43, 0x2a, 19

PINS = 'pin 1 = clk; pin 4 = a; pin 5 = b; pin 28 = q0; pin 27 = q1; '
CLOCKS = 'pin 1 = clk; pin 2 = ck1; pin 3 = ck2; pin 4 = a; pin 28 = q0; pin 27 = q1; '
# name: (source, fuse digest, accepted by p7c330 as well)
MAPS = {
    'registers': (PINS + 'q0.d = a & b; q1.d = a $ b;',
                  '86b00574a7b0818c7b1f3c42d2cef60d8b982bebde75ab8d061832bb8fdba5c4', True),
    'input_registers': (PINS + 'pin 2 = iclk; pin 6 = c; pin 26 = q2; q0.d = a.dq & b.dq; '
                        'q1.d = !a.dq # b; q2.d = a & !b.dq & c.dq # !a & c;',
                        '0c21830a39c5282b457bd64e8e15ca32c1af90b1e9a7da7561b9d7ad00ea9d62', True),
    'enable_select': (PINS + 'pin 14 = oe; q0.d = a & b; q0.oemux = oe; q1.d = a # b; q1.oemux = oe;',
                      '74f77d45952def3019485cf76b938cf35ec98cf6794ecc9a5294e35ee5cce8e2', True),
    'polarity': ('pin 1 = clk; pin 4 = a; pin 5 = !b; pin 28 = !q0; pin 27 = q1; pin 20 = !q6; '
                 'q0.d = a & b; q1.d = !(a # b); q6.d = a $ b;',
                 '9c6c6877e76f7c0891401f87c176e577dc6d84ce2e6f546e315ba8f6017b0082', True),
    'set_reset': (PINS + 'pin 6 = c; pin 7 = d; q0.d = a & b; q1.d = a # b; q0.sr = c & d; '
                  'q0.sp = !c & !d & a; q1.sr = c & d; q1.sp = !c & !d & a;',
                  '29f22b68538b562072ea4dfaf3b7cd4132a34bc9c68d3b3a8e2178fe2a13d02a', True),
    'set_and_reset': ('pin 1 = clk; pin 4 = a; pin 6 = c; pin 7 = d; pin 28 = q0; pin 27 = q1; '
                      'q0.d = a; q1.d = !a; q0.sr = c; q0.sp = d; q1.sr = c; q1.sp = d;',
                      'cb8909cf9190910a693a2eef2daa2d40e9f9606d915d120098d5862041687ba5', True),
    'mixed_clocks': (PINS + 'pin 2 = clk2; q0.d = a.dq & b; q0.ckmux = clk2; a.ckmux = clk2; '
                     'q1.d = a.dq # b.dq; b.ckmux = clk;',
                     '535c85ccb1beec009c37bf21defd095fde438f3def6995ca8251ea744b1757db', True),
    'feedback': (PINS + 'pin 26 = q2; pin 25 = q3; pinnode 29 = h0; pinnode 30 = h1; '
                 'q0.d = a & !q1; q1.d = q0 $ b; h0.d = q0 & q1; h1.d = h0 # a; q2.d = h0 & !h1; '
                 'q3.d = q2.iod & a;',
                 'be6423b8a77d72e4c40e49b8b6b085a031894da059ffa4bd26cc6333590d90d3', True),
    'counter': ('pin 1 = clk; pin 3 = en; pin 4 = clr; pin 14 = oe; pin [28..25] = [c0..3]; '
                'pin 20 = !tc; c0.d = !clr & (c0 $ en.dq); c1.d = !clr & (c1 $ (en.dq & c0)); '
                'c2.d = !clr & (c2 $ (en.dq & c0 & c1)); c3.d = !clr & (c3 $ (en.dq & c0 & c1 & c2)); '
                'tc.d = c0 & c1 & c2 & c3 & en.dq; [c0..3].oemux = oe; tc.oe = !clr;',
                'd6290e427dd6044d9a6f23419536cc0c59078063dc320aaea665c0337d9e1146', True),
    'io_views': ('pin 1 = clk; pin 4 = a; pin 28 = q0; pin 27 = q1; pin 26 = q2; '
                 'q0.d = a; q1.d = q0.iod & a; q2.d = q0 & !a;',
                 '48dcb864427ec60f5e9035374fe0bc6beeeb6359b905f03891f4abab83c4c3df', True),
    'io_views_swapped': ('pin 1 = clk; pin 4 = a; pin 28 = q0; pin 27 = q1; pin 26 = q2; '
                         'q0.d = a; q1.d = q0 & a; q2.d = q0.iod & !a;',
                         '48dcb864427ec60f5e9035374fe0bc6beeeb6359b905f03891f4abab83c4c3df', True),
    'input_views': (PINS + 'q0.d = a.dq & b; q1.d = a & b.dq;',
                    'd7ff12403d6c8c309d4491a8a63d05cc156822400e01110068a704238056f6e6', True),
    'input_clock_select': (CLOCKS + 'pin 5 = b; q0.d = a.dq; q1.d = b.dq; a.ckmux = ck1; b.ckmux = ck2;',
                           '31746bd409da90f24603bc970f440c2dff515b1ad67150be548d30e38fb6d0f7', True),
    'state_clock': (CLOCKS + 'q0.d = a; q0.ckmux = ck2; q1.d = q0.iod;',
                    'ddaf2915db5e294bcb817bbfbe55fe66d6bd70b5acbf989f2dc35ffb35a29b5a', True),
    'clock_select_pin16': ('pin 1 = clk; pin 2 = ck1; pin 3 = ck2; pin 4 = a; pin 16 = q10; pin 27 = q1; '
                           'q10.d = a; q10.ckmux = ck2; q1.d = q10.iod;',
                           '798e24737028f9fd9a2d048728c859757d86b5a239eefe664ecbac8b519433bc', True),
    'io_clock_select': (PINS + 'pin 2 = clk2; q0.d = a & b; q0.iockmux = clk2; q1.d = q0.iod & a;',
                        '1f694f2bc4ad066f85613cf3601816743eb49b6b1b2b46da88d31fb5a82665f2', False),
    'io_clock_pin3': (CLOCKS + 'q0.d = a; q0.iockmux = ck2; q1.d = q0.iod;',
                      'ddaf2915db5e294bcb817bbfbe55fe66d6bd70b5acbf989f2dc35ffb35a29b5a', False),
    # Pin 16 has its .iockmux view only in the generated image. Pin 2 is the
    # default input clock; pin 3 programs the select fuse.
    'io_clock_pin16': (PINS + 'pin 2 = clk2; pin 16 = q10; q0.d = a & b; q0.iockmux = clk2; '
                       'q10.d = a # b; q10.iockmux = clk2; q1.d = q0.iod & q10.iod;',
                       '1e9038daacfe86ed644af1e1c2956145c2968cab8beaa96501e3cc48209a6b86', False),
    'io_clock_select_pin16': ('pin 1 = clk; pin 2 = ck1; pin 3 = ck2; pin 4 = a; pin 16 = q10; '
                              'pin 27 = q1; q10.d = a; q10.iockmux = ck2; q1.d = q10.iod;',
                              '798e24737028f9fd9a2d048728c859757d86b5a239eefe664ecbac8b519433bc', False),
}

# name: (source, diagnostics); a refused design leaves no fuse file
REFUSED = {
    'enable_terms': (PINS + 'pin 6 = c; pin 15 = q11; q0.d = a; q0.oe = b & c; q1.d = a # b; '
                     'q1.oe = !c; q11.d = a & !b; q11.oe = a # c;',
                     ['[0006cc] excessive number of product terms:  q11.oe']),
    'buried_input': (PINS + 'pin 26 = q2; pinnode 33 = s0; pinnode 34 = s1; pinnode 45 = m0; '
                     's0.d = a & b; s1.d = s0 $ a; q2.d = s0 & s1 & m0; m0.imux = q0;',
                     ['[0008cc] pin can not be used as input:  q0']),
    'combinational': (PINS + 'q0 = a & b; q1 = a # b;',
                      ['[0013cb] pin/node 28 invalid output extension or usage:  q0',
                       '[0010cb] pin/node 27 invalid output:  q1']),
    'iock_pin16': (PINS + 'pin 2 = clk2; pin 16 = q10; q0.d = a & b; q0.iock = clk2; '
                   'q10.d = a # b; q10.iock = clk2; q1.d = q0.iod & q10.iod;',
                   ['[0011cb] unknown extension:  q0.iock',
                    '[0012cb] pin/node 28 invalid usage:  q0.iock']),
    'iock': (PINS + 'pin 2 = clk2; q0.d = a & b; q0.iock = clk2; q1.d = q0.iod & a;',
             ['[0011cb] unknown extension:  q0.iock',
              '[0012cb] pin/node 28 invalid usage:  q0.iock']),
}

# name: (signal order, number of inputs, vectors with the simulated outputs)
SIMULATIONS = {
    'input_registers': ('clk, iclk, a, b, c, q0, q1, q2', 5,
                        ['00000HHH', '0C111HHH', 'C0111HXX', '0C010HXX', 'C0010LHX', 'C0101LHX',
                         '0C101LHX', 'C0101LXX']),
    'enable_select': ('clk, a, b, oe, q0, q1', 4,
                      ['0000HH', 'C110HH', 'C100LH', '0101ZZ', 'C001ZZ', 'C010LH']),
    'set_reset': ('clk, a, b, c, d, q0, q1', 5,
                  ['00000HH', 'C1101HH', 'C0001LL', 'C1000LL', 'C0011HH', 'C1111HH', 'C0110LH']),
    'set_and_reset': ('clk, a, c, d, q0, q1', 4,
                      ['0000HH', 'C100HL', 'C000LH', 'C110HH', 'C001LL', 'C111LL', 'C011LL', 'C000LH']),
    'counter': ('clk, en, clr, oe, c0, c1, c2, c3, tc', 4,
                ['0010HHHHZ', 'C010LLLLZ', 'C100LLLLL', 'C100LLLLL', 'C100LLLLL', 'C000LLLLL',
                 'C101ZZZZL', 'C110LLLLZ']),
    'input_clock_select': ('clk, ck1, ck2, a, b, q0, q1', 5,
                           ['00000HH', 'C0000LL', '0CC11LL', 'C0011HH', '00C00HH', 'C0000HL',
                            '0C000HL', 'C0000LL']),
    'io_clock_select': ('clk, clk2, a, b, q0, q1', 4,
                        ['0000HH', 'C011HL', '0C11HL', 'C011HL', 'C010LL', '0C10LL', 'C010LL']),
    'io_clock_pin3': ('clk, ck1, ck2, a, q0, q1', 4,
                      ['0000HH', 'C001HL', 'C001HL', '0C01HL', 'C001HL', '00C1HL', 'C000LL',
                       '0C00LL', 'C000LL']),
    'io_clock_select_pin16': ('clk, ck1, ck2, a, q10, q1', 4,
                              ['0000HH', 'C001HL', 'C001HL', '0C01HL', 'C001HL', '00C1HL', 'C000LL',
                               '0C00LL', 'C000LL']),
    # The three sources below put .ckmux on an I/O macrocell. Its state
    # register follows the data at every pulse of pin 1, as for p7c330.
    'clock_select_pin16': ('clk, ck1, ck2, a, q10, q1', 4,
                           ['0000HH', 'C001HL', 'C001HL', '0C01HL', 'C001HL', '00C1HL', 'C000LL',
                            '0C00LL', 'C000LL']),
    'state_clock': ('clk, ck1, ck2, a, q0, q1', 4,
                    ['0000HH', 'C000LL', 'C001HL', '00C0HL', '00C1HL', '0C00HL', 'C000LL', 'CCC0LL']),
    'mixed_clocks': ('clk, clk2, a, b, q0, q1', 4,
                     ['0000HH', '0C11HH', 'C011XH', '0C01XH', 'C001LL', 'C000LL', '0C10LL', 'CC10XH',
                      'C011XH']),
}


def text(record, width):
    return bytes(record[:width]).split(b'\0')[0].decode('ascii')


def check_image(image, peer, archival):
    """State p7c335 as p7c330 with its recorded differences, record by record."""
    assert hashlib.sha256(archival).hexdigest() == IMAGE
    mine, base = catalog.records(image), catalog.records(peer)
    expected = [[bytes(r) for r in section] for section in base]
    expected[3][0] = bytes([1]) + expected[3][0][1:]              # compiler revision 1, not 5
    names = [text(r, 20) for r in expected[4]]
    assert names == ['d', 'dq', 'iod', 'oe', 'sr', 'sp', 'ckmux', 'oemux', 'imux', 'iock']
    assert [text(r, 20) for r in mine[4]] == EXTENSIONS
    by_name = {text(r, 20): bytes(r) for r in mine[4]}
    expected[4] = [by_name['iockmux'] if n == 'iockmux' else expected[4][names.index(n)]
                   for n in EXTENSIONS]
    assert by_name['iockmux'] == b'iockmux'.ljust(20, b'\0') + bytes([IOCKMUX])
    assert not base[5] and [(text(r, 20), text(r[20:], 20)) for r in mine[5]] == ALIASES
    expected[5] = [bytes(r) for r in mine[5]]
    empty_pin = bytes(5) + bytes([NOT_CONNECTED]) + bytes(len(expected[6][0]) - 6)
    expected[6] = [empty_pin] + expected[6]
    nodes = []
    for row in expected[7]:
        array, pin = int.from_bytes(row[0:2], 'little'), int.from_bytes(row[2:4], 'little')
        if (array, row[4]) == (5, 0) and pin in (27, 34):          # pin 27: no combinational views
            continue
        if row[4] == IOCK:
            row = row[:4] + bytes([IOCKMUX]) + row[5:]
        nodes.append(row)
    expected[7] = [bytes(len(nodes[0]))] + nodes
    assert len(expected[6]) == 86 and len(expected[7]) == 259 and len(base[7]) == 260
    generated = [[bytes(r) for r in section] for section in mine]
    assert generated == expected
    # The archival image lacks exactly one of these records: the .iockmux view
    # of pin 16, which precedes the cell's .ckmux view and equals it apart
    # from the function.
    added = [n for n, row in enumerate(generated[7])
             if (int.from_bytes(row[2:4], 'little'), row[4]) == (16, IOCKMUX)]
    assert len(added) == 1
    view, select = generated[7][added[0]], generated[7][added[0] + 1]
    assert select[4] == CKMUX and view[:4] + view[5:] == select[:4] + select[5:]
    del generated[7][added[0]]
    assert generated == [[bytes(r) for r in section] for section in catalog.records(archival)]
    return sum(map(len, mine))


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    installed = {e['name']: e for e in catalog.entries(library.read_bytes())}
    archival = {e['name']: e for e in catalog.entries(
        devcompile.compile_directory(ROOT / 'devices', ['p7c335'], hardware=False))}
    records = check_image(installed['p7c335']['image'], installed['p7c330']['image'],
                          archival['p7c335']['image'])
    # The archival image supplies the metadata of the added record under
    # this name only; elsewhere a record without an archival peer is refused.
    images = installed['p7c335']['image'], archival['p7c335']['image']
    assert catalog.preserve_compatibility(*images, 'p7c335') == images[0]
    for name in ('p7c330', None):
        try:
            catalog.preserve_compatibility(*images, name)
        except Error as error:
            assert 'no catalog legacy width for node (43, 16, 67)' in str(error), error
        else:
            raise AssertionError(name)
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    suffix = '.exe' if os.name == 'nt' else ''
    maps = refusals = simulations = 0
    selected = {}
    with tempfile.TemporaryDirectory(prefix='devp7c335-') as temp:
        root = Path(temp)

        def compile_source(label, device, source, flags, vectors=None):
            work = root / f'{label}-{device}'
            work.mkdir()
            head = ('Name test;\nPartno X;\nDate 01/01/00;\nRevision 01;\nDesigner X;\n'
                    f'Company X;\nAssembly X;\nLocation X;\nDevice {device};\n')
            (work / 'test.pld').write_text(head + source.replace('; ', ';\n') + '\n')
            if vectors:
                order, inputs, rows = vectors
                stimulus = [r[:inputs] + '*' * (len(r) - inputs) for r in rows]
                (work / 'test.si').write_text(head + f'ORDER: {order};\nVECTORS:\n' +
                                              '\n'.join(stimulus) + '\n')
            result = subprocess.run([str(bindir / ('cupl' + suffix)), flags, 'test.pld'], cwd=work,
                                    env=env, capture_output=True, text=True, timeout=60)
            output = result.stdout + result.stderr
            diagnostics = [line.strip() for line in output.splitlines()
                           if re.search(r'\[\d{4}\w\w\]', line) and '[0016cb]' not in line]
            return work, result.returncode, diagnostics, output

        def digest(work):
            return hashlib.sha256(bytes(fuses(work / 'test.jed'))).hexdigest()

        for name, (source, expected, both) in MAPS.items():
            for device in ('p7c335', 'p7c330'):
                work, code, diagnostics, output = compile_source(name, device, source, '-jam1')
                if device == 'p7c330' and not both:
                    assert code == 1 and any(re.fullmatch(r'\[0011cb\] unknown extension:  q1?0\.iockmux', d)
                                             for d in diagnostics), (name, diagnostics)
                    assert not (work / 'test.jed').exists(), name
                    continue
                assert code == 0 and not diagnostics, (name, device, output)
                bits = fuses(work / 'test.jed')
                assert len(bits) == 17082 and digest(work) == expected, (name, device)
                assert (work / 'test.abs').is_file()
                selected[name, device] = bits
                maps += 1
        # .iockmux and .ckmux program the clock-select fuse of their macrocell
        # when they name pin 3; p7c330 reaches the fuse with .ckmux only.
        for device in ('p7c335', 'p7c330'):
            assert [selected[n, device][17030] for n in ('registers', 'state_clock')] == [0, 1]
            assert [selected[n, device][17065] for n in ('registers', 'clock_select_pin16')] == [0, 1]
        assert selected['io_clock_pin3', 'p7c335'][17030] == 1
        assert [selected[n, 'p7c335'][17065] for n in ('io_clock_pin16', 'io_clock_select_pin16')] == [0, 1]
        assert selected['io_clock_select_pin16', 'p7c335'] == selected['clock_select_pin16', 'p7c330']
        # On pin 16 .iockmux gives the map that .ckmux gives there.
        for name in ('io_clock_pin16', 'io_clock_select_pin16'):
            source = MAPS[name][0]
            assert source.count('q10.iockmux') == 1
            work, code, diagnostics, output = compile_source(
                name + '-ckmux', 'p7c335', source.replace('q10.iockmux', 'q10.ckmux'), '-jam1')
            assert code == 0 and not diagnostics, (name, output)
            assert fuses(work / 'test.jed') == selected[name, 'p7c335'], name
            maps += 1
        for name, (source, expected) in REFUSED.items():
            work, code, diagnostics, output = compile_source(name, 'p7c335', source, '-jam1')
            assert code == 1 and diagnostics == expected, (name, output)
            assert not (work / 'test.jed').exists() and not (work / 'test.abs').exists(), name
            refusals += 1
        for name, vectors in SIMULATIONS.items():
            source, _, both = MAPS[name]
            for device in ('p7c335', 'p7c330') if both else ('p7c335',):
                work, code, diagnostics, output = compile_source(
                    'sim-' + name, device, source, '-jasm1', vectors)
                assert code == 0 and not diagnostics, (name, device, output)
                listing = (work / 'test.so').read_text(encoding='latin1')
                assert re.findall(r'^\d{4}: (\S+)$', listing, re.M) == vectors[2], (name, device, listing)
                simulations += 1
    print(f'PASS: p7c335 image of {records} records audited against p7c330 and its archival image, '
          f'{maps} complete maps, '
          f'{refusals} refusals with their diagnostics, {simulations} simulations')


if __name__ == '__main__':
    main()
