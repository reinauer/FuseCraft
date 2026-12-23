#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Large dedicated PAL sums, output-polarity selectors and package maps."""
import hashlib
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
from devlang import catalog, model, syntax
from devlang.compare import u16
from csim_pal_wide import PARTS
from csim_fixed_pal import DIP24_TO_LCC
from defects import fuses

NAMES = {f'p{size}p{22-size}{suffix}' for size in (12, 14, 16, 18, 20) for suffix in ('', 'lcc')}


PLOT_HASHES = {
    'p12p10': '1de0b5d8080da17ede723af5541ef31f58454938cdf4f3848be95220a2420c0b',
    'p12p10lcc': 'b5277c5ef451bfbf1f8731822f751045af80011ec14897944db8699a7fe89909',
    'p14p8': '4b239153e81a8724826022d67b67150729362da264928e6dc29176770d301967',
    'p14p8lcc': 'cd086e1af2a49095cc2ef212fc5419cef9b30b8c4629e450666c51cf4f099398',
    'p16p6': 'fc289480782346d0d3cbfa6848a42e6a57ff061feeeb0c38873ede1a28d87c9a',
    'p16p6lcc': 'ca243b8af74ec410fa4d2fbd0375d570e01136994d0ae45aed8b364ffaa2aed5',
    'p18p4': '03a1fede0cdf361b0b7159eeab5712821567e8173d5246afbe297e14812b4f2d',
    'p18p4lcc': '7491f1c848acfb28e208ea59ae0c169a7087197d45faed8a6c1fcb5bffe3e60a',
    'p20p2': '02a81a88b5e351dd87d6f95b50606984e11e70b3269a9baaabb8504a0205f3c7',
    'p20p2lcc': 'd0671ea0b80cd4f272131c6b0714c119df19721283a7b347be953d56b0bc243c',
}

def geometry(name):
    size = int(name[1:3])
    if size == 12:
        columns = (2, 1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 13)
        outputs, counts = tuple(range(23, 13, -1)), (2,) * 10
    else:
        columns, outputs, counts, enabled = PARTS[f'p{size}l{22-size}']
    mapping = DIP24_TO_LCC if name.endswith('lcc') else tuple(range(25))
    return ([mapping[p] for p in columns],
            [(mapping[p], sum(counts[:i]), count) for i, (p, count) in enumerate(zip(outputs, counts))])


