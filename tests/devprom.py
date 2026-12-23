#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit generic PROM lowering against independent memory truth tables."""
import itertools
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
from devlang import binary, catalog, model, syntax
from devlang.compare import images

# Bit-zero-first package buses, written independently of the lowering.
MAPS = {
    'ra5p16': ([1,2,3,4,5], [7,8,9,10,11,13,14,15,16,17,18,19,20,21,22,23], [6]),
    'ra6p16': ([1,2,3,4,5,6], [7,8,9,10,11,13,14,15,16,17,18,19,20,21,22,23], []),
    'ra5p8': ([10,11,12,13,14], [1,2,3,4,5,6,7,9], [15]),
    'ra8p4': ([5,6,7,4,3,2,1,15], [12,11,10,9], [13,14]),
    'ra8p8': ([1,2,3,4,5,17,18,19], [6,7,8,9,11,12,13,14], [15,16]),
    'ra9p4': ([5,6,7,4,3,2,1,15,14], [12,11,10,9], [13]),
    'ra9p8': ([1,2,3,4,5,16,17,18,19], [6,7,8,9,11,12,13,14], [15]),
    'ra10p4': ([5,6,7,4,3,2,1,17,16,15], [14,13,12,11], [8,10]),
    'ra10p8': ([8,7,6,5,4,3,2,1,23,22], [9,10,11,13,14,15,16,17], [18,19,20,21]),
    'ra11p4': ([5,6,7,4,3,2,1,17,16,15,8], [14,13,12,11], [10]),
    'ra11p8': ([8,7,6,5,4,3,2,1,23,22,21], [9,10,11,13,14,15,16,17], [18,19,20]),
    'ra12p4': ([9,8,7,6,5,4,3,2,1,19,18,17], [14,13,12,11], [15,16]),
    'ra12p8': ([8,7,6,5,4,3,2,1,23,22,21,19], [9,10,11,13,14,15,16,17], [18,20]),
    'ra13p8': ([8,7,6,5,4,3,2,1,23,22,21,19,18], [9,10,11,13,14,15,16,17], [20]),
    # JEDEC 27C64/27C128/27C256 pinouts, A0 first (DIP28 and PLCC32).
    '27c64dip': ([10,9,8,7,6,5,4,3,25,24,21,23,2], [11,12,13,15,16,17,18,19], []),
    '27c128dip': ([10,9,8,7,6,5,4,3,25,24,21,23,2,26], [11,12,13,15,16,17,18,19], []),
    '27c256dip': ([10,9,8,7,6,5,4,3,25,24,21,23,2,26,27], [11,12,13,15,16,17,18,19], []),
    '27c64plcc': ([11,10,9,8,7,6,5,4,29,28,24,27,3], [13,14,15,18,19,20,21,22], []),
    '27c128plcc': ([11,10,9,8,7,6,5,4,29,28,24,27,3,30], [13,14,15,18,19,20,21,22], []),
    '27c256plcc': ([11,10,9,8,7,6,5,4,29,28,24,27,3,30,31], [13,14,15,18,19,20,21,22], []),
}
# EPROM chip/output enables (CE, OE) and unconnected VPP, PGM and NC pins.
CONTROLS = {'27c64dip': [20, 22], '27c128dip': [20, 22], '27c256dip': [20, 22],
            '27c64plcc': [23, 25], '27c128plcc': [23, 25], '27c256plcc': [23, 25]}
UNCONNECTED = {'27c64dip': [1, 26, 27], '27c128dip': [1, 27], '27c256dip': [1],
               '27c64plcc': [1, 2, 12, 17, 26, 30, 31], '27c128plcc': [1, 2, 12, 17, 26, 31],
               '27c256plcc': [1, 2, 12, 17, 26]}


