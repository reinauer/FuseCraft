#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""M16V8 catalog modes, interleaved routing and sequential behavior."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='m16v8-') as tmp:
        root = Path(tmp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(work, order, vectors, flags='-fl', device=None, directives=''):
            header = directives + 'ORDER:' + ','.join(map(str, order)) + ';\nVECTORS:\n'
            si = work / 'test.si'
            si.write_text(header + '\n'.join(vectors) + '\n')
            args = [flags, '-u', library, *([device] if device else []), 'test']
            text = run('csim', args, work)
            assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors), text
            wrong = vectors.copy()
            assert wrong[-1][-1] in 'LH'
            wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
            si.write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', args, work, 1)

        def blank(mode):
            bits = [0] * 3136
            for row in range(64):
                bits[row*48 + 32:(row+1)*48] = [1] * 16
            for start in (3072, 3080, 3088, 3112):
                bits[start:start+8] = [1] * 8
            if mode == 's':
                for mc in range(8):
                    bits[3096+mc] = bits[3112+mc] = int(mc not in (3, 4))
            elif mode == 'r':
                bits[3104:3112] = [1] * 8
            return bits

        def cell(bits, mode, mc, registered=False, inverse=0):
            if mode == 's':
                bits[3096+mc] = bits[3112+mc] = 0
            elif mode == 'c':
                bits[3104+mc] = int(mc not in (0, 7))
            else:
                bits[3096+mc] = int(registered)
            bits[(3072 if registered else 3080)+mc] = inverse if registered else 1-inverse

        def row(bits, index, *literals, target=None, registered=False):
            bits[index*48:(index+1)*48] = [1] * 48
            for literal in literals:
                bits[index*48 + literal] = 0
            if target is not None:
                bits[index*48 + (32 if registered else 40) + target] = 0

        def write_map(work, bits, file='test.jed', qp=20, device=''):
            title = f'Device {device}\n' if device else 'raw\n'
            (work / file).write_text(f'\x02{title}*QF{len(bits)}*QP{qp}*L0 ' +
                                    ''.join(map(str, bits)) + '*\x030000\n')

        # Every row and every input column, including externally driven
        # disabled I/O pads. Construct the AND and OR planes independently.
        for mode in ('s', 'c', 'r'):
            inputs = {4*i: i+2 for i in range(8)}
            feedback = [1, 19, 18, 17, 14, 13, 12, 11] if mode == 's' else (
                [1, 18, 17, 16, 15, 14, 13, 11] if mode == 'c' else list(range(19, 11, -1)))
            inputs.update({4*i+2: p for i, p in enumerate(feedback)})
            work = root / f'raw-{mode}'
            work.mkdir()
            for mc, term, (column, pin) in itertools.product(
                    range(8), range(8) if mode == 's' else range(1, 8), inputs.items()):
                if pin == 19-mc:
                    continue
                inverse = (mc + term + column) % 2
                bits = blank(mode)
                cell(bits, mode, mc)
                if mode != 's':
                    row(bits, mc*8)
                row(bits, mc*8+term, column+inverse, target=mc)
                write_map(work, bits)
                vectors = [str(a) + 'LH'[a ^ inverse] for a in (0, 1, 0)]
                simulate(work, [f'P{pin}', f'P{19-mc}'], vectors)
            # Both literal senses and polarities, constant sums, empty OR
            # sums, and contradictory AND terms must all remain distinct.
            for mc, inverse, literals in itertools.product(
                    range(8), (0, 1), ((), (0,), (1,), (0, 1))):
                bits = blank(mode)
                cell(bits, mode, mc, inverse=inverse)
                if mode != 's':
                    row(bits, mc*8)
                term = mc*8 + int(mode != 's')
                row(bits, term, *literals, target=mc)
                write_map(work, bits)
                values = [int(all(a == int(c == 0) for c in literals)) ^ inverse for a in (0, 1)]
                simulate(work, ['P2', f'P{19-mc}'], [str(a)+'LH'[values[a]] for a in (0, 1)])
                bits[term*48 + 40+mc] = 1  # live AND term, disconnected OR
                write_map(work, bits)
                simulate(work, ['P2', f'P{19-mc}'], [str(a)+'LH'[inverse] for a in (0, 1)])

        # Registers start with raw Q=0. Exercise both polarities, feedback
        # through an observer, global OE and state changes while disabled.
        work = root / 'raw-registers'
        work.mkdir()
        for mc, inverse in itertools.product(range(8), (0, 1)):
            other = (mc+1) % 8
            bits = blank('r')
            cell(bits, 'r', mc, registered=True, inverse=inverse)
            cell(bits, 'r', other)
            row(bits, mc*8, 0, target=mc, registered=True)
            row(bits, other*8)
            row(bits, other*8+1, mc*4+2, target=other)
            write_map(work, bits)
            q = 1
            vectors = []
            for clock, a, disable in [('0', 0, 0), ('C', 0, 0), ('0', 1, 0),
                                       ('C', 1, 1), ('0', 0, 0), ('C', 0, 1), ('0', 1, 0)]:
                if clock == 'C':
                    q = a ^ inverse
                vectors.append(f'{clock}{a}{disable}' + ('Z' if disable else 'LH'[q]) + 'LH'[q])
            simulate(work, ['P1', 'P2', 'P11', f'P{19-mc}', f'P{19-other}'], vectors)

        work = root / 'proofs'
        work.mkdir()
        for mode, registered in (('s', False), ('c', False), ('r', False), ('r', True)):
            bits = blank(mode)
            for mc in range(8):
                cell(bits, mode, mc, registered=registered, inverse=mc % 2)
                if mode != 's' and not registered:
                    row(bits, mc*8)
                row(bits, mc*8+1, 0, target=mc, registered=registered)
            write_map(work, bits, 'left.jed')
            for mc in range(8):
                bits[(mc*8+1)*48:(mc*8+2)*48] = [1] * 48
                row(bits, mc*8+7, 0, target=mc, registered=registered)
            write_map(work, bits[:3120], 'right.jed')
            args = ['--sequential'] if registered else []
            assert 'Equivalent:' in run('jedcompare', [*args, 'left.jed', 'right.jed'], work)
            for name in ('m16v8a', 'm16v8a'+mode):
                assert 'Equivalent:' in run('jedcompare', [*args, '-d', name, 'left.jed', 'right.jed'], work)
            if registered:
                listing = run('jedcompare', ['--list-state', 'left.jed'], work)
                states = re.findall(r'^(R\d+)=0$', listing, re.M)
                assert set(states) == {f'R{p}' for p in range(12, 20)}, listing
                preload = ','.join(s+'=init_'+s for s in states)
                text = run('jedcompare', [*args, '--preload-left', preload, '--preload-right', preload,
                                          'left.jed', 'right.jed'], work)
                assert '256 initial assignments' in text, text
                text = run('jedcompare', [*args, '--preload-left', 'R19=0', '--preload-right', 'R19=1',
                                          'left.jed', 'left.jed'], work, 1)
                assert 'Shortest input trace: 1 step' in text, text
            bits[3072 if registered else 3080] ^= 1
            write_map(work, bits, 'right.jed')
            assert 'Not equivalent' in run('jedcompare', [*args, 'left.jed', 'right.jed'], work, 1)

        # A term routed only to the inactive sum must not consume an
        # input or introduce an irrelevant feedback dependency.
        for mode, registered in (('s', False), ('c', False), ('r', False), ('r', True)):
            bits = blank(mode)
            cell(bits, mode, 0, registered=registered)
            if mode != 's' and not registered:
                row(bits, 0)
            row(bits, 1, 0, target=0, registered=not registered)
            write_map(work, bits, 'left.jed')
            bits[48] = 1
            write_map(work, bits, 'right.jed')
            args = ['--sequential'] if registered else []
            text = run('jedcompare', [*args, 'left.jed', 'right.jed'], work)
            assert 'Equivalent:' in text, text
            counts = re.findall(r', (\d+) used inputs', text)
            assert len(counts) == 2 and counts[0] == counts[1], text

        # Fault IDs address physical 48-bit rows, never the synthetic
        # false row appended by the decoder for an empty OR sum.
        for mc in range(8):
            bits = blank('s')
            cell(bits, 's', mc)
            term = mc*8+7
            row(bits, term, 0, 1, target=mc)
            write_map(work, bits)
            simulate(work, [f'P{19-mc}'], ['L'])
            simulate(work, [f'P{19-mc}'], ['H'], directives=f'STUCKH {term*48};\n')
            row(bits, term, target=mc)
            write_map(work, bits)
            simulate(work, [f'P{19-mc}'], ['L'], directives=f'STUCKL {term*48};\n')
        (work / 'test.si').write_text('STUCKH 3072;\nORDER:P12;\nVECTORS:L\n')
        assert 'bad fault id' in run('csim', ['-f', 'test'], work, 1)

        # Configuration and unknown routing must fail explicitly instead
        # of producing a proof after silently discarding relevant bits.
        bits = blank('c')
        cell(bits, 'c', 0)
        row(bits, 0)
        row(bits, 1, 0, target=0)
        write_map(work, bits)
        for name in ('m16v8as', 'm16v8ar'):
            run('jedcompare', ['-d', name, 'test.jed', 'test.jed'], work, 2)
        for location, message in ((3088, 'mode'), (48+41, 'routing'), (40, 'routing')):
            bad = bits.copy()
            bad[location] = 0
            write_map(work, bad)
            text = run('jedcompare', ['test.jed', 'test.jed'], work, 2)
            assert message in text, text
        write_map(work, bits, qp=24)
        assert 'QP24' in run('jedcompare', ['test.jed', 'test.jed'], work, 2)
        write_map(work, bits[:-1])
        assert 'fuses' in run('jedcompare', ['-d', 'm16v8ac', 'test.jed', 'test.jed'], work, 2)

        for name, mc, low, inverse, registered in itertools.product(
                ('m16v8a', 'm16v8as', 'm16v8ac', 'm16v8ar'), range(8), (0, 1), (0, 1), (False, True)):
            if registered and name in ('m16v8as', 'm16v8ac'):
                continue
            work = root / f'{name}-{mc}-{low}-{inverse}-{registered}'
            work.mkdir()
            source = (f'Name test; Device {name}; pin 1=clk; pin 2=a; pin 3=en; '
                      f'pin 11=disable; pin {19-mc}={"!" if low else ""}q;\n')
            source += f'q{".d" if registered else ""}={"!" if inverse else ""}a;\n'
            enabled = not registered and name in ('m16v8ac', 'm16v8ar')
            if enabled:
                source += 'q.oe=en;\n'
            (work / 'test.pld').write_text(source)
            run('cupl', ['-jaxm1', '-u', library, 'test.pld'], work)
            state, vectors = 1-low, []
            for clock, a, en, disable in [('0', 0, 1, 0), ('C', 0, 1, 0), ('0', 1, 0, 0),
                                           ('C', 1, 1, 1), ('0', 0, 0, 0), ('C', 0, 1, 0)]:
                if clock == 'C':
                    state = a ^ inverse
                shown = 'Z' if disable else 'LH'[state]
                if not registered:
                    clock = '0'
                    shown = 'Z' if enabled and not en else 'LH'[a ^ inverse]
                vectors.append(f'{clock}{a}{en}{disable}' + shown)
            for flags in ('-l', '-fl'):
                simulate(work, ['clk', 'a', 'en', 'disable', 'q'], vectors, flags)

    print(f'PASS: {checks} M16V8 simulation and equivalence checks')


if __name__ == '__main__':
    main()
