#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""RA8 fuse rows, asynchronous controls and physical feedback oracles."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from devlang import binary, catalog

PACKAGES = {'p16ra8': tuple(range(21))}


def row(bits, index, *columns):
    bits[index*32:(index+1)*32] = [1]*32
    for col in columns:
        bits[index*32+col] = 0


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='ra8-jed-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == expected, (args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(order, vectors, flag='-fl', negative=True):
            si = work / 'test.si'
            header = 'ORDER:' + ','.join(order) + ';\nVECTORS:\n'
            si.write_text(header + '\n'.join(vectors) + '\n')
            result = run('csim', [flag, '-u', library, 'test'])
            assert len(re.findall(r'^\d{4}:', result, re.M)) == len(vectors)
            if negative:
                wrong = vectors.copy()
                wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] != 'H' else 'L')
                si.write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', [flag, '-u', library, 'test'], 1)
                si.write_text(header + '\n'.join(vectors) + '\n')

        for name, mapping in PACKAGES.items():
            pin = lambda p: mapping[p]
            count = 2056
            pins = 20
            def write_map(bits, filename='test.jed', title=name, qp=pins):
                label = f'Device {title}\n' if title else 'raw\n'
                (work / filename).write_text(f'\x02{label}*QF{len(bits)}*QP{qp}*L0 ' +
                    ''.join(map(str, bits)) + '*\x030000\n')
            def order(*numbers):
                return [f'P{pin(p)}' for p in numbers]

            # The 64x32 array has OE, CK, AR, AP then four data rows
            # per macrocell. Eight XOR bits follow the array at fuse 2048.
            for mc, polarity in itertools.product(range(8), (0, 1)):
                bits = [0]*count
                bits[2048+mc] = polarity
                for offset, col in enumerate((28, 16, 20, 24)):
                    row(bits, mc*8+offset, col)
                for offset, col in enumerate((0, 4, 8, 12), 4):
                    row(bits, mc*8+offset, col)
                write_map(bits)
                vectors = []
                raw, previous = 0, 0
                for reset, preset in ((0,0), (1,0), (0,1), (1,1), (1,0), (0,0)):
                    for data in (0,1,2,4,8,15,0):
                        for clock in (0,1,0):
                            d = int(bool(data)) ^ polarity
                            if reset and preset:
                                raw = None
                                output = 1-d
                            else:
                                if reset:
                                    raw = 0
                                elif preset:
                                    raw = 1
                                elif clock and not previous:
                                    raw = d
                                output = None if raw is None else 1-raw
                            previous = clock
                            for en, off in ((1,0), (0,0), (1,1), (1,0)):
                                shown = 'Z' if not en or off else 'X' if output is None else 'LH'[output]
                                vectors.append(str(clock) + ''.join(str((data>>i)&1) for i in range(4)) +
                                               f'{reset}{preset}{en}{off}' + shown)
                simulate(order(6,2,3,4,5,7,8,9,11,19-mc), vectors)

                # A permanently bypassed cell has no live register state.
                for control in (2,3):
                    row(bits, mc*8+control)
                write_map(bits)
                vectors = [f'0{a}0000010'+'LH'[1 ^ a ^ polarity] for a in (0,1,0)]
                simulate(order(6,2,3,4,5,7,8,9,11,19-mc), vectors)
                run('jedcompare', ['test.jed', 'test.jed'])
                changed = bits.copy()
                changed[2048+mc] ^= 1
                write_map(changed, 'other.jed')
                assert 'Not equivalent:' in run('jedcompare', ['test.jed', 'other.jed'], 1)

            for mc, term, source, inverse, polarity in itertools.product(
                    range(8), range(4), range(2, 10), (0, 1), (0, 1)):
                bits = [0] * count
                bits[2048 + mc] = polarity
                for control in (0, 2, 3):
                    row(bits, 8 * mc + control)
                row(bits, 8 * mc + 4 + term, 4 * (source - 2) + inverse)
                write_map(bits)
                simulate(order(source, 11, 19 - mc),
                         [f'{value}0' + 'LH'[1 ^ value ^ inverse ^ polarity]
                          for value in (0, 1, 0)])

            # All true/complement dedicated-input and physical-pad columns.
            columns = [p for pair in zip(range(2,10), range(19,11,-1)) for p in pair]
            for src, inverse in itertools.product(columns, (0,1)):
                target = 18 if src == 19 else 19
                mc = 19-target
                bits = [0]*count
                row(bits, mc*8)
                row(bits, mc*8+2)
                row(bits, mc*8+3)
                row(bits, mc*8+4, 2*columns.index(src)+inverse)
                write_map(bits)
                simulate(order(src,11,target), [f'{v}0'+'LH'[1 ^ v ^ inverse] for v in (0,1,0)])

            # A disabled registered pad reads an explicit external input,
            # not its stored Q. Its independently enabled observer stays live.
            for mc, polarity, inverse in itertools.product(range(8),(0,1),(0,1)):
                observer = (mc+1)%8
                bits = [0]*count
                bits[2048+mc] = polarity
                row(bits, mc*8, 28)
                row(bits, mc*8+1, 16)
                row(bits, mc*8+4, 0)
                row(bits, observer*8)
                row(bits, observer*8+2)
                row(bits, observer*8+3)
                row(bits, observer*8+4, mc*4+2+inverse)
                write_map(bits)
                vectors = []
                for a in (0,1,0):
                    for en in (1,0,1):
                        pad = 1 ^ a ^ polarity
                        external = 1-pad
                        shown = 'LH'[pad] if en else str(external)
                        feedback = pad if en else external
                        vectors.append(f'C{a}{en}0'+shown+'LH'[1 ^ feedback ^ inverse])
                simulate(order(6,2,9,11,19-mc,19-observer), vectors)

            result = run('jedcompare', ['--sequential','test.jed','test.jed'], 2)
            assert 'inconclusive' in result.lower(), result

            # Parallel preload loads raw Q from the inverted physical pad,
            # independently of the XOR fuse. Outputs are disabled for loading.
            bits = [0]*count
            for mc in range(8):
                bits[2048+mc] = mc%2
                row(bits,mc*8)
                row(bits,mc*8+1,16)
                row(bits,mc*8+4,0)
            write_map(bits)
            preload = ''.join(str(mc%2) for mc in range(8))
            vectors = ['1000'+'H'*8, '0001'+preload,
                       '1000'+''.join('LH'[mc%2] for mc in range(8)),
                       '1C00'+''.join('LH'[1 ^ (mc%2)] for mc in range(8))]
            simulate(order(1,6,2,11,*range(19,11,-1)),vectors)

            # Register proof starts from raw-Q-low or explicit preload states.
            bits = [0]*count
            row(bits,0)
            row(bits,1,16)
            row(bits,4,0)
            write_map(bits)
            run('jedcompare', ['--sequential','test.jed','test.jed'])
            assert f'R{pin(19)}=0' in run('jedcompare', ['--list-state','test.jed'])
            run('jedcompare', ['--sequential', '--preload-left', f'R{pin(19)}=s',
                '--preload-right', f'R{pin(19)}=s', 'test.jed','test.jed'])
            assert 'Not equivalent:' in run('jedcompare', ['--sequential',
                '--preload-left', f'R{pin(19)}=0', '--preload-right', f'R{pin(19)}=1',
                'test.jed','test.jed'], 1)
            # Unknown storage after dynamic bypass must not yield a proof.
            row(bits,2,20)
            row(bits,3,24)
            write_map(bits)
            result = run('jedcompare', ['--sequential','test.jed','test.jed'], 2)
            assert 'inconclusive' in result.lower(), result

            # Reject incompatible named library geometry, while adjacent
            # PROM metadata does not change the package's one-byte width.
            admitted = [0]*count
            for control in (0, 2, 3):
                row(admitted, control)
            row(admitted, 4, 0)
            write_map(admitted)
            simulate(order(2, 11, 19), ['00H', '10L', '00H'])
            entry = next(e for e in catalog.entries(library.read_bytes()) if e['name'] == name)
            for offset, value, accepted in ((8, 24, False), (9, 7, True), (21, 0, False)):
                rows = catalog.records(entry['image'])
                rows[3][0][offset] = value
                wrong_library = work / f'geometry-{offset}.dl'
                wrong_library.write_bytes(catalog.pack_library([dict(entry, image=binary.image(rows))]))
                result = run('csim', ['-f', '-u', wrong_library, name, 'test'], 0 if accepted else 1)
                if not accepted:
                    assert 'device cannot be simulated from a JEDEC file:  p16ra8' in result, result
            write_map(admitted, qp=24)
            run('csim', ['-fl', '-u', library, 'test'])
            result = run('jedcompare', ['test.jed', 'test.jed'], 2)
            assert 'has QP24' in result, result
            write_map(admitted[:-1])
            result = run('csim', ['-f', '-u', library, name, 'test'], 1)
            assert 'has 2055 fuses' in result, result
            result = run('jedcompare', ['test.jed', 'test.jed'], 2)
            assert 'has 2055 fuses' in result, result

            # Reject ambiguous unnamed packages and mismatched QF/QP.
            write_map(bits, title='')
            result = run('jedcompare', ['test.jed','test.jed'], 2)
            assert 'device' in result.lower(), result
            write_map(bits, qp=24)
            run('jedcompare', ['test.jed','test.jed'], 2)
            write_map(bits[:-1])
            run('jedcompare', ['test.jed','test.jed'], 2)

            # Compiler-produced ABS and JEDEC agree on all output cells,
            # both declaration polarities, AR/AP and global/local enables.
            for phase, inverse in itertools.product((0,1),(0,1)):
                (work / 'test.pld').write_text((f'Name test;Device {name};pin {pin(2)}=a;'
                    f'pin {pin(3)}=clk;pin {pin(4)}=reset;pin {pin(5)}=preset;'
                    f'pin {pin(6)}=en;pin {pin(11)}=disable;' + ''.join(
                    f'pin {pin(19-mc)}={"!" if (mc+phase)%2 else ""}q{mc};'
                    f'q{mc}.d={"!" if inverse else ""}a;q{mc}.ck=clk;'
                    f'q{mc}.ar=reset;q{mc}.ap=preset;q{mc}.oe=en;'
                    for mc in range(8))).replace(';',';\n'))
                run('cupl', ['-jaxm0','-u',library,'test.pld'])
                vectors = []
                steps = [('001010','reset'), ('001110',0), ('011110',1),
                         ('000010',None), ('C10010',1), ('010110','preset'),
                         ('C10000','Z'), ('001010','reset'), ('C00010',0)]
                for inputs, value in steps:
                    if value in ('Z',None):
                        out = ('Z' if value == 'Z' else 'X')*8
                    elif value in ('reset','preset'):
                        out = ''.join('LH'[(mc+phase)%2 ^ (value == 'reset')] for mc in range(8))
                    else:
                        out = 'LH'[value ^ inverse]*8
                    vectors.append(inputs+out)
                names = ['clk','a','reset','preset','en','disable']+[f'q{i}' for i in range(8)]
                simulate(names,vectors,'-l')
                simulate(names,vectors)
                (work / 'test.pld').unlink()
                (work / 'test.abs').unlink()
    print(f'PASS: {checks} RA8 JEDEC checks')


if __name__ == '__main__':
    main()
