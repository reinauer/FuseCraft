#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""TIEPAL10H16ET6 latch, polarity, enable and feedback from raw maps.

TI 1990 Programmable Logic Data Book, pp. 2-445 and 2-446: six latches
of eight products each (rows 0, 256, ..., 1280 for outputs 22, 21, 20,
17, 16 and 15), transparent while /LE is low. The polarity XNOR follows
the latch: an intact fuse (0) gives an active-low output, a blown one (1)
an active-high output. /OE releases the TTL outputs; the latch's Q-bar
feeds the array (true column = Q-bar, complement column = Q) while the
outputs are released. Power-up is not specified.
"""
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

DIP = dict(pins=24, outputs=[22, 21, 20, 17, 16, 15], inputs=list(range(2, 12)),
           gate=23, enable=14)
LCC = dict(pins=28, outputs=[26, 25, 24, 20, 19, 18], inputs=[3, 4, 5, 6, 7, 9, 10, 11, 12, 13],
           gate=27, enable=17)
PROFILES = {'p1016et6': DIP, 'p1016et6lcc': LCC}
FUSES = 1542


def columns(profile):
    """Array column pairs (true, complement) by physical pin."""
    pairs, column = {}, 0
    inputs, outputs = profile['inputs'], profile['outputs']
    # Three inputs, six feedback/input pairs, then the last input.
    order = inputs[:3]
    for i in range(6):
        order += [outputs[i], inputs[3 + i]]
    order += inputs[9:]
    for pin in order:
        pairs[pin] = column
        column += 2
    assert column == 32
    return pairs


def row(bits, index, *literals):
    first = 32 * index
    bits[first:first + 32] = [1] * 32
    for column in literals:
        bits[first + column] = 0


def jed(bits, name, pins):
    return ('\x02' + (f'Device {name}\n' if name else 'raw\n') +
            f'*QF{len(bits)}*QP{pins}*L0 ' + ''.join(map(str, bits)) + '*\x030000\n')


def audit(library):
    """The only record changes: each output's two latch functions swap
    selector values, and the active-high one marks its inverted feedback."""
    names = sorted(PROFILES)
    archive = {e['name']: e['image'] for e in catalog.entries(
        devcompile.compile_directory(ROOT / 'devices', names, hardware=False))}
    default = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    for name in names:
        old, new = catalog.records(archive[name]), catalog.records(default[name])
        assert len(old) == len(new)
        for section, (a, b) in enumerate(zip(old, new)):
            if section != 7:
                assert a == b, (name, section)
                continue
            assert len(a) == len(b)
            changed = 0
            for x, y in zip(a, b):
                if x == y:
                    continue
                assert x[4] == 28 and x[5] in (binary.INVERTED_OUTPUT, binary.NORMAL_OUTPUT), (name, x)
                high = x[5] == binary.NORMAL_OUTPUT
                assert struct.unpack_from('<H', x, 7)[0] == (0 if high else 1)
                assert struct.unpack_from('<H', y, 7)[0] == (1 if high else 0)
                assert x[6] == 0 and y[6] == (1 if high else 0)
                z = bytearray(y)
                z[6:9] = x[6:9]
                assert bytes(z) == bytes(x), (name, x, y)
                changed += 1
            assert changed == 12, (name, changed)


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    audit(library)
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='ecl-et6-') as temp:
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
            profile = PROFILES[name]
            (work / 'test.jed').write_text(jed(bits, name, profile['pins']))
            header = 'ORDER:' + ','.join(f'P{p}' for p in order) + ';\nVECTORS:\n'
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            run('csim', ['-fl', name, 'test'], work)
            wrong = rows.copy()
            last = max(i for i, r in enumerate(wrong) if any(c in 'HL' for c in r))
            pos = max(i for i, c in enumerate(wrong[last]) if c in 'HL')
            wrong[last] = wrong[last][:pos] + 'LH'[wrong[last][pos] == 'L'] + wrong[last][pos + 1:]
            (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', ['-fl', name, 'test'], work, 1)
            maps += 1

        for name, profile in PROFILES.items():
            work = root / name
            work.mkdir()
            pairs = columns(profile)
            outputs, gate, enable = profile['outputs'], profile['gate'], profile['enable']
            dedicated = profile['inputs']
            # Every product row, dedicated input, literal phase and polarity:
            # LE low follows the sum, LE high holds it, /OE high releases.
            for mc, index, phase, polarity in itertools.product(range(6), range(8), (0, 1), (0, 1)):
                source = dedicated[(mc + index) % len(dedicated)]
                bits = [0] * FUSES
                bits[1536 + mc] = polarity
                row(bits, 8 * mc + index, pairs[source] + phase)

                def shown(q):
                    return 'LH'[q if polarity else 1 - q]
                rows = []
                q = None
                for le, oe, a in [(1, 0, 0), (0, 0, 0), (0, 0, 1), (1, 0, 0),
                                  (1, 1, 1), (0, 1, 0), (1, 0, 1), (0, 0, 1)]:
                    if le == 0:
                        q = a ^ phase
                    value = 'X' if q is None else ('Z' if oe else shown(q))
                    rows.append(f'{le}{oe}{a}{value}')
                simulate(name, bits, [gate, enable, source, outputs[mc]], rows, work)
            # Feedback of every latch into the next one in both literal
            # phases. The latch keeps feeding the array while /OE releases
            # all outputs; the feedback is Q-bar on the true column.
            for src, phase, spol, dpol in itertools.product(range(6), (0, 1), (0, 1), (0, 1)):
                dest = (src + 1) % 6
                bits = [0] * FUSES
                bits[1536 + src], bits[1536 + dest] = spol, dpol
                row(bits, 8 * src, pairs[dedicated[0]])
                row(bits, 8 * dest, pairs[outputs[src]] + phase)
                rows = []
                for le, oe, a in [(0, 0, 0), (0, 0, 1), (1, 1, 0), (0, 1, 0), (1, 0, 1), (0, 0, 1)]:
                    sq = a
                    # Settle the transparent pair: source first, then dest.
                    if le == 0:
                        state_s = sq
                        state_d = (1 - state_s) ^ phase
                    so = 'Z' if oe else 'LH'[state_s if spol else 1 - state_s]
                    do = 'Z' if oe else 'LH'[state_d if dpol else 1 - state_d]
                    rows.append(f'{le}{oe}{a}{so}{do}')
                simulate(name, bits, [gate, enable, dedicated[0], outputs[src], outputs[dest]],
                         rows, work)
            # Compiled designs: both declared polarities and the feedback of
            # each, with ABS and JEDEC simulation of the same vectors.
            a, b = dedicated[0], dedicated[1]
            q = outputs
            (work / 'design.pld').write_text(
                f'Name design;\nDevice {name};\nPin {a} = a;\nPin {b} = b;\n'
                f'Pin {gate} = le;\nPin {enable} = oe;\n'
                f'Pin {q[0]} = q0;\nPin {q[1]} = !q1;\nPin {q[2]} = q2;\nPin {q[3]} = !q3;\n'
                f'Pin {q[4]} = q4;\nPin {q[5]} = !q5;\n'
                'q0.l = a;\nq1.l = b;\nq2.l = q0;\nq3.l = q1;\nq4.l = !q1;\nq5.l = !q0;\n')
            run('cupl', ['-jax', 'design'], work)
            # Polarity selectors: blown (1) for the active-high outputs.
            fuses = (work / 'design.jed').read_text()
            assert '*L01536 101010' in fuses, fuses
            rows = []
            for le, oe, va, vb in [(0, 0, 0, 0), (0, 0, 1, 0), (0, 0, 1, 1), (1, 0, 0, 0),
                                   (1, 1, 0, 1), (0, 1, 0, 1), (1, 0, 1, 0)]:
                if le == 0:
                    l0, l1 = va, vb
                    l2, l3, l4, l5 = l0, l1, 1 - l1, 1 - l0
                # Test values are logical: !q1 shows H when its pin is low.
                shown = ''.join('Z' if oe else 'LH'[v] for v in (l0, l1, l2, l3, l4, l5))
                rows.append(f'{le}{oe}{va}{vb}{shown}')
            (work / 'design.si').write_text(
                f'Name design;\nDevice {name};\nORDER: le, oe, a, b, q0, q1, q2, q3, q4, q5;\n'
                'VECTORS:\n' + '\n'.join(rows) + '\n')
            for flags in ('-l', '-fl'):
                run('csim', [flags, name, 'design'], work)
            # The feedback of an active-high output is its latch, not its
            # complement: a changed q2 expectation must fail.
            text = (work / 'design.si').read_text()
            (work / 'design.si').write_text(text[:-5] + 'LH'[text[-5] == 'L'] + text[-4:])
            for flags in ('-l', '-fl'):
                assert 'user expected' in run('csim', [flags, name, 'design'], work, 1)
            # Equivalence: a changed contradictory row stays false; the
            # polarity of a used output is distinguished.
            left = [0] * FUSES
            row(left, 0, pairs[dedicated[0]])
            right = left.copy()
            right[32 * 3 + 5] = 1
            for bits_name, bits in (('left', left), ('right', right)):
                (work / f'{bits_name}.jed').write_text(jed(bits, name, profile['pins']))
            # Power-up is unspecified: without preloads the proof is
            # inconclusive; known latch preloads decide it.
            unknown = run('jedcompare', ['--sequential', 'left.jed', 'right.jed'], work, 2)
            assert 'inconclusive' in unknown, unknown
            states = run('jedcompare', ['--sequential', '--list-state', 'left.jed'], work)
            assert all(f'L{pin}' in states for pin in outputs), states
            known = ','.join(f'L{pin}=0' for pin in outputs)
            preload = ['--sequential', '--preload-left', known, '--preload-right', known]
            assert 'Equivalent' in run('jedcompare', [*preload, 'left.jed', 'right.jed'], work)
            right = left.copy()
            right[1536] ^= 1
            (work / 'right.jed').write_text(jed(right, name, profile['pins']))
            run('jedcompare', [*preload, 'left.jed', 'right.jed'], work, 1)
            # The exact package and fuse count are required.
            (work / 'test.jed').write_text(jed(left[:-1], name, profile['pins']))
            run('csim', ['-fl', name, 'test'], work, 1)
            other = 'p1016et6lcc' if name == 'p1016et6' else 'p1016et6'
            (work / 'test.jed').write_text(jed(left, other, profile['pins']))
            assert 'QP' in run('jedcompare', ['test.jed', 'test.jed'], work, 2)
    print(f'PASS: {maps} raw ET6 maps, {checks} checks')


if __name__ == '__main__':
    main()
