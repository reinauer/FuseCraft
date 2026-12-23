#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Every declared PROM enable must permit the output buffer to drive."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog

# Address bit zero, data bit zero, enable pins. These are compiler targets,
# whose enable levels are high; individual signal declarations may invert.
TARGETS = {
    'ra5p8': (10, 1, [15]), 'ra8p4': (5, 12, [13, 14]),
    'ra8p8': (1, 6, [15, 16]), 'ra9p4': (5, 12, [13]),
    'ra9p8': (1, 6, [15]), 'ra10p4': (5, 14, [8, 10]),
    'ra10p8': (8, 9, [18, 19, 20, 21]), 'ra11p4': (5, 14, [10]),
    'ra11p8': (8, 9, [18, 19, 20]), 'ra12p4': (9, 14, [15, 16]),
    'ra12p8': (8, 9, [18, 20]), 'ra13p8': (8, 9, [20]),
    'ra5p16': (1, 7, [6]),
}


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='prom-enables-') as tmp:
        work = Path(tmp)
        archives = catalog.entries(devcompile.compile_directory(ROOT / 'devices', hardware=False))
        archive = work / 'archive.dl'
        archive.write_bytes(catalog.pack_library([e for e in archives if e['name'] in TARGETS]))

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def design(name, enables, phase, lib, unknown=False):
            address, output, _ = TARGETS[name]
            text = f'Name test;Device {name};pin {address}=a;pin {output}=q;q=a;'
            text += ''.join(f'pin {pin}={"!" if phase else ""}e{i};'
                            for i, pin in enumerate(enables))
            (work / 'test.pld').write_text(text.replace(';', ';\n'))
            run('cupl', ['-ham0', '-u', lib, 'test.pld'])
            memory = (work / 'test.hex').read_bytes()
            # Enable pins affect simulation, never stored memory words.
            assert memory == memories.setdefault(name, memory)
            values = '01X' if unknown else '01'
            vectors, wanted = [], []
            for a, controls in itertools.product((0, 1), itertools.product(values, repeat=len(enables))):
                physical = [None if v == 'X' else int(v) ^ phase for v in controls]
                level = 'Z' if 0 in physical else 'X' if None in physical else 'LH'[a]
                # Ask for L where an unknown is expected, then check the
                # displayed actual level. X in an expected vector is a wildcard.
                vectors.append(str(a) + ''.join(controls) + ('L' if level == 'X' else level))
                wanted.append(level)
            order = ','.join(['a', *(f'e{i}' for i in range(len(enables))), 'q'])
            (work / 'test.si').write_text('ORDER:' + order + ';\nVECTORS:\n' + '\n'.join(vectors) + '\n')
            result = run('csim', ['-l', '-u', lib, 'test'], int('X' in wanted))
            actual = re.findall(r'^\d+: ([01XLHZ]+)$', result, re.M)
            assert len(actual) == len(wanted), result
            assert [v[-1] for v in actual] == wanted, (name, phase, result)

        memories = {}
        for name, (_, _, enables) in TARGETS.items():
            for lib, phase in itertools.product((library, archive), (0, 1)):
                design(name, enables, phase, lib, unknown=True)
            # A missing first enable must not hide a later declared one.
            for count in range(len(enables)):
                design(name, enables[count + 1:], 0, library)

        # Connection order and duplicate rows must not change the set of
        # controlling inputs or overflow per-output storage.
        entry = next(e for e in archives if e['name'] == 'ra10p8')
        records = catalog.records(entry['image'])
        records[10] = list(reversed(records[10])) * 2
        reordered = work / 'reordered.dl'
        reordered.write_bytes(catalog.pack_library([dict(entry, image=binary.image(records))]))
        design('ra10p8', TARGETS['ra10p8'][2], 0, reordered, unknown=True)

        # The 64x16 target has no enable connections; pin 6 is address bit5.
        (work / 'test.pld').write_text('Name test;Device ra6p16;pin 6=a;pin 7=q;q=a;')
        run('cupl', ['-ham0', '-u', library, 'test.pld'])
        (work / 'test.si').write_text('ORDER:a,q;\nVECTORS:\n0L\n1H\n')
        run('csim', ['-l', '-u', library, 'test'])
    print(f'PASS: {checks} PROM enable compiler and simulator checks')


if __name__ == '__main__':
    main()
