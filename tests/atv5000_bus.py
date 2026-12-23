#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Keep the universal B sum independent of the physical output and registers."""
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
    with tempfile.TemporaryDirectory(prefix='atv5000-bus-') as tmp:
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
        for mc, kind, low, source_kind in itertools.product(
                range(52), ('d', 't'), (False, True), ('pad', 'alias', 'none')):
            q, j = divmod(mc, 13)
            primary = 145 + q * 13 + (j if q % 2 else 12 - j)
            bus = primary + 52
            observer = PINS[(mc + 13) % 52]
            a, b = [p for p in INPUTS if p != CLOCKS[q]][:2]
            work = root / f'bus-{mc}-{kind}-{low}-{source_kind}'
            work.mkdir()
            source = (f'pin {CLOCKS[q]}=clk;pin {a}=a;pin {b}=b;'
                      f'pin {observer}=y;pinnode {bus}=x;x=b;y=x;')
            if source_kind == 'pad':
                source += f'pin {PINS[mc]}={"!" if low else ""}p;p.{kind}=a;'
            elif source_kind == 'alias':
                # Observe Q1 locally, and B from the next quadrant.
                source += (f'pinnode {primary}=r;r.{kind}=a;'
                           f'pin {PINS[q*13+(j+1)%13]}=p;p=r;')
            compile(work, source)
            bits = fuses(work / 'test.jed')
            assert bits[162624 + 9 * mc] == 1  # A separate from B
            assert bits[162630 + 9 * mc] == 0  # Q1 drives pad; B drives bus
            state = 0
            vectors = []
            for clock, data, bus_data in [('0',0,0),('C',1,0),('0',0,1),
                                          ('C',1,1),('C',0,0)]:
                if clock == 'C':
                    state = state ^ data if kind == 't' else data
                if source_kind == 'none':
                    vectors.append(str(bus_data) + 'LH'[bus_data])
                else:
                    vectors.append(f'{clock}{data}{bus_data}' + 'LH'[state] + 'LH'[bus_data])
            simulate(work, 'b,y' if source_kind == 'none' else 'clk,a,b,p,y', vectors)
        for mc, target, global_inputs in itertools.product(range(52), ('bus', 'pad'), (False, True)):
            q, j = divmod(mc, 13)
            bus = 197 + q * 13 + (j if q % 2 else 12 - j)
            observer = PINS[(mc + 13) % 52]
            work = root / f'capacity-{mc}-{target}-{global_inputs}'
            work.mkdir()
            limit = (2 if target == 'bus' else 1) if global_inputs else (5 if target == 'bus' else 4)
            pins = ([PINS[(mc + 26 + k) % 52] for k in range(limit+1)] if global_inputs else
                    [p for p in INPUTS if p != CLOCKS[q]][:5])
            products = ([f'a{i}' for i in range(len(pins))] if global_inputs else
                        [f'a{i}&a{k}' for i,k in itertools.combinations(range(5),2)])
            source = (f'pin {CLOCKS[q]}=clk;' +
                ''.join(f'pin {pin}=a{i};' for i,pin in enumerate(pins)) +
                f'pin {PINS[mc]}=p;pin {observer}=y;pinnode {bus}=x;y=x;')
            source += "p.d='b'0;x=" if target == 'bus' else "x='b'0;p.d="
            compile(work, source + '#'.join(products[:limit]) + ';')
            width = limit if global_inputs else 5
            vectors = []
            for values in itertools.product((0, 1), repeat=width):
                result = (any(values) if global_inputs else
                          any(values[i] and values[k] for i, k in
                              list(itertools.combinations(range(5), 2))[:limit]))
                outputs = ('L' + 'LH'[result]) if target == 'bus' else ('LH'[result] + 'L')
                vectors.append('C' + ''.join(map(str, values)) + outputs)
            simulate(work, 'clk,' + ','.join(f'a{i}' for i in range(width)) + ',p,y', vectors)
            assert 'excessive number of product terms' in compile(
                work, source + '#'.join(products[:limit+1]) + ';', 1)
        for mc, kind, hidden in itertools.product(range(52), ('d', 't'), (False, True)):
            q, j = divmod(mc, 13)
            primary = 145 + q*13 + (j if q%2 else 12-j)
            a, b, c = [p for p in INPUTS if p != CLOCKS[q]][:3]
            work = root / f'all-sums-{mc}-{kind}-{hidden}'
            work.mkdir()
            source = (f'pin {CLOCKS[q]}=clk;pin {a}=a;pin {b}=b;pin {c}=c;'
                      f'pin {PINS[(mc+13)%52]}=y;pin {PINS[q*13+(j+2)%13]}=z;'
                      f'pinnode {primary+52}=x;pinnode {primary-52}=s;'
                      f'x=b;s.{kind}=c;y=x;z=s;')
            source += ((f'pinnode {primary}=r;pin {PINS[q*13+(j+1)%13]}=p;r.{kind}=a;p=r;')
                       if hidden else f'pin {PINS[mc]}=p;p.{kind}=a;')
            compile(work, source)
            q1 = q2 = 0
            vectors = ['0000LLL']
            for data, bus, secondary in itertools.product((0,1), repeat=3):
                q1 = q1 ^ data if kind == 't' else data
                q2 = q2 ^ secondary if kind == 't' else secondary
                vectors.append(f'C{data}{bus}{secondary}' + 'LH'[q1] + 'LH'[bus] + 'LH'[q2])
                vectors.append(f'0{1-data}{1-bus}{1-secondary}' + 'LH'[q1] + 'LH'[1-bus] + 'LH'[q2])
            simulate(work, 'clk,a,b,c,p,y,z', vectors)
        for q, feedback in itertools.product(range(4), ('comb', 'io', 'iol')):
            mc = 13*q
            bus = 197 + q*13 + (0 if q%2 else 12)
            work = root / f'conflict-{q}-{feedback}'
            work.mkdir()
            source = (f'pin {CLOCKS[q]}=clk;pin 1=a;pin 34=b;pin {PINS[mc]}=p;'
                      f'pin {PINS[mc+1]}=y;pinnode {bus}=x;x=b;')
            source += ('p=a;y=x;' if feedback == 'comb' else
                       f'p.d=a;y=p.{feedback}#x;')
            assert 'conflict' in compile(work, source, 1).lower()
    print(f'PASS: {checks} universal-feedback, placement and conflict checks')


if __name__ == '__main__':
    main()
