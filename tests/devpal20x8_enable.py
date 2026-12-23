#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The first PAL20X8 output uses one enable row and three data rows."""
import copy
import itertools
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog
from defects import fuses

PARTS = {'p20x8': ([2, 3, 4, 5, 6], 23),
         'p20x8lcc': ([3, 4, 5, 6, 7], 27),
         'p20x8mlcc': ([2, 3, 4, 6, 7], 27)}


def node(rows, array, extension):
    return next(n for n in rows[7]
                if struct.unpack_from('<H', n)[0] == array and n[4] == extension)


def existing_repairs(rows, name):
    # Independently reviewed power and startup repairs remain exact.
    assert rows[3][0][49] in (0, 1)
    rows[3][0][49] = 1
    if name.endswith('mlcc'):
        rows[3][0][2] = 15


def expected_image(image, name, archival=False):
    rows = catalog.records(image)
    existing_repairs(rows, name)
    if name in PARTS:
        enable = node(rows, 1, 14)
        assert struct.unpack_from('<H', enable, 2)[0] == PARTS[name][1]
        assert struct.unpack_from('<I', enable, 10)[0] == 0 and enable[27] == 40
        shape = enable[5], struct.unpack_from('<H', enable, 31)[0]
        assert shape == (1, 3) if archival else shape in ((1, 3), (4, 1))
        enable[5] = 4
        struct.pack_into('<H', enable, 31, 1)
    return binary.image(rows)


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    names = [f'p20x{n}{suffix}' for n in (4, 8, 10) for suffix in ('', 'lcc', 'mlcc')]
    entries = catalog.entries(devcompile.compile_directory(ROOT / 'devices', names, hardware=False))
    originals = {e['name']: e['image'] for e in entries}
    installed = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='pal20x8-enable-') as tmp:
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

        # Compare complete records; only two OE bytes and the reviewed
        # MLCC power and register-startup corrections may differ. Neighboring X4/X10 are controls.
        for name in names:
            for source, images in ((archive, originals), (library, installed)):
                loaded = work / 'loaded.image'
                run('devlib_read_test', [source, name, loaded])
                assert loaded.read_bytes() == expected_image(images[name], name, source == archive), name

        # AMD 1988 PAL Data Book, 5-120: OE is physical row zero; the
        # adjacent OR owns rows 1..3. Each input pair is four columns apart.
        for name, (pins, output) in PARTS.items():
            body = f'Name test;Device {name};' + ''.join(
                f'pin {pin}={signal};' for pin, signal in zip(pins, 'abcef')) + f'pin {output}=!q;'
            for source in (archive, library):
                for inverted in itertools.product((0, 1), repeat=5):
                    literals = [('!' if inv else '') + signal for inv, signal in zip(inverted, 'abcef')]
                    equations = 'q=' + ' # '.join(literals[:3]) + ';q.oe=' + ' & '.join(literals[3:]) + ';'
                    (work / 'test.pld').write_text(body + equations)
                    run('cupl', ['-jam0', '-u', source, 'test.pld'])
                    expected = [0] * 1600
                    for row, inputs in ((0, (3, 4)), (1, (0,)), (2, (1,)), (3, (2,))):
                        expected[row * 40:(row + 1) * 40] = [1] * 40
                        for i in inputs:
                            expected[row * 40 + 4 * i + inverted[i]] = 0
                    assert fuses(work / 'test.jed') == expected, (name, inverted)
                    header = 'ORDER:a,b,c,e,f,q;\nVECTORS:\n'
                    vectors = []
                    for values in itertools.product((0, 1), repeat=5):
                        terms = [a ^ b for a, b in zip(values, inverted)]
                        value = 'LH'[any(terms[:3])] if all(terms[3:]) else 'Z'
                        vectors.append(''.join(map(str, values)) + value)
                    (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                    run('csim', ['-l', '-u', source, 'test'])
                    driven = next(i for i, v in enumerate(vectors) if v[-1] != 'Z')
                    vectors[driven] = vectors[driven][:-1] + ('H' if vectors[driven][-1] == 'L' else 'L')
                    (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                    assert 'user expected' in run('csim', ['-l', '-u', source, 'test'], 1)
                    designs += 1
                # The second enable term can coincide with the first data
                # row, hiding the overlap from conflicting-fuse detection.
                for equations in ('q=f;q.oe=e # f;',
                                  'q=a # b # c;q.oe=e # f;',
                                  'q=a # b # c # e;q.oe=f;'):
                    (work / 'test.pld').write_text(body + equations)
                    message = run('cupl', ['-jam0', '-u', source, 'test.pld'], 1)
                    assert 'product terms' in message.lower(), message

        for name in PARTS:
            original = catalog.records(originals[name])
            existing_repairs(original, name)
            def unchanged(rows, label, entry_name=name):
                raw = binary.image(rows)
                entry = dict(next(e for e in entries if e['name'] == name), name=entry_name, image=raw)
                mutant = work / 'mutant.dl'
                mutant.write_bytes(catalog.pack_library([entry]))
                loaded = work / 'mutant.image'
                run('devlib_read_test', [mutant, entry_name, loaded])
                assert loaded.read_bytes() == raw, (name, label, 'overbroad enable repair')

            mutations = [lambda r: r[3][0].__setitem__(2, 11),
                         lambda r: r[3][0].__setitem__(3, 23),
                         lambda r: r[3][0].__setitem__(8, 26),
                         lambda r: r[3][0].__setitem__(17, 1),
                         lambda r: r[3][0].__setitem__(21, 0),
                         lambda r: node(r, 1, 14).__setitem__(2, 19),
                         lambda r: node(r, 1, 14).__setitem__(5, 4),
                         lambda r: node(r, 1, 14).__setitem__(10, 40),
                         lambda r: node(r, 1, 14).__setitem__(27, 32),
                         lambda r: node(r, 1, 14).__setitem__(31, 2),
                         lambda r: node(r, 1, 14).__setitem__(33, 1),
                         lambda r: node(r, 1, 2).__setitem__(5, 1),
                         lambda r: node(r, 2, 14).__setitem__(10, 80),
                         lambda r: node(r, 2, 14).__setitem__(27, 32),
                         lambda r: node(r, 2, 14).__setitem__(31, 2),
                         lambda r: node(r, 2, 14).__setitem__(33, 1),
                         lambda r: node(r, 2, 0).__setitem__(2, 19)]
            for array, extension in ((1, 14), (1, 2), (2, 14), (2, 0)):
                mutations += [lambda r, a=array, e=extension: r[7].remove(node(r, a, e)),
                              lambda r, a=array, e=extension: r[7].append(bytearray(node(r, a, e)))]
            for i, mutate in enumerate(mutations):
                rows = copy.deepcopy(original)
                mutate(rows)
                unchanged(rows, i)
            unchanged(original, 'device name', 'p20x8custom')
            corrected = catalog.records(expected_image(originals[name], name, True))
            unchanged(corrected, 'already corrected')
            # Row order and unrelated metadata do not affect this repair.
            rows = copy.deepcopy(original)
            node(rows, 1, 14)[26] = 193
            rows[7].reverse()
            expected = expected_image(binary.image(rows), name, True)
            entry = dict(next(e for e in entries if e['name'] == name), image=binary.image(rows))
            archive.write_bytes(catalog.pack_library([entry]))
            run('devlib_read_test', [archive, name, work / 'sentinel.image'])
            assert (work / 'sentinel.image').read_bytes() == expected
    print(f'PASS: {designs} PAL20X8 maps and {checks} reader/compiler/simulation checks')


if __name__ == '__main__':
    main()
