#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL16P8/RP row, polarity, startup and feedback equations from raw maps."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from devlang import catalog

# AMD 1988 PAL Device Handbook, pp. 5-17 and 5-22 through 5-25.
# p16p8h is the catalog's revision 07 PAL16P8 entry; it has the same
# hardware, including the polarity selector sense.
NAMES = {'p16p8': 0, 'p16p8h': 0, 'p16rp4': 4, 'p16rp6': 6, 'p16rp8': 8}
OUTPUTS = list(range(19, 11, -1))


def registered(count):
    return set(range((8 - count) // 2, (8 + count) // 2))


def columns(count):
    pairs = {pin: 4 * (pin - 2) for pin in range(2, 10)}
    if not count:
        pairs.update({1: 2, 11: 30})
    pairs.update({OUTPUTS[i]: 4 * i + 2 for i in range(8) if count or i not in (0, 7)})
    return pairs


def row(bits, index, *literals):
    first = 32 * index
    bits[first:first + 32] = [1] * 32
    for column in literals:
        bits[first + column] = 0


def jed(bits, name=None):
    return ('\x02' + (f'Device {name}\n' if name else 'raw\n') +
            f'*QF{len(bits)}*QP20*L0 ' + ''.join(map(str, bits)) + '*\x030000\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    entries = {e['name']: e for e in catalog.entries(library.read_bytes())}
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='pal16rp-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(name, bits, order, rows, work):
            nonlocal maps
            (work / 'test.jed').write_text(jed(bits, name))
            header = 'ORDER:' + ','.join(f'P{p}' for p in order) + ';\nVECTORS:\n'
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            run('csim', ['-fl', '-u', library, name, 'test'], work)
            wrong = rows.copy()
            pos = max(i for i, value in enumerate(wrong[-1]) if value in 'HL')
            wrong[-1] = wrong[-1][:pos] + ('H' if wrong[-1][pos] == 'L' else 'L') + wrong[-1][pos + 1:]
            (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', ['-fl', '-u', library, name, 'test'], work, 1)
            maps += 1

        for name, count in NAMES.items():
            work = root / name
            work.mkdir()
            regs = registered(count)
            pairs = columns(count)
            for mc, pin in enumerate(OUTPUTS):
                data_rows = range(8 * mc + (mc not in regs), 8 * mc + 8)
                for index, phase, polarity in itertools.product(data_rows, (0, 1), (0, 1)):
                    source = 2 + index % 8
                    bits = [0] * 2056
                    bits[2048 + mc] = polarity
                    row(bits, index, pairs[source] + phase)
                    if mc in regs:
                        state = 0
                        vectors = []
                        for clock, a, disable in [('0', 0, 0), ('C', 0, 0), ('0', 1, 0),
                                                  ('C', 1, 1), ('0', 1, 0), ('C', 0, 0)]:
                            if clock == 'C':
                                state = a ^ phase ^ polarity
                            vectors.append(f'{clock}{a}{disable}' + ('Z' if disable else 'HL'[state]))
                        simulate(name, bits, [1, source, 11, pin], vectors, work)
                    else:
                        row(bits, 8 * mc)
                        simulate(name, bits, [source, pin], [str(a) + 'HL'[a ^ phase ^ polarity] for a in (0, 1, 0)], work)
                if mc not in regs:
                    # Each enable product gates both selectable output phases.
                    for phase, polarity in itertools.product((0, 1), repeat=2):
                        bits = [0] * 2056
                        bits[2048 + mc] = polarity
                        row(bits, 8 * mc, pairs[2] + phase)
                        row(bits, 8 * mc + 1)
                        rows = [str(a) + ('LH'[polarity] if a ^ phase else 'Z') for a in (0, 1, 0)]
                        rows.append(str(1 ^ phase) + 'LH'[polarity])
                        simulate(name, bits, [2, pin], rows, work)
            if not count:
                # P1 and P11 replace the outer cells' feedback columns.
                # P2 also exercises the data row next to the OE product.
                for mc, source, phase, polarity in itertools.product(range(8), (1, 2, 11), (0, 1), (0, 1)):
                    bits = [0] * 2056
                    bits[2048 + mc] = polarity
                    row(bits, 8 * mc)
                    row(bits, 8 * mc + 1, pairs[source] + phase)
                    simulate(name, bits, [source, OUTPUTS[mc]],
                             [str(a) + 'HL'[a ^ phase ^ polarity] for a in (0, 1, 0)], work)
            # Each physical feedback pair. Registered feedback stays at
            # Q-bar while its output is disabled; an inactive I/O uses the
            # externally applied pad level instead.
            for source in [i for i in range(8) if OUTPUTS[i] in pairs]:
                dest = (source + 1) % 8
                for phase, polarity in itertools.product((0, 1), repeat=2):
                    bits = [0] * 2056
                    bits[2048 + dest] = polarity
                    row(bits, 8 * dest + (dest not in regs), pairs[OUTPUTS[source]] + phase)
                    if dest not in regs:
                        row(bits, 8 * dest)
                    if source in regs:
                        row(bits, 8 * source, pairs[2])
                        raw_source = raw_dest = 0
                        rows = []
                        for clock, a, disable in [('0', 0, 0), ('C', 1, 0), ('C', 0, 1), ('0', 1, 0), ('C', 1, 0)]:
                            if clock == 'C':
                                raw_dest = (1 ^ raw_source) ^ phase ^ polarity
                                raw_source = a
                            value = raw_dest if dest in regs else (1 ^ raw_source) ^ phase ^ polarity
                            rows.append(f'{clock}{a}{disable}' + ('Z' if disable and dest in regs else 'HL'[value]))
                        simulate(name, bits, [1, 2, 11, OUTPUTS[dest]], rows, work)
                    else:
                        state = 0
                        rows = []
                        for clock, external in [('0', 0), ('C', 0), ('C', 1), ('0', 0), ('C', 0)]:
                            if clock == 'C':
                                state = external ^ phase ^ polarity
                            value = state if dest in regs else external ^ phase ^ polarity
                            rows.append((clock if count else '') + str(external) + ('0' if count else '') + 'HL'[value])
                        simulate(name, bits, ([1] if count else []) + [OUTPUTS[source]] + ([11] if count else []) + [OUTPUTS[dest]], rows, work)
            # A changed contradictory row remains false. The polarity
            # mutation changes a used output and must be distinguished.
            left = [0] * 2056
            mc = min(regs) if regs else 0
            row(left, 8 * mc + (mc not in regs), 0)
            if mc not in regs:
                row(left, 8 * mc)
            right = left.copy()
            right[8 * mc * 32 + 32] ^= 1
            if mc not in regs:
                right = left.copy()
                right[(8 * mc + 2) * 32] = 1
            (work / 'left.jed').write_text(jed(left, name))
            (work / 'right.jed').write_text(jed(right, name))
            run('jedcompare', ['--sequential', 'left.jed', 'right.jed'], work)
            right = left.copy()
            right[2048 + mc] ^= 1
            (work / 'right.jed').write_text(jed(right, name))
            run('jedcompare', ['--sequential', 'left.jed', 'right.jed'], work, 1)
            (work / 'test.jed').write_text(jed(left))
            run('csim', ['-fl', 'test'], work, 1)
            (work / 'test.jed').write_text(jed(left, name).replace('QP20', 'QP24'))
            assert 'QP24' in run('jedcompare', ['test.jed', 'test.jed'], work, 2)
            (work / 'test.jed').write_text(jed(left[:-1], name))
            run('csim', ['-fl', '-u', library, name, 'test'], work, 1)
            alias = name + 'lcc'
            other_library = work / 'other.dl'
            other_library.write_bytes(catalog.pack_library([
                dict(entries[name], name=alias)]))
            (work / 'test.jed').write_text(jed(left, alias))
            result = run('csim', ['-fl', '-u', other_library, alias, 'test'], work, 1)
            assert 'cannot be simulated from a JEDEC file' in result, result
        print(f'PASS: {maps} raw PAL16P8/RP maps, {checks} checks')


if __name__ == '__main__':
    main()
