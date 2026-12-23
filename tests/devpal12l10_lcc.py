#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL12L10 LCC array nine drives output 18 and preserves input 16."""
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


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    names = ('p12l10', 'p12l10lcc', 'p12l10mlcc')
    entries = catalog.entries(devcompile.compile_directory(ROOT / 'devices', names, hardware=False))
    originals = {e['name']: e['image'] for e in entries}
    installed = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal12l10-lcc-') as tmp:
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

        # AMD 1988 PAL Data Book, 5-152: the ninth sum is DIP15/LCC18.
        # The dedicated last input remains DIP13/LCC16; neither is OE.
        for name, input_pin, output_pin in [('p12l10', 13, 15),
                                            ('p12l10lcc', 16, 18),
                                            ('p12l10mlcc', 16, 18)]:
            for source in (archive, library):
                # Compare against the selected library's actual image: a
                # hardware model may emit different allocation and plot
                # records, which this reader repair must leave untouched.
                expected = catalog.records((originals if source == archive else installed)[name])
                if name == 'p12l10lcc' and source == archive:
                    changed = [r for r in expected[7] if struct.unpack_from('<HH', r) == (9, 16)]
                    assert sorted(r[4] for r in changed) == [0, 14]
                    for row in changed:
                        struct.pack_into('<H', row, 2, 18)
                if name == 'p12l10lcc' and source == library:
                    corrected = [r for r in expected[7] if struct.unpack_from('<HH', r) == (9, 18)]
                    assert sorted(r[4] for r in corrected) == [0, 14]
                    assert not any(struct.unpack_from('<HH', r) == (9, 16) for r in expected[7])
                expected = binary.image(expected)
                loaded = work / 'loaded.image'
                run('devlib_read_test', [source, name, loaded])
                assert loaded.read_bytes() == expected, (name, 'unreviewed record change')
                for declared_low, inverse in itertools.product((0, 1), repeat=2):
                    (work / 'test.pld').write_text(
                        f'Name test;Device {name};pin {input_pin}=a;'
                        f'pin {output_pin}={"!" if declared_low else ""}q;'
                        f'q={"!" if inverse else ""}a;')
                    run('cupl', ['-jam0', '-u', source, 'test.pld'])
                    expected_bits = [0] * 480
                    expected_bits[384:408] = [1] * 24
                    expected_bits[384 + 22 + (inverse ^ (1 - declared_low))] = 0
                    assert fuses(work / 'test.jed') == expected_bits, name
                    header = 'ORDER:a,q;\nVECTORS:\n'
                    vectors = [str(a) + 'LH'[a ^ inverse] for a in (0, 1, 0)]
                    (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                    for flags in ('-l', '-fl'):
                        run('csim', [flags, '-u', source, 'test'])
                    vectors[-1] = vectors[-1][0] + ('H' if vectors[-1][-1] == 'L' else 'L')
                    (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                    for flags in ('-l', '-fl'):
                        assert 'user expected' in run('csim', [flags, '-u', source, 'test'], 1)

        # A similar image is not enough to enable the bounded repair.
        original = catalog.records(originals['p12l10lcc'])
        def input16(rows):
            return next(p for p in rows[6] if struct.unpack_from('<H', p, 2)[0] == 16)

        def endpoint(rows, function):
            return next(r for r in rows[7] if struct.unpack_from('<HH', r) == (9, 16) and r[4] == function)

        mutations = [lambda r: r[3][0].__setitem__(2, 15),
                     lambda r: r[3][0].__setitem__(21, r[3][0][21] ^ 1),
                     lambda r: input16(r).__setitem__(7, 0),
                     lambda r: endpoint(r, 14).__setitem__(10, 0),
                     lambda r: endpoint(r, 0).__setitem__(5, 0),
                     lambda r: r[7].append(bytearray(endpoint(r, 0)))]
        for mutate in mutations:
            rows = copy.deepcopy(original)
            mutate(rows)
            raw = binary.image(rows)
            entry = dict(next(e for e in entries if e['name'] == 'p12l10lcc'), image=raw)
            archive.write_bytes(catalog.pack_library([entry]))
            loaded = work / 'mutant.image'
            run('devlib_read_test', [archive, 'p12l10lcc', loaded])
            assert loaded.read_bytes() == raw, 'overbroad endpoint repair'
    print(f'PASS: {checks} PAL12L10 LCC reader and compiler checks')


if __name__ == '__main__':
    main()
