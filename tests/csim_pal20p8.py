#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Numbered PAL20P8 array, pad feedback, output-enable and polarity maps."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from devlang import catalog

# National 1990 Programmable Logic Databook, pp. 2-99, 2-100 and 2-104.
NAMES = {'p20p8', 'p20p8lcc'}
OUTPUTS = list(range(22, 14, -1))
COLUMNS = {2: 0, 1: 2, 3: 4, 23: 6, 4: 8, 21: 10, 5: 12,
           20: 14, 6: 16, 19: 18, 7: 20, 18: 22, 8: 24, 17: 26,
           9: 28, 16: 30, 10: 32, 14: 34, 11: 36, 13: 38}
LCC = [2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14, 16, 17, 18, 19,
       20, 21, 23, 24, 25, 26, 27, 28]


def physical(name, pin):
    return LCC[pin - 1] if name.endswith('lcc') else pin


def row(bits, index, *literals):
    start = 40 * index
    bits[start:start + 40] = [1] * 40
    for column in literals:
        bits[start + column] = 0


def jed(bits, name=None, pins=24):
    return ('\x02' + (f'Device {name}\n' if name else 'raw\n') +
            f'*QF{len(bits)}*QP{pins}*L0 ' + ''.join(map(str, bits)) + '*\x030000\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    entries = {e['name']: e for e in catalog.entries(library.read_bytes())}
    maps = checks = 0
    with tempfile.TemporaryDirectory(prefix='pal20p8-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name in sorted(NAMES):
            work = root / name
            work.mkdir()
            pins = 28 if name.endswith('lcc') else 24

            def simulate(bits, order, vectors):
                nonlocal maps
                (work / 'test.jed').write_text(jed(bits, name, pins))
                header = 'ORDER:' + ','.join(f'P{physical(name, p)}' for p in order) + ';\nVECTORS:\n'
                (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                run('csim', ['-fl', '-u', library, name, 'test'], work)
                wrong = vectors.copy()
                assert wrong[-1][-1] in 'LH'
                wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
                (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', ['-fl', '-u', library, name, 'test'], work, 1)
                maps += 1

            inputs = sorted(set(COLUMNS) - set(OUTPUTS))
            # Every numbered data row; every dedicated input on every output.
            cases = [(mc, term, inputs[(7 * mc + term) % len(inputs)])
                     for mc in range(8) for term in range(1, 8)]
            cases += [(mc, 1, pin) for mc in range(8) for pin in inputs]
            for (mc, term, source), phase, polarity in itertools.product(cases, (0, 1), (0, 1)):
                bits = [0] * 2568
                bits[2560 + mc] = polarity
                row(bits, 8 * mc)
                row(bits, 8 * mc + term, COLUMNS[source] + phase)
                simulate(bits, [source, OUTPUTS[mc]],
                         [str(a) + 'HL'[a ^ phase ^ polarity] for a in (0, 1, 0)])
            for mc, phase, polarity in itertools.product(range(8), (0, 1), (0, 1)):
                bits = [0] * 2568
                bits[2560 + mc] = polarity
                row(bits, 8 * mc, COLUMNS[2] + phase)
                row(bits, 8 * mc + 1)
                vectors = [str(a) + ('LH'[polarity] if a ^ phase else 'Z') for a in (0, 1, 0)]
                vectors.append(str(1 ^ phase) + 'LH'[polarity])
                simulate(bits, [2, OUTPUTS[mc]], vectors)
            # The six bidirectional cells read the physical pad, including
            # externally driven levels while their own output is disabled.
            for source, driven, source_polarity, phase, polarity in itertools.product(
                    range(1, 7), (0, 1), (0, 1), (0, 1), (0, 1)):
                dest = (source + 1) % 8
                bits = [0] * 2568
                bits[2560 + source], bits[2560 + dest] = source_polarity, polarity
                row(bits, 8 * dest)
                row(bits, 8 * dest + 1, COLUMNS[OUTPUTS[source]] + phase)
                if driven:
                    row(bits, 8 * source)
                    row(bits, 8 * source + 1, COLUMNS[2])
                vectors = []
                for a in (0, 1, 0):
                    pad = a ^ source_polarity ^ 1 if driven else a
                    vectors.append(str(a) + 'HL'[pad ^ phase ^ polarity])
                simulate(bits, [2 if driven else OUTPUTS[source], OUTPUTS[dest]], vectors)
            left = [0] * 2568
            row(left, 0)
            row(left, 1, 0)
            (work / 'left.jed').write_text(jed(left, name, pins))
            right = left.copy()
            right[80] = 1  # Another contradictory product remains false.
            (work / 'right.jed').write_text(jed(right, name, pins))
            run('jedcompare', ['left.jed', 'right.jed'], work)
            right[2560] ^= 1
            (work / 'right.jed').write_text(jed(right, name, pins))
            run('jedcompare', ['left.jed', 'right.jed'], work, 1)
            (work / 'test.jed').write_text(jed(left, name, pins + 1))
            assert f'QP{pins + 1}' in run('jedcompare', ['test.jed', 'test.jed'], work, 2)
            (work / 'test.jed').write_text(jed(left[:-1], name, pins))
            run('csim', ['-fl', '-u', library, name, 'test'], work, 1)
            (work / 'test.jed').write_text(jed(left, pins=pins))
            run('csim', ['-fl', 'test'], work, 1)
            alias = name + ('x' if name.endswith('lcc') else 'mlcc')
            other_library = work / 'other.dl'
            other_library.write_bytes(catalog.pack_library([dict(entries[name], name=alias)]))
            (work / 'test.jed').write_text(jed(left, alias, pins))
            result = run('csim', ['-fl', '-u', other_library, alias, 'test'], work, 1)
            assert 'cannot be simulated from a JEDEC file' in result, result
    print(f'PASS: {maps} raw PAL20P8 maps and {checks} checks')


if __name__ == '__main__':
    main()