def audit(actual, original, name):
    a = catalog.records(catalog.preserve_compatibility(actual, original, name))
    b = catalog.records(original)
    inputs, cells = geometry(name)
    nrows = sum(c[2] for c in cells)
    assert u16(b[3][0], 0) == (9 if name.startswith('p14') else 7)
    assert u16(a[3][0], 0) == 1
    struct.pack_into('<H', b[3][0], 0, 1)
    assert u16(b[3][0], 37) == 40 and u16(a[3][0], 37) == nrows
    struct.pack_into('<H', b[3][0], 37, nrows)
    assert b[3][0][9:11] == bytes((0, len(cells))) and a[3][0][9:11] == bytes(2)
    b[3][0][10] = 0  # PROM width has no consumer for these PAL sums.
    assert [u16(r, 0) for r in b[6]] == list(range(1, len(b[6])+1))
    b[6].sort(key=lambda r: u16(r, 2))
    for line, row in enumerate(b[6], 1):
        struct.pack_into('<H', row, 0, line)
    if name.startswith('p18'):
        negative = [r for r in b[7] if r[4] == 0 and r[5] == 6]
        assert [(u16(r, 0), u16(r, 2), r[7], r[27], r[37]) for r in negative] == [
            (i+1, pin, 0, 1, 0) for i, (pin, first, count) in enumerate(cells)]
        assert all(struct.unpack_from('<I', r, 10)[0] == 720+i for i, r in enumerate(negative))
        # Expansion binds the preceding positive view. These dedicated
        # outputs have no feedback or extension-pair consumers of the
        # negative view's activity flag; reject output-input uses below.
        for row in negative:
            row[37] = 1
    assert b[11] == [bytes(24)] and not a[11]
    b[11] = []
    # Every generated plot row, address, bit and physical label is checked.
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == PLOT_HASHES[name]
    assert a[8]
    a[8] = b[8] = []
    assert a == b, (name, 'unreviewed large polarity PAL record difference')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    source = (ROOT / 'devices/families/pal_large_p.dev').read_text()
    models = {h['mnemonic']: h for h in model.models(syntax.parse(source))}
    assert set(models) == NAMES
    generated = {e['name']: e['image'] for e in catalog.entries(devcompile.compile_text(source))}
    archive_data = devcompile.compile_directory(ROOT / 'devices', sorted(NAMES), hardware=False)
    originals = {e['name']: e['image'] for e in catalog.entries(archive_data)}
    installed = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    for before, after in [('active_low = 0', 'active_low = 1'),
                          ('polarity_fuse = 560', 'polarity_fuse = 559'),
                          ('polarity_fuse = 561', 'polarity_fuse = 560'),
                          ('fuses = 568', 'fuses = 569'), ('rows = 20', 'rows = 21'),
                          ('reference_pins = 24', 'reference_pins = 23'),
                          ('unconnected = [1, 8, 15, 22]', 'unconnected = [1, 8, 15, 15]'),
                          ('enable = always', 'enable = polarity'),
                          ('high = 2 low', 'high = 0 low')]:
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
    with tempfile.TemporaryDirectory(prefix='devpal-large-p-') as tmp:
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
            inputs, cells = geometry(name)
            nrows = sum(c[2] for c in cells)
            width, array_fuses = 2 * size, nrows * 2 * size
            physical = h['package'].number
            assert {physical(p): pair for p, pair in h['columns'].items()} == {pin: (2 * i, 2 * i + 1) for i, pin in enumerate(inputs)}
            assert set(h['fuse_owners']) == set(range(array_fuses + len(cells)))
            for i, (pin, first, count) in enumerate(cells):
                c = h['cells'][i]
                assert (physical(c['pin']), c['products'].first_row, c['products'].count) == (pin, first, count)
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
                        assert len(printed) == nrows + len(cells), plot
                        starts = {first: p for p, first, count in cells}
                        for row, (kind, label, address, chars) in enumerate(printed[:nrows]):
                            assert int(address) == row * width
                            assert (kind, label) == (('Pin', str(starts[row])) if row in starts else ('', ''))
                            assert chars == ''.join('x-'[b] for b in bits[row * width:(row + 1) * width])
                        for i, (kind, label, address, chars) in enumerate(printed[nrows:]):
                            assert (kind, label, int(address), chars) == ('Pol', str(cells[i][0]), array_fuses + i, 'x-'[polarities[i]])
                        header = 'ORDER:a,' + ','.join(f'q{i}' for i in range(len(cells))) + ';\nVECTORS:\n'
                        vectors = [str(a) + 'LH'[a ^ inverse] * len(cells) for a in (0, 1, 0)]
                        (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                        for flags in ('-l', '-fl'):
                            (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                            run('csim', [flags, 'test'], work)
                            wrong = vectors.copy()
                            wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
                            (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
                            assert 'user expected' in run('csim', [flags, 'test'], work, 1)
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
            # These outputs have no feedback columns, irrespective of
            # their selected polarity or the activity marker on that view.
            for source_library in (archive, library):
                for low in (0, 1):
                    body = (f'Name test;Device {name};pin {inputs[0]}=a;'
                            f'pin {cells[0][0]}={"!" if low else ""}q;'
                            f'pin {cells[1][0]}=other;q=a;other=q;')
                    (work / 'test.pld').write_text(body)
                    assert 'invalid input' in run('cupl', ['-jam0', '-u', source_library, 'test.pld'], work, 1)
            if name.startswith('p18'):
                # PAL18P4's negative legacy view has a zero activity marker.
                # Exercise both DeMorgan paths as well as ordinary covers.
                for low, inverted, style, option in itertools.product((0, 1), (0, 1), range(3), ('', '-kb', '-kd')):
                    expression = ('a', 'a # b', '(a & b) # (!a & !b)')[style]
                    body = f'Name test;Device {name};pin {inputs[0]}=a;pin {inputs[1]}=b;'
                    body += ''.join(f'pin {pin}={"!" if low^(i%2) else ""}q{i};'
                                    f'q{i}={"!" if inverted else ""}({expression});'
                                    for i, (pin, first, count) in enumerate(cells))
                    (work / 'test.pld').write_text(body)
                    expected = None
                    for source_library in (archive, library):
                        run('cupl', ['-jam0', *([option] if option else []), '-u', source_library, 'test.pld'], work)
                        bits = fuses(work / 'test.jed')
                        assert expected is None or bits == expected, (name, low, inverted, style, option)
                        expected = bits
                        header = 'ORDER:a,b,' + ','.join(f'q{i}' for i in range(len(cells))) + ';\nVECTORS:\n'
                        vectors = []
                        for a, b in itertools.product((0, 1), repeat=2):
                            value = (a, a | b, int(a == b))[style] ^ inverted
                            vectors.append(f'{a}{b}' + 'LH'[value]*len(cells))
                        (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                        for flags in ('-l', '-fl'):
                            run('csim', [flags, '-u', source_library, 'test'], work)
    print(f'PASS: ten large polarity PAL models, {designs} independent maps and {checks} native checks')


if __name__ == '__main__':
    main()
