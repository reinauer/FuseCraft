#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PEEL output and feedback muxes from raw maps and compiled designs."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

FAMILIES = [('p18cv8', 2696, 20, 36, 2664, [8] * 8),
            ('p20cg10', 4088, 24, 44, 4048, [8] * 10),
            ('p20cg10lcc', 4088, 28, 44, 4048, [8] * 10),
            ('p22cv10z', 5873, 24, 44, 5808, [8, 10, 12, 14, 16, 16, 14, 12, 10, 8]),
            ('p22cv10lcc', 5838, 28, 44, 5808, [8, 10, 12, 14, 16, 16, 14, 12, 10, 8])]


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='peel-jed-') as tmp:
        root = Path(tmp)

        def run(tool, args, work, code=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=40)
            assert p.returncode == code, (work.name, args, p.stdout, p.stderr)
            checks += 1
            return p.stdout + p.stderr

        def simulate(work, order, vectors):
            (work / 'test.si').write_text(f'ORDER:{order};\nVECTORS:\n' + '\n'.join(vectors) + '\n')
            output = run('csim', ['-fl', '-u', library, 'test'], work)
            assert len(re.findall(r'^\d{4}:', output, re.M)) == len(vectors)

        events = [(0,0,0,1,0,0), (0,1,0,1,0,0), (1,1,0,1,0,0),
                  (0,0,0,1,0,0), (1,0,0,1,1,0), (0,0,1,1,0,0),
                  (0,1,0,0,0,1), (1,1,0,0,0,0), (0,1,0,0,0,1),
                  (0,0,0,1,0,0), (1,0,0,1,0,0)]
        for device, nfuses, package, width, config, capacities in FAMILIES:
            is18, plcc, compat = device == 'p18cv8', package == 28, device == 'p22cv10lcc'
            pins = list(range(19, 11, -1)) if is18 else [27,26,25,24,23,21,20,19,18,17] if plcc else list(range(23,13,-1))
            data_rows, enable_rows = [], []
            start = 1
            for mc, terms in enumerate(capacities):
                data_rows.append(mc * 8 if is18 else start + 1)
                enable_rows.append(64 + mc if is18 else start)
                start += terms + 1
            ar, sp = (73, 72) if is18 else (0, start)
            clock, a_pin, reset, enable, preset = (2,3,4,5,6) if plcc else (1,2,3,4,5)

            def configure(bits, mc, registered, positive, path):
                polarity = 1 - positive if is18 else positive
                mode = registered if is18 else 1 - registered
                if compat:
                    bits[config + 2 * mc:config + 2 * mc + 2] = [polarity, mode]
                    bits[5828 + mc] = int((path == 'q') != bool(registered))
                else:
                    select = {'q': 0, 'sum': 1, 'pad': 3}[path] if is18 else 3 if path == 'sum' else int((path == 'q') != bool(registered))
                    bits[config + 4 * mc:config + 4 * mc + 4] = [polarity, mode, select & 1, select >> 1]

            def row(bits, r, *cols):
                bits[r * width:(r + 1) * width] = [1] * width
                for col in cols:
                    bits[r * width + col] = 0

            def write_map(work, bits):
                (work / 'test.jed').write_text(f'\x02raw*QF{len(bits)}*QP{package}*L0 ' + ''.join(map(str,bits)) + '*\x030000\n')

            for mc, registered, positive, path in itertools.product(range(len(pins)), (0,1), (0,1), ('q','pad') if compat else ('q','sum','pad')):
                other = (mc + 1) % len(pins)
                work = root / f'raw-{device}-{mc}-{registered}-{positive}-{path}'
                work.mkdir()
                bits = [0] * nfuses
                configure(bits, mc, registered, positive, path)
                configure(bits, other, 0, 1, 'pad')
                row(bits, data_rows[mc] + capacities[mc] - 1, 4)
                row(bits, enable_rows[mc], 12)
                row(bits, ar, 8)
                row(bits, sp, 16)
                row(bits, enable_rows[other])
                row(bits, data_rows[other], (6 if is18 else 2) + mc * 4)
                state, previous, vectors = 0, 0, []
                for ck, a, rst, en, pre, external in events:
                    if rst: state = 0
                    elif ck and not previous: state = 1 if pre else a
                    previous = ck
                    physical = (state if registered else a) ^ (1-positive)
                    fb = 1-state if path == 'q' else a if path == 'sum' else physical if en else external
                    vectors.append(f'{ck}{a}{rst}{en}{pre}' + ('LH'[physical] if en else str(external)) + 'LH'[fb])
                order = ','.join('P'+str(p) for p in (clock,a_pin,reset,enable,preset,pins[mc],pins[other]))
                for count in ((nfuses, 5849) if device == 'p22cv10z' else (nfuses,)):
                    write_map(work,bits[:count])
                    simulate(work, order, vectors)
                bad = vectors.copy()
                bad[-1] = bad[-1][:-1] + ('H' if bad[-1][-1] == 'L' else 'L')
                (work / 'test.si').write_text(f'ORDER:{order};\nVECTORS:\n' + '\n'.join(bad) + '\n')
                assert 'user expected' in run('csim', ['-fl', '-u', library, 'test'], work, 1)
                if mc == 0:
                    if compat:
                        path_jed = work / 'test.jed'
                        path_jed.write_text(path_jed.read_text().replace('QP28*', ''))
                        simulate(work, order, vectors)
                    proof = bits.copy()
                    row(proof, enable_rows[mc])
                    write_map(work, proof)
                    run('jedcompare', ['--sequential', 'test.jed', 'test.jed'], work)
                    if path == 'q' and not registered:
                        state_name = f'R{package + 1}'
                        assert state_name + '=0' in run('jedcompare', ['--list-state', 'test.jed'], work)
                        run('jedcompare', ['--sequential', '--preload-left', state_name+'=s',
                            '--preload-right', state_name+'=s', 'test.jed', 'test.jed'], work)
                        text = run('jedcompare', ['--sequential', '--preload-left', state_name+'=0',
                            '--preload-right', state_name+'=1', 'test.jed', 'test.jed'], work, 1)
                        assert f'P{pins[other]} is 1 versus 0' in text, text

            for mc, registered, low in itertools.product(range(len(pins)), (0, 1), (0, 1)):
                pin, other = pins[mc], pins[(mc + 1) % len(pins)]
                work = root / f'compiled-{device}-{mc}-{registered}-{low}'
                work.mkdir()
                (work / 'test.pld').write_text(f'Name test;Device {device};'
                    f'pin {clock}=clk;pin {a_pin}=a;pin {pin}={"!" if low else ""}q;'
                    f'pin {other}=y;q{".d" if registered else ""}=a;y=q;\n')
                run('cupl', ['-jaxm1', '-u', library, 'test.pld'], work)
                vectors = ['00LL', 'C1HH', '00HH', 'C0LL'] if registered else ['00LL', '01HH', '00LL']
                simulate(work, 'clk,a,q,y', vectors)
                run('csim', ['-al', '-u', library, 'test'], work)
                if mc == 0:
                    run('jedcompare', ['--sequential', 'test.jed', 'test.jed'], work)
        print(f'PASS: {checks} PEEL decoder checks')


if __name__ == '__main__':
    main()
