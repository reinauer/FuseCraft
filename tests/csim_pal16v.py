#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL16P8/RP V catalog views: rows, polarity, mode bits and feedback from raw maps."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_pal16rp import OUTPUTS, columns, registered, row

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from devlang import binary, catalog

# The V views keep the PAL16P8/RP4/RP6/RP8 array (AMD 1988 PAL Device
# Handbook, pp. 5-17 and 5-22 through 5-25) and add two mode bits per
# output: cell i has mode bits 2048+3i, 2049+3i (both zero in every
# view) and its polarity selector at 2050+3i. Nothing documents the
# register power-up state of these views, so it stays unknown.
NAMES = {'p16p8v': 0, 'p16rp4v': 4, 'p16rp6v': 6, 'p16rp8v': 8}
FUSES = 2072


def polarity(mc):
    return 2050 + 3 * mc


def jed(bits, name=None, qp=20):
    return ('\x02' + (f'Device {name}\n' if name else 'raw\n') +
            f'*QF{len(bits)}*QP{qp}*L0 ' + ''.join(map(str, bits)) + '*\x030000\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='pal16v-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == expected, (work.name, tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(name, bits, order, rows, work):
            nonlocal maps
            (work / 'test.jed').write_text(jed(bits, name))
            header = 'ORDER:' + ','.join(f'P{p}' for p in order) + ';\nVECTORS:\n'
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            run('csim', ['-fl', '-u', library, name, 'test'], work)
            # The last driven expectation flipped must be reported.
            wrong = rows.copy()
            last = max(i for i, r in enumerate(wrong) if r[-1] in 'HL')
            wrong[last] = wrong[last][:-1] + ('H' if wrong[last][-1] == 'L' else 'L')
            (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', ['-fl', '-u', library, name, 'test'], work, 1)
            maps += 1

        for name, count in NAMES.items():
            work = root / name
            work.mkdir()
            regs = registered(count)
            pairs = columns(count)
            for mc, pin in enumerate(OUTPUTS):
                stored = mc in regs
                # Every data row with both literal phases and polarities.
                for index, phase, pol in itertools.product(
                        range(8 * mc + (not stored), 8 * mc + 8), (0, 1), (0, 1)):
                    source = 2 + index % 8
                    bits = [0] * FUSES
                    bits[polarity(mc)] = pol
                    row(bits, index, pairs[source] + phase)
                    if stored:
                        # The first vector clocks: the start state is unknown.
                        vectors, state = [], 0
                        for clock, a, disable in [('C', 0, 0), ('0', 1, 0), ('C', 1, 1),
                                                  ('0', 1, 0), ('C', 0, 0)]:
                            if clock == 'C':
                                state = a ^ phase ^ pol
                            vectors.append(f'{clock}{a}{disable}' + ('Z' if disable else 'HL'[state]))
                        simulate(name, bits, [1, source, 11, pin], vectors, work)
                    else:
                        row(bits, 8 * mc)
                        simulate(name, bits, [source, pin],
                                 [str(a) + 'HL'[a ^ phase ^ pol] for a in (0, 1, 0)], work)
                if not stored:
                    # The enable product gates both selectable output phases.
                    for phase, pol in itertools.product((0, 1), repeat=2):
                        bits = [0] * FUSES
                        bits[polarity(mc)] = pol
                        row(bits, 8 * mc, pairs[2] + phase)
                        row(bits, 8 * mc + 1)
                        rows = [str(a) + ('LH'[pol] if a ^ phase else 'Z') for a in (0, 1, 0)]
                        simulate(name, bits, [2, pin], rows, work)
            # Each physical feedback pair: registered feedback is Q-bar and
            # stays valid while its output is disabled; pad feedback reads
            # the applied level of a disabled pin.
            for source in [i for i in range(8) if OUTPUTS[i] in pairs]:
                dest = (source + 1) % 8
                bits = [0] * FUSES
                row(bits, 8 * dest + (dest not in regs), pairs[OUTPUTS[source]])
                if dest not in regs:
                    row(bits, 8 * dest)
                if source in regs:
                    row(bits, 8 * source, pairs[2])
                    rows, src, dst = [], None, None
                    for clock, a, disable in [('C', 0, 0), ('C', 1, 0), ('C', 0, 1), ('0', 1, 0), ('C', 1, 0)]:
                        if clock == 'C':
                            if dest in regs:
                                dst = None if src is None else 1 ^ src
                            src = a
                        if dest in regs:
                            shown = 'Z' if disable else '*' if dst is None else 'HL'[dst]
                        else:
                            shown = 'HL'[1 ^ src]
                        rows.append(f'{clock}{a}{disable}{shown}')
                    simulate(name, bits, [1, 2, 11, OUTPUTS[dest]], rows, work)
                elif dest not in regs:
                    order = ([1] if count else []) + [OUTPUTS[source]] + ([11] if count else []) + [OUTPUTS[dest]]
                    rows = [('0' if count else '') + str(level) + ('0' if count else '') + 'HL'[level]
                            for level in (0, 1, 0)]
                    simulate(name, bits, order, rows, work)

            # Mode bits other than the catalog's zero are rejected, and
            # the fuse count and package are checked.
            bits = [0] * FUSES
            mc = min(regs) if regs else 0
            row(bits, 8 * mc + (mc not in regs), 0)
            if mc not in regs:
                row(bits, 8 * mc)
            for mode in (2048 + 3 * mc, 2049 + 3 * mc):
                changed = bits.copy()
                changed[mode] = 1
                (work / 'test.jed').write_text(jed(changed, name))
                run('csim', ['-fl', '-u', library, name, 'test'], work, 1)
                run('jedcompare', ['test.jed', 'test.jed'], work, 2)
            (work / 'test.jed').write_text(jed(bits[:-1], name))
            run('csim', ['-fl', '-u', library, name, 'test'], work, 1)
            (work / 'test.jed').write_text(jed(bits, name, 24))
            assert 'QP24' in run('jedcompare', ['test.jed', 'test.jed'], work, 2)

            # Equivalence: a contradictory row stays false; a polarity
            # change is a difference. Registers need explicit preloads
            # because their start state is unknown.
            left, right = bits.copy(), bits.copy()
            spare = 8 * mc + 2
            row(right, spare, 0, 1)
            (work / 'left.jed').write_text(jed(left, name))
            (work / 'right.jed').write_text(jed(right, name))
            listing = run('jedcompare', ['--list-state', '-u', library, '-d', name, 'left.jed'], work)
            states = re.findall(r'^(R\d+)=X$', listing, re.M)
            assert len(states) == count, listing
            preload = ['--preload-left', ','.join(s + '=0' for s in states),
                       '--preload-right', ','.join(s + '=0' for s in states)] if states else []
            assert 'Equivalent:' in run('jedcompare', ['--sequential', *preload, '-u', library, '-d', name,
                                                       'left.jed', 'right.jed'], work)
            if states:
                # Without a preload the unknown start state is reported.
                text = run('jedcompare', ['--sequential', '-u', library, '-d', name,
                                          'left.jed', 'left.jed'], work, 2)
                assert 'inconclusive' in text, text
            right = left.copy()
            right[polarity(mc)] ^= 1
            (work / 'right.jed').write_text(jed(right, name))
            assert 'Not equivalent:' in run('jedcompare', ['--sequential', *preload, '-u', library, '-d', name,
                                                           'left.jed', 'right.jed'], work, 1)

            # The generated table fixes both mode bits of every cell to
            # zero, and a library that binds another selector is refused.
            dl, c = work / 'model.dl', work / 'model.c'
            subprocess.run([sys.executable, str(ROOT / 'tools/devcompile.py'),
                            str(ROOT / 'devices/families/native_pal_p16.dev'), '-o', str(dl),
                            '--decoder-output', str(c), '--device', name],
                           check=True, capture_output=True)
            text = c.read_text()
            found = re.search(r'\{"%s", (\d+), UINT64_C\(\d+\), (\d+), (\d+), (pal_v_mode_\d+)\}' % name, text)
            assert found and found.group(1, 2, 3) == (str(FUSES), '20', '8'), text
            body = re.search(r'%s\[\] = \{\n(.*?)\n\};' % found.group(4), text, re.S).group(1)
            modes = [tuple(map(int, m)) for m in re.findall(r'\{(\d+)u?, (\d+)u?, (\d+)u?\}', body)]
            assert modes == [(2048 + 3 * i, 2049 + 3 * i, 0) for i in range(8)], modes
            (work / 'test.jed').write_text(jed(bits, name))
            entry, = catalog.entries(dl.read_bytes())
            parts = catalog.records(entry['image'])
            next(n for n in parts[7] if n[4] == 0)[7] ^= 1
            (work / 'bad.dl').write_bytes(catalog.pack_library([dict(entry, image=binary.image(parts))]))
            for tool, args, code in [('csim', ['-fl', '-u', work / 'bad.dl', name, 'test'], 1),
                                     ('jedcompare', ['-u', work / 'bad.dl', '-d', name,
                                                     'test.jed', 'test.jed'], 2)]:
                assert 'generated PAL V model' in run(tool, args, work, code)
        print(f'PASS: {maps} raw PAL16P8/RP V maps, {checks} checks')


if __name__ == '__main__':
    main()
