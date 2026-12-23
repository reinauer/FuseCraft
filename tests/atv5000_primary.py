#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Use Q1 independently of the physical output and preserve sum ownership."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from defects import fuses

PINS = [*range(4, 16), 17, 18, 19, *range(21, 32),
        *range(38, 50), 51, 52, 53, *range(55, 66)]
CLOCKS = [2, 32, 36, 66]
INPUTS = [1, 2, 32, 34, 35, 36, 66, 68]


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='atv5000-primary-') as tmp:
        root = Path(tmp)
        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=45)
            assert p.returncode == expected, (work.name, tool, p.stdout, p.stderr)
            checks += 1
            return p.stdout + p.stderr
        def compile(work, source, expected=0):
            name = 'bad' if expected else 'test'
            (work / (name + '.pld')).write_text('Name test;Device v5000;' + source)
            result = run('cupl', ['-jaxm1', '-u', library, name + '.pld'], work, expected)
            if expected:
                assert not (work / (name + '.jed')).exists()
            return result
        def simulate(work, order, vectors):
            si = work / 'test.si'
            header = 'ORDER:' + order + ';\nVECTORS:\n'
            si.write_text(header + '\n'.join(vectors) + '\n')
            for flags in ('-l', '-fl'):
                run('csim', [flags, '-u', library, 'test'], work)
            wrong = vectors.copy()
            wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
            si.write_text(header + '\n'.join(wrong) + '\n')
            for flags in ('-l', '-fl'):
                assert 'user expected' in run('csim', [flags, '-u', library, 'test'], work, 1)
        for mc, kind in itertools.product(range(52), ('d', 't')):
            q, j = divmod(mc, 13)
            primary = 145 + q * 13 + (j if q % 2 else 12 - j)
            observer = PINS[q * 13 + (j + 1) % 13]
            a, b, rst, pre, en = [p for p in INPUTS if p != CLOCKS[q]][:5]
            work = root / f'controls-{mc}-{kind}'
            work.mkdir()
            source = (f'pin {CLOCKS[q]}=clk;pin {a}=a;pin {b}=b;pin {rst}=rst;'
                f'pin {pre}=pre;pin {en}=en;pin {PINS[mc]}=p;pin {observer}=y;'
                f'pinnode {primary}=r;r.{kind}=a;r.ar=rst;r.ap=pre;r.ce=en;p=b;y=r;')
            compile(work, source)
            bits = fuses(work / 'test.jed')
            assert bits[162625 + 9 * mc] == (kind == 'd')
            assert bits[162626 + 9 * mc] == 1
            state = previous = 0
            vectors = []
            for clk, data, pad, reset, preset, enable in [
                    (0,0,0,0,0,1),(1,1,0,0,0,1),(0,0,1,0,0,1),
                    (1,1,1,0,0,1),(0,0,0,1,0,1),(0,0,0,0,1,1),
                    (1,0,1,0,0,0),(0,0,0,0,0,1),(1,0,0,0,0,1)]:
                if reset:
                    state = 0
                elif preset:
                    state = 1
                elif clk and not previous and enable:
                    state = state ^ data if kind == 't' else data
                previous = clk
                vectors.append(f'{clk}{data}{pad}{reset}{preset}{enable}' + 'LH'[pad] + 'LH'[state])
            simulate(work, 'clk,a,b,rst,pre,en,p,y', vectors)
            if j == 0 and kind == 'd':
                text = run('jedcompare', ['--sequential', '--preload-left', f'R{primary}=0',
                    '--preload-right', f'R{primary}=1', 'test.jed', 'test.jed'], work, 1)
                assert 'Not equivalent' in text and 'Step 0:' in text
        for mc, secondary, global_inputs in itertools.product(range(52), (False, True), (False, True)):
            q, j = divmod(mc, 13)
            primary = 145 + q * 13 + (j if q % 2 else 12 - j)
            observer = PINS[q * 13 + (j + 1) % 13]
            work = root / f'capacity-{mc}-{secondary}-{global_inputs}'
            work.mkdir()
            limit = (2 if secondary else 3) if global_inputs else (5 if secondary else 9)
            pins = ([PINS[(mc + 13 + k) % 52] for k in range(limit + 1)] if global_inputs else
                    [p for p in INPUTS if p != CLOCKS[q]][:5])
            products = ([f'a{i}' for i in range(len(pins))] if global_inputs else
                        [f'a{i}&a{k}' for i, k in itertools.combinations(range(5), 2)])
            source = (f'pin {CLOCKS[q]}=clk;' +
                ''.join(f'pin {pin}=a{i};' for i, pin in enumerate(pins)) +
                f'pin {PINS[mc]}=p;pin {observer}=y;pinnode {primary}=r;r.d=\'b\'0;')
            source += (f'pinnode {primary - 52}=s;s.d=\'b\'0;y=r#s;' if secondary else 'y=r;')
            compile(work, source + 'p=' + '#'.join(products[:limit]) + ';')
            width = limit if global_inputs else 5
            vectors = []
            for values in itertools.product((0, 1), repeat=width):
                result = (any(values) if global_inputs else
                          any(values[i] and values[k] for i, k in
                              list(itertools.combinations(range(5), 2))[:limit]))
                vectors.append('C' + ''.join(map(str, values)) + 'LH'[result] + 'L')
            simulate(work, 'clk,' + ','.join(f'a{i}' for i in range(width)) + ',p,y', vectors)
            result = compile(work, source + 'p=' + '#'.join(products[:limit + 1]) + ';', 1)
            assert 'excessive number of product terms' in result
        # Q1 aliases have one universal data term and four total terms.
        for mc, global_inputs in itertools.product(range(52), (False, True)):
            q, j = divmod(mc, 13)
            primary = 145 + q * 13 + (j if q % 2 else 12 - j)
            observer = PINS[q * 13 + (j + 1) % 13]
            work = root / f'primary-limit-{mc}-{global_inputs}'
            work.mkdir()
            limit = 1 if global_inputs else 4
            pins = ([PINS[(mc + 13 + k) % 52] for k in range(2)] if global_inputs else
                    [p for p in INPUTS if p != CLOCKS[q]][:5])
            source = (f'pin {CLOCKS[q]}=clk;' +
                ''.join(f'pin {pin}=a{i};' for i, pin in enumerate(pins)) +
                f'pin {observer}=y;pinnode {primary}=r;y=r;r.d=')
            compile(work, source + '#'.join(f'a{i}' for i in range(limit)) + ';')
            simulate(work, 'clk,' + ','.join(f'a{i}' for i in range(limit)) + ',y',
                ['C' + ''.join(map(str, values)) + 'LH'[any(values)]
                 for values in itertools.product((0, 1), repeat=limit)])
            result = compile(work, source + '#'.join(f'a{i}' for i in range(limit + 1)) + ';', 1)
            assert 'excessive number of product terms' in result
            if mc % 13 == 0:
                conflict = (f'pin {CLOCKS[q]}=clk;pin 1=a;pin {PINS[mc]}=p;'
                            f'pinnode {primary}=r;pin {observer}=y;r.d=a;p.d=!a;y=r;')
                assert 'conflict' in compile(work, conflict, 1).lower()
    print(f'PASS: {checks} primary-register, control and shared-sum checks')


if __name__ == '__main__':
    main()