def audit_eprom(expected, name):
    # The archival entries record 13 address bits for every size, so the
    # 27C128/27C256 HEX images lose the upper address bits. Their zero fuse
    # count cannot hold the OR arrays, the PLCC32 entries keep the DIP's 21
    # input-line slots and zero serves as the inactive configuration marker.
    attr = expected[3][0]
    n, plcc = len(MAPS[name][0]), name.endswith('plcc')
    assert attr[9] == 13 and attr[0] == 1 and struct.unpack_from('<H', attr, 37)[0] == 140
    attr[9] = n
    assert struct.unpack_from('<I', attr, 21)[0] == 0
    struct.pack_into('<I', attr, 21, 8 << n)
    assert struct.unpack_from('<H', attr, 41)[0] == 21 and len(expected[6]) == (24 if plcc else 20)
    struct.pack_into('<H', attr, 41, len(expected[6]) + 1)
    for row in expected[6]:
        assert row[11] == 0 and struct.unpack_from('<I', row, 12)[0] == 0
        struct.pack_into('<I', row, 12, 1 << 17)
    for row in expected[7]:
        assert struct.unpack_from('<I', row, 10)[0] == 0 and struct.unpack_from('<I', row, 18)[0] == 0
        struct.pack_into('<I', row, 10, 1 << 17)
        struct.pack_into('<I', row, 18, 1 << 17)


def audit(actual, original, name):
    expected = catalog.records(original)
    if name in CONTROLS:
        audit_eprom(expected, name)
    if name == 'ra13p8':
        assert struct.unpack_from('<H', expected[3][0], 41)[0] == 16
        struct.pack_into('<H', expected[3][0], 41, 17)
    if name in ('ra5p16', 'ra6p16'):
        assert struct.unpack_from('<H', expected[3][0], 0)[0] == 2
        struct.pack_into('<H', expected[3][0], 0, 4)
        if name == 'ra5p16':
            extra = [r for r in expected[10] if struct.unpack_from('<H', r, 2)[0] == 6 and r[5] == 0]
            assert len(extra) == 1 and extra[0] == bytes((1,0,6,0,0,0,0,1,0,0,0,0,0))
            expected[10].remove(extra[0])
        else:
            duplicate = [r for r in expected[6] if struct.unpack_from('<H', r, 2)[0] == 6 and r[5] == 9]
            assert len(duplicate) == 1 and duplicate[0] == bytes((8,0,6,0,0,9,0,0,0,0,0,0,0,0,2,0))
            expected[6].remove(duplicate[0])
            assert struct.unpack_from('<H', expected[3][0], 41)[0] == 10
            struct.pack_into('<H', expected[3][0], 41, 9)
            assert expected[7][-1][4] == 14 and struct.unpack_from('<H', expected[7][-1], 31)[0] == 32
            struct.pack_into('<H', expected[7][-1], 31, 64)
        # Generated IDs follow physical pin order; control endpoints follow
        # their source pins. No inactive field or record byte is excluded.
        expected[6].sort(key=lambda r: struct.unpack_from('<H', r, 2)[0])
        lines = {}
        for line, row in enumerate(expected[6], 1):
            lines[struct.unpack_from('<H', row, 2)[0]] = line
            struct.pack_into('<H', row, 0, line)
        for row in expected[10]:
            if row[10] == 1:
                struct.pack_into('<H', row, 0, lines[struct.unpack_from('<H', row, 2)[0]])
    # Record identity includes empty arguments, inactive operands, every
    # plot instruction and compatibility bytes; there are no exclusions.
    assert actual == binary.image(expected), (name, 'unreviewed PROM difference')


