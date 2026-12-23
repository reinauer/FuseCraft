#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL20XRP4 group four connects the third output's OE and data arrays."""
import copy
import itertools
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC
from defects import fuses

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog

PAL20XRP4 = {'p20xrp4', 'p20xrp4lcc'}


def check_xrp4_connections(actual, original, name):
    rows = catalog.records(original)
    assert rows[3][0][47] == rows[3][0][49] == 0, name
    rows[3][0][47], rows[3][0][49] = 2, 1
    members = [r for r in rows[10] if struct.unpack_from('<H', r, 7)[0] == 4]
    assert len(members) == 2, name
    assert [struct.unpack_from('<H', r)[0] for r in members] == [4, 5], name
    assert [struct.unpack_from('<H', r, 5)[0] for r in members] == [2, 0], name
    for row, array in zip(members, (5, 6)):
        struct.pack_into('<H', row, 0, array)
    assert actual == binary.image(rows), (name, 'unexpected connection change')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    entries = catalog.entries(devcompile.compile_directory(ROOT / 'devices', sorted(PAL20XRP4), hardware=False))
    originals = {e['name']: e['image'] for e in entries}
    installed = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='pal20xrp4-connections-') as tmp:
        work = Path(tmp)
        archive = work / 'archive.dl'
        archive.write_bytes(catalog.pack_library(entries))

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            result = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                                    capture_output=True, text=True, timeout=30)
            checks += 1
            assert result.returncode == expected, (tool, args, result.stdout, result.stderr)
            return result.stdout + result.stderr

        for name in sorted(PAL20XRP4):
            physical = lambda p: DIP24_TO_LCC[p] if name.endswith('lcc') else p
            for source in (archive, library):
                loaded = work / 'loaded.image'
                run('devlib_read_test', [source, name, loaded])
                if source == archive:
                    check_xrp4_connections(loaded.read_bytes(), originals[name], name)
                else:
                    assert loaded.read_bytes() == installed[name], name
                # AMD 1988 PAL Data Book, 5-280: the third combinational
                # cell has OE row18 and data rows19..26. Its neighbor owns
                # OE row9 and data rows10..17, with independent polarity.
                for count, low, inverse, oe_inverse in itertools.product((1, 8), (0, 1), (0, 1), (0, 1)):
                    text = f'Name test;Device {name};'
                    text += ''.join(f'pin {physical(2+i)}=a{i};' for i in range(8))
                    text += f'pin {physical(10)}=en;pin {physical(11)}=b;'
                    text += f'pin {physical(21)}={"!" if low else ""}q;pin {physical(22)}=!neighbor;'
                    literals = [('!' if inverse else '') + f'a{i}' for i in range(count)]
                    text += 'q=' + ' # '.join(literals) + ';'
                    text += f'q.oe={"!" if oe_inverse else ""}en;neighbor=b;neighbor.oe=en;'
                    (work / 'test.pld').write_text(text.replace(';', ';\n'))
                    run('cupl', ['-jam0', '-u', source, 'test.pld'])
                    expected = [0]*3450
                    def row(index, column):
                        expected[40*index:40*(index+1)] = [1]*40
                        expected[40*index+column] = 0
                    row(9, 32)
                    row(10, 36)
                    row(18, 32+oe_inverse)
                    for i in range(count):
                        row(19+i, 4*i+inverse)
                    expected[3442] = 1-low
                    actual = fuses(work / 'test.jed')
                    # OR terms may be emitted in a different order; every
                    # physical row and all fuses outside the OR are checked.
                    assert actual[:760] == expected[:760], (name, 'preceding arrays')
                    assert sorted(tuple(actual[40*r:40*(r+1)]) for r in range(19, 27)) == sorted(
                        tuple(expected[40*r:40*(r+1)]) for r in range(19, 27)), (name, 'data rows')
                    assert actual[1080:] == expected[1080:], (name, 'following arrays and polarity')
                    header = 'ORDER:' + ','.join([f'a{i}' for i in range(8)] + ['en', 'b', 'q', 'neighbor']) + ';\nVECTORS:\n'
                    vectors = []
                    for values in itertools.product((0, 1), repeat=10):
                        inputs, enable, neighbor = values[:8], values[8], values[9]
                        value = int(any(v ^ inverse for v in inputs[:count]))
                        shown = 'LH'[value] if enable ^ oe_inverse else 'Z'
                        shown += 'LH'[neighbor] if enable else 'Z'
                        vectors.append(''.join(map(str, values)) + shown)
                    (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                    result = run('csim', ['-l', '-u', source, 'test'])
                    assert len(re.findall(r'^\d{4}:', result, re.M)) == len(vectors), name
                    index = next(i for i, v in enumerate(vectors) if v[-2] in 'LH')
                    vectors[index] = vectors[index][:-2] + ('H' if vectors[index][-2] == 'L' else 'L') + vectors[index][-1]
                    (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                    assert 'user expected' in run('csim', ['-l', '-u', source, 'test'], 1)
                    designs += 1

                # Without an OE equation, both combinational outputs must
                # have their own enable row programmed as constant true.
                text = (f'Name test;Device {name};pin {physical(2)}=a;'
                        f'pin {physical(3)}=b;pin {physical(21)}=!q;'
                        f'pin {physical(22)}=!neighbor;q=a;neighbor=b;')
                (work / 'test.pld').write_text(text.replace(';', ';\n'))
                run('cupl', ['-jam0', '-u', source, 'test.pld'])
                expected = [0]*3450
                for index, column in ((9, None), (10, 4), (18, None), (19, 0)):
                    expected[40*index:40*(index+1)] = [1]*40
                    if column is not None:
                        expected[40*index+column] = 0
                assert fuses(work / 'test.jed') == expected, (name, 'implicit output enables')
                header = 'ORDER:a,b,q,neighbor;\nVECTORS:\n'
                vectors = ['00LL', '01LH', '10HL', '11HH']
                (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                result = run('csim', ['-l', '-u', source, 'test'])
                assert len(re.findall(r'^\d{4}:', result, re.M)) == len(vectors), name
                vectors[0] = '00HL'
                (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                assert 'user expected' in run('csim', ['-l', '-u', source, 'test'], 1)
                designs += 1

            original = catalog.records(originals[name])
            original[3][0][47], original[3][0][49] = 2, 1
            def unchanged(rows, label, entry_name=name):
                raw = binary.image(rows)
                entry = dict(next(e for e in entries if e['name'] == name), name=entry_name, image=raw)
                mutant = work / 'mutant.dl'
                mutant.write_bytes(catalog.pack_library([entry]))
                loaded = work / 'mutant.image'
                run('devlib_read_test', [mutant, entry_name, loaded])
                assert loaded.read_bytes() == raw, (name, label, 'overbroad connection repair')

            def array(rows, number):
                return next(r for r in rows[7] if r[4] == 14 and struct.unpack_from('<H', r)[0] == number)

            members = [i for i, r in enumerate(original[10]) if struct.unpack_from('<H', r, 7)[0] == 4]
            mutations = [(3, 0, offset) for offset in (2, 3, 8, 17, 21, 25)]
            mutations += [(7, original[7].index(array(original, n)), offset)
                          for n in (4, 5, 6) for offset in (0, 2, 4, 5, 10, 27, 31, 33)]
            mutations += [(10, index, offset) for index in members for offset in (0, 2, 4, 5, 7, 9, 11)]
            for section, index, offset in mutations:
                rows = copy.deepcopy(original)
                rows[section][index][offset] ^= 1
                unchanged(rows, (section, index, offset))
            for section, index in [(7, original[7].index(array(original, n))) for n in (4, 5, 6)] + [(10, i) for i in members]:
                rows = copy.deepcopy(original)
                rows[section].append(rows[section][index].copy())
                unchanged(rows, ('duplicate', section, index))
                rows = copy.deepcopy(original)
                del rows[section][index]
                unchanged(rows, ('missing', section, index))
            unchanged(original, 'different name', 'p20xrp4other')
            rows = copy.deepcopy(original)
            for i, array_id in zip(members, (5, 6)):
                struct.pack_into('<H', rows[10][i], 0, array_id)
            unchanged(rows, 'already repaired')
            rows = copy.deepcopy(original)
            rows[7].reverse()
            rows[10].reverse()
            array(rows, 5)[26] = 193
            raw = binary.image(rows)
            entry = dict(next(e for e in entries if e['name'] == name), image=raw)
            (work / 'mutant.dl').write_bytes(catalog.pack_library([entry]))
            run('devlib_read_test', [work / 'mutant.dl', name, work / 'mutant.image'])
            for r in rows[10]:
                if struct.unpack_from('<H', r, 7)[0] == 4:
                    struct.pack_into('<H', r, 0, struct.unpack_from('<H', r)[0]+1)
            assert (work / 'mutant.image').read_bytes() == binary.image(rows), name
    print(f'PASS: {designs} PAL20XRP4 maps and {checks} connection checks')


if __name__ == '__main__':
    main()
