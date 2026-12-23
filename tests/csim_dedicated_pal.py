#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL16LD8/HD8 dedicated outputs, all eight terms and physical feedback."""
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
    with tempfile.TemporaryDirectory(prefix='dedicated-pal-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(work, order, vectors, flags='-fl'):
            header = 'ORDER:' + ','.join(map(str, order)) + ';\nVECTORS:\n'
            si = work / 'test.si'
            si.write_text(header + '\n'.join(vectors) + '\n')
            text = run('csim', [flags, '-u', library, 'test'], work)
            assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors), text
            wrong = vectors.copy()
            wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
            si.write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', [flags, '-u', library, 'test'], work, 1)

        # AMD Programmable Array Logic Handbook (1984), pp.2-13 and 2-15.
        # Ten dedicated inputs, six feedback taps, eight terms per output.
        columns = [2, 1, 3, 18, 4, 17, 5, 16, 6, 15, 7, 14, 8, 13, 9, 11]
        inputs = [p for p in columns if p < 12]
        outputs = list(range(19, 11, -1))
        for name, inverse in (('p16ld8', 1), ('p16hd8', 0)):
            work = root / name
            work.mkdir()

            def row(bits, index, *literals):
                bits[index*32:(index+1)*32] = [1]*32
                for literal in literals:
                    bits[index*32+literal] = 0

            def write_map(bits, filename='test.jed', device=name, qp=20):
                title = f'Device {device}\n' if device else 'raw\n'
                (work / filename).write_text(f'\x02{title}*QF{len(bits)}*QP{qp}*L0 ' +
                                             ''.join(map(str, bits)) + '*\x030000\n')

            # Every product row and both literals of every dedicated input.
            # The first row is data, just like the seventh and eighth rows.
            for index, pin, complement in itertools.product(range(64), inputs, (0, 1)):
                bits = [0]*2048
                row(bits, index, 2*columns.index(pin)+complement)
                write_map(bits)
                vectors = []
                for value in (0, 1, 0):
                    shown = ''.join('LH'[inverse ^ ((value ^ complement) if mc == index//8 else 0)]
                                    for mc in range(8))
                    vectors.append(str(value) + shown)
                simulate(work, ['P'+str(p) for p in [pin, *outputs]], vectors)

            # Read each of the six continuously driven output feedback taps.
            for source in range(1, 7):
                dest = (source+1) % 8
                for complement in (0, 1):
                    bits = [0]*2048
                    row(bits, source*8, 0)
                    row(bits, dest*8+7, 2*columns.index(outputs[source])+complement)
                    write_map(bits)
                    vectors = [str(a) + 'LH'[inverse ^ a] + 'LH'[a ^ complement]
                               for a in (0, 1, 0)]
                    simulate(work, ['P2', 'P'+str(outputs[source]), 'P'+str(outputs[dest])], vectors)
                    # Relocating a product term preserves a feedback network.
                    moved = bits.copy()
                    moved[source*256+32:source*256+64] = moved[source*256:source*256+32]
                    moved[source*256:source*256+32] = [0]*32
                    write_map(moved, 'moved.jed')
                    assert 'Equivalent:' in run('jedcompare', ['--sequential', 'test.jed', 'moved.jed'], work)

            # Constants and contradictory products are not output enables.
            for literals, value in (((), 1), ((0, 1), 0)):
                bits = [0]*2048
                for mc in range(8):
                    row(bits, mc*8, *literals)
                write_map(bits)
                simulate(work, ['P2', *['P'+str(p) for p in outputs]],
                         [str(a) + 'LH'[inverse ^ value]*8 for a in (0, 1)])

            bits = [0]*2048
            row(bits, 0, 0)
            write_map(bits)
            write_map(bits, 'same.jed')
            assert 'Equivalent:' in run('jedcompare', ['test.jed', 'same.jed'], work)
            row(bits, 0, 1)
            write_map(bits, 'different.jed')
            assert 'Not equivalent' in run('jedcompare', ['test.jed', 'different.jed'], work, 1)
            listing = run('jedcompare', ['--list-state', 'test.jed'], work)
            assert '(no storage)' in listing, listing
            write_map(bits, qp=24)
            assert 'QP24' in run('jedcompare', ['test.jed', 'test.jed'], work, 2)
            write_map(bits[:-1])
            assert '2047 fuses' in run('csim', ['-fl', '-u', library, 'test'], work, 1)
            write_map(bits, device='')
            assert 'device name' in run('csim', ['-fl', '-u', library, 'test'], work, 1)

            # Compile eight distinct terms without minimization and compare
            # absolute simulation with JEDEC readback at every output.
            for mc, output in enumerate(outputs):
                declared = ('!' if inverse else '') + 'q'
                source = f'Name test; Device {name}; pin {output}={declared};'
                for index, pin in enumerate(inputs[:8]):
                    source += f'pin {pin}=a{index};'
                source += 'q=' + '#'.join(f'a{i}' for i in range(8)) + ';'
                (work / 'test.pld').write_text(source)
                run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
                order = [f'a{i}' for i in range(8)] + ['q']
                vectors = ['00000000L'] + [''.join('1' if i == bit else '0' for i in range(8))+'H'
                                           for bit in range(8)]
                for flags in ('-l', '-fl'):
                    simulate(work, order, vectors, flags)
                (work / 'test.pld').unlink()
    print(f'PASS: {checks} dedicated-output PAL fuse, feedback and compiled checks')


if __name__ == '__main__':
    main()