def check_hex(path, words, width):
    lines = path.read_text().splitlines()
    assert lines[0] == '\x02' and lines[-2] == '\x03'
    assert lines[-1] == f'$S{sum(words) & 65535:04X},' + ' ' * 40
    assert len(lines) == 3 + len(words) // 16
    for index, line in enumerate(lines[1:-2]):
        first = index * 16
        assert line == f'$A{first:04X},' + ''.join(f'{w:0{width // 4}X} ' for w in words[first:first+16])


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    source = (ROOT / 'devices/families/prom.dev').read_text()
    compiled = devcompile.compile_text(source)
    archive_data = devcompile.compile_directory(ROOT / 'devices', list(MAPS), hardware=False)
    generated, archives, default = map(images, (compiled, archive_data, library.read_bytes()))
    assert set(generated) == set(MAPS)
    for h in model.models(syntax.parse(source)):
        name = h['mnemonic']
        address, data, enables = MAPS[name]
        assert (h['address'], h['data'], h['enables']) == (address, data, enables)
        assert (h['controls'], h['unconnected']) == (CONTROLS.get(name, []), UNCONNECTED.get(name, []))
        assert h['words'] == 1 << len(address) and h['width'] == len(data)
        assert set(h['fuse_owners']) == set(range(h['words'] * h['width']))
        audit(generated[name], archives[name], name)
        assert default[name] == generated[name]
        source_rows = catalog.records(archives[name])
        expected_rows = catalog.records(generated[name])
        for index, offset in enumerate((4, 5, 7, 20)):
            source_rows[3][0][offset] = expected_rows[3][0][offset] = 201 + index
        def identity(row):
            return (struct.unpack_from('<H', row, 0)[0],
                    struct.unpack_from('<H', row, 2)[0], row[4], row[5])
        widths = {identity(row): 23 + index for index, row in enumerate(source_rows[7])}
        for row in source_rows[7]:
            row[26] = widths[identity(row)]
        for row in expected_rows[7]:
            row[26] = widths[identity(row)]
        source_rows[7].reverse()
        attached = catalog.preserve_compatibility(generated[name], binary.image(source_rows))
        assert attached == binary.image(expected_rows), (name, 'metadata identity')
    invalid = [('default_word = 0', 'default_word = 1'),
               ('least_significant_first', 'most_significant_first'),
               ('combine = all', 'combine = any'), ('active = high', 'active = low'),
               ('package = DIP16 pins = 16', 'package = DIP16 pins = 17'),
               ('ground = 8 supply = 16', 'ground = 8 supply = 8'),
               ('[10, 11, 12, 13, 14]', '[10, 11, 12, 13, 13]'),
               ('[10, 11, 12, 13, 14]', '[10, 11, 12, 13]'),
               ('[1, 2, 3, 4, 5, 6, 7, 9]', '[1, 2, 3, 4, 5, 6, 7]'),
               ('pins = [15]', 'pins = [10]'), ('pins = [15]', 'pins = []'),
               ('pins = [15]', 'pins = [true]'),
               ('control_inputs { pins = [20, 22] }', 'control_inputs { pins = [20, 20] }'),
               ('control_inputs { pins = [20, 22] }', 'control_inputs { pins = [] }'),
               ('not_connected { pins = [1, 26, 27] }', 'not_connected { pins = [1, 26] }'),
               ('package = PLCC32 pins = 32', 'package = PLCC32 pins = 28'),
               ('compiler { revision = 1 initial_term_capacity = 140 }',
                'compiler { revision = 0 initial_term_capacity = 140 }'),
               ('2, 26, 27]', '2, 26, 27, 1]')]
    for before, after in invalid:
        assert before in source
        try:
            devcompile.compile_text(source.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('accepted invalid PROM model', after))
    checks = words_checked = 0
    with tempfile.TemporaryDirectory(prefix='devprom-') as tmp:
        work = Path(tmp)
        explicit, archive = work / 'model.dl', work / 'archive.dl'
        explicit.write_bytes(compiled)
        archive.write_bytes(archive_data)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name, (address, data, enables) in MAPS.items():
            n, width = len(address), len(data)
            controls = CONTROLS.get(name, [])
            # cupl rejects the archival EPROM entries: their zero fuse count
            # cannot hold their OR arrays (and 27C128/27C256 use 13 address bits).
            libraries = (library, explicit) if controls else (library, explicit, archive)
            for phase, start in itertools.product((0, 1), range(0, n, width)):
                text = f'Name test;Device {name};'
                text += ''.join(f'pin {pin}={"!" if phase else ""}a{i};' for i, pin in enumerate(address))
                text += ''.join(f'pin {pin}=e{i};' for i, pin in enumerate(enables))
                text += ''.join(f'pin {pin}=c{i};' for i, pin in enumerate(controls))
                for bit, pin in enumerate(data):
                    index, following = (bit + start) % n, (bit + start + 1) % n
                    text += (f'pin {pin}={"!" if (bit + phase) % 2 else ""}q{bit};'
                             f'q{bit}=a{index} & !a{following} # a{n-1};')
                words = []
                for addr in range(1 << n):
                    values = [(addr >> i & 1) ^ phase for i in range(n)]
                    word = 0
                    for bit in range(width):
                        v = (values[(bit+start) % n] and not values[(bit+start+1) % n]) or values[-1]
                        word |= (int(v) ^ ((bit + phase) % 2)) << bit
                    words.append(word)
                for lib in libraries:
                    (work / 'test.pld').write_text(text.replace(';', ';\n'))
                    run('cupl', ['-hafm0', '-u', lib, 'test.pld'])
                    check_hex(work / 'test.hex', words, width)
                    words_checked += len(words)
                    rows = re.findall(r'^([0-9a-f]{4})  ([01 ]+)$', (work / 'test.doc').read_text(), re.M)
                    assert len(rows) == len(words) // 4
                    for i, (addr, bits) in enumerate(rows):
                        assert int(addr, 16) == i * 4
                        assert bits.split() == [f'{w:0{width}b}' for w in words[i*4:i*4+4]]
                    # Full stored-memory comparison above is independent of
                    # the simulator. Here sample all walking address bits.
                    order = [*(f'a{i}' for i in range(n)), *(f'e{i}' for i in range(len(enables))),
                             *(f'c{i}' for i in range(len(controls))), *(f'q{i}' for i in range(width))]
                    vectors = []
                    for addr in (range(1 << n) if width == 16 else [0, (1 << n)-1, *(1 << i for i in range(n))]):
                        inp = ''.join(str((addr >> i & 1) ^ phase) for i in range(n))
                        out = ''.join('LH'[(words[addr] >> i & 1) ^ ((i+phase) % 2)] for i in range(width))
                        vectors.append(inp + '1'*len(enables) + '0'*len(controls) + out)
                        if width == 16 and enables:
                            vectors.append(inp + '0'*len(enables) + 'Z'*width)
                    (work / 'test.si').write_text('ORDER:' + ','.join(order) + ';\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                    run('csim', ['-l', '-u', lib, 'test'])
                if controls and not phase and not start:
                    assert 'bad library file' in run('cupl', ['-hafm0', '-u', archive, 'test.pld'], 1)
            if width == 16:
                # Exercise each data position separately, including bit 15,
                # across both halves of the address space and every library.
                prefix = f'Name test;Device {name};' + ''.join(
                    f'pin {pin}=a{i};' for i, pin in enumerate(address))
                prefix += ''.join(f'pin {pin}=e{i};' for i, pin in enumerate(enables))
                for bit, pin in enumerate(data):
                    body = prefix + f'pin {pin}=q;q=a{n-1};'
                    words = [(1 << bit) if addr >> (n-1) else 0 for addr in range(1 << n)]
                    for lib in (library, explicit, archive):
                        (work / 'test.pld').write_text(body.replace(';', ';\n'))
                        run('cupl', ['-hafm0', '-u', lib, 'test.pld'])
                        check_hex(work / 'test.hex', words, width)
                        words_checked += len(words)
                        vectors = [''.join(str(addr >> i & 1) for i in range(n)) +
                                   '1' * len(enables) + 'LH'[addr >> (n-1)]
                                   for addr in range(1 << n)]
                        header = 'ORDER:' + ','.join([*(f'a{i}' for i in range(n)),
                                  *(f'e{i}' for i in range(len(enables))), 'q']) + ';\nVECTORS:\n'
                        (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                        run('csim', ['-l', '-u', lib, 'test'])
                        wrong = vectors.copy()
                        wrong[-1] = wrong[-1][:-1] + 'L'
                        (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
                        assert 'user expected' in run('csim', ['-l', '-u', lib, 'test'], 1)
                body = prefix + ''.join(f'pin {pin}=q{i};q{i}=a0 # !a0;' for i, pin in enumerate(data))
                for lib in (library, explicit, archive):
                    (work / 'test.pld').write_text(body.replace(';', ';\n'))
                    run('cupl', ['-hafm0', '-u', lib, 'test.pld'])
                    check_hex(work / 'test.hex', [65535] * (1 << n), width)
                    words_checked += 1 << n
                if n == 6:
                    # The old array's 32-term field never bounded PROM
                    # equations. Retain all 63 independently written terms.
                    terms = [' & '.join(('' if value >> i & 1 else '!') + f'a{i}'
                                        for i in range(n)) for value in range(63)]
                    body = prefix + f'pin {data[0]}=q;q=' + ' #\n'.join(terms) + ';'
                    for lib in (library, explicit, archive):
                        (work / 'test.pld').write_text(body.replace(';', ';\n'))
                        run('cupl', ['-hafm0', '-u', lib, 'test.pld'])
                        check_hex(work / 'test.hex', [1] * 63 + [0], width)
                        words_checked += 64
    print(f'PASS: {checks} PROM commands, {words_checked} independently expected memory words')


if __name__ == '__main__':
    main()
