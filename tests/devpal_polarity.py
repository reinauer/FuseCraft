#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Physical arrays and one-bit polarity selectors for four simple PALs."""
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
from devlang import catalog, model, syntax
from devlang.compare import canonical, u16
from devpal_simple import GEOMETRY
from defects import fuses

NAMES = {'p10p8', 'p12p6', 'p14p4', 'p16p2'}


def audit(actual, original, name):
    a, _ = canonical(actual, repairs=False, family='pal_simple')
    b, _ = canonical(original, repairs=False, family='pal_simple')
    assert u16(b[3][0], 0) == 7 and u16(b[3][0], 37) == 40
    struct.pack_into('<H', b[3][0], 0, 1)
    struct.pack_into('<H', b[3][0], 37, 16)
    if name == 'p16p2':
        assert u16(b[3][0], 41) == 20
        struct.pack_into('<H', b[3][0], 41, 19)
    b[6].sort(key=lambda r: u16(r, 2))
    for line, row in enumerate(b[6], 1):
        struct.pack_into('<H', row, 0, line)
    # The generated plot is checked below against every array and selector
    # fuse. All other records, including both selectable node views, match.
    a[8] = b[8] = []
    assert a == b, (name, 'unreviewed programmable-polarity record difference')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    source = (ROOT / 'devices/families/pal_polarity.dev').read_text()
    models = {h['mnemonic']: h for h in model.models(syntax.parse(source))}
    assert set(models) == NAMES
    generated = {e['name']: e['image'] for e in catalog.entries(devcompile.compile_text(source))}
    archive_data = devcompile.compile_directory(ROOT / 'devices', sorted(NAMES), hardware=False)
    originals = {e['name']: e['image'] for e in catalog.entries(archive_data)}
    installed = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    for before, after in [('active_low = 0', 'active_low = 1'),
                          ('polarity_fuse = 320', 'polarity_fuse = 319'),
                          ('polarity_fuse = 321', 'polarity_fuse = 320'),
                          ('fuses = 328', 'fuses = 329'), ('rows = 16', 'rows = 32'),
                          ('enable = always', 'enable = polarity'),
                          ('high = 2 ', 'high = 0 ')]:
        assert before in source
        try:
            devcompile.compile_text(source.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(f'accepted invalid polarity model: {after}')
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='devpal-polarity-') as tmp:
        root = Path(tmp)
        archive = root / 'archive.dl'
        archive.write_bytes(archive_data)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name, h in models.items():
            size = int(name[1:3])
            inputs, cells = GEOMETRY[size]
            width, array_fuses = 2 * size, 32 * size
            assert h['columns'] == {pin: (2 * i, 2 * i + 1) for i, pin in enumerate(inputs)}
            assert set(h['fuse_owners']) == set(range(array_fuses + len(cells)))
            for i, (pin, first, count) in enumerate(cells):
                c = h['cells'][i]
                assert (c['pin'], c['products'].first_row, c['products'].count) == (pin, first, count)
                assert c['polarity'].positions == (array_fuses + i,)
                assert c['polarity'].choices == dict(active_low=0, active_high=1)
            audit(generated[name], originals[name], name)
            audit(installed[name], originals[name], name)
            work = root / name
            work.mkdir()
            loaded = work / 'loaded.image'
            run('devlib_read_test', [library, name, loaded], work)
            assert loaded.read_bytes() == installed[name]
            for column, pin in enumerate(inputs):
                for inverse in (0, 1):
                    for pattern in (0, 1):
                        polarities = [(i + pattern) % 2 for i in range(len(cells))]
                        body = f'Name test;Device {name};pin {pin}=a;\n' + ''.join(
                            f'pin {p}={"!" if not polarities[i] else ""}q{i};q{i}={"!" if inverse else ""}a;\n'
                            for i, (p, first, count) in enumerate(cells))
                        (work / 'test.pld').write_text(body)
                        run('cupl', ['-jafm0', 'test.pld'], work)
                        bits = fuses(work / 'test.jed')
                        expected = [0] * array_fuses + polarities
                        for p, first, count in cells:
                            expected[first * width:(first + 1) * width] = [1] * width
                            expected[first * width + 2 * column + inverse] = 0
                        assert bits == expected, (name, pin, inverse, pattern)
                        plot = (work / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                        printed = re.findall(r'(?:(Pin|Pol) #(\d+)\s+)?(\d{5})\s+([x-]+)', plot)
                        assert len(printed) == 16 + len(cells), plot
                        starts = {first: p for p, first, count in cells}
                        for row, (kind, label, address, chars) in enumerate(printed[:16]):
                            assert int(address) == row * width
                            assert (kind, label) == (('Pin', str(starts[row])) if row in starts else ('', ''))
                            assert chars == ''.join('x-'[b] for b in bits[row * width:(row + 1) * width])
                        for i, (kind, label, address, chars) in enumerate(printed[16:]):
                            assert (kind, label, int(address), chars) == ('Pol', str(cells[i][0]), array_fuses + i, 'x-'[polarities[i]])
                        header = 'ORDER:a,' + ','.join(f'q{i}' for i in range(len(cells))) + ';\nVECTORS:\n'
                        vectors = [str(a) + 'LH'[a ^ inverse] * len(cells) for a in (0, 1, 0)]
                        (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                        for flags in ('-l', '-fl'):
                            run('csim', [flags, 'test'], work)
                        run('cupl', ['-jam0', '-u', archive, 'test.pld'], work)
                        assert fuses(work / 'test.jed') == bits
                        designs += 1
            # Filling each sum proves that polarity fuses cannot be used as
            # spare products. One extra minterm must report term overflow.
            terms = [' & '.join(('' if value >> bit & 1 else '!') + f'a{bit}' for bit in range(4)) for value in range(9)]
            body = f'Name test;Device {name};\n' + ''.join(f'pin {inputs[i]}=a{i};\n' for i in range(4))
            for i, (pin, first, count) in enumerate(cells):
                body += f'pin {pin}={"!" if i % 2 else ""}q{i};q{i}=' + ' # '.join(terms[:count]) + ';\n'
            (work / 'test.pld').write_text(body)
            run('cupl', ['-jam0', 'test.pld'], work)
            bits = fuses(work / 'test.jed')
            expected = [1] * array_fuses + [1 - i % 2 for i in range(len(cells))]
            for pin, first, count in cells:
                for term in range(count):
                    for bit in range(4):
                        expected[(first + term) * width + 2 * bit + (1 - (term >> bit & 1))] = 0
            assert bits == expected
            needle = ' # '.join(terms[:cells[0][2]]) + ';'
            (work / 'test.pld').write_text(body.replace(needle, ' # '.join(terms[:cells[0][2] + 1]) + ';', 1))
            assert 'product terms' in run('cupl', ['-jam0', 'test.pld'], work, 1).lower()
    print(f'PASS: four polarity PAL models, {designs} independent maps and {checks} native checks')


if __name__ == '__main__':
    main()
