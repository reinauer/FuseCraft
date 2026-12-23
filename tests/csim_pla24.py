#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Exercise shared AND/OR maps independently of the device model."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

# Signetics PLS161 and PLS173 logic diagrams and AMAZE standard tables.
# A row interleaves its AND literals and OR links; 0 connects either plane.
DIP24_TO_PLCC28 = [0, 1, 2, 3, 4, 6, 7, 8, 9, 10, 12, 13, 14,
                   15, 16, 17, 18, 20, 21, 22, 23, 24, 26, 27, 28]
GEOMETRY = {
    'f161': (24, 48, [7, 6, 5, 4, 3, 2, 23, 22, 21, 20, 19, 18],
             [16, 15, 14, 13, 11, 10, 9, 8], 1536),
    'f173': (24, 32, list(range(1, 12)) + list(range(13, 24)),
             list(range(23, 13, -1)), 2168),
    'f173lcc': (28, 32, [DIP24_TO_PLCC28[p] for p in
                        list(range(1, 12)) + list(range(13, 24))],
                [DIP24_TO_PLCC28[p] for p in range(23, 13, -1)], 2168),
}


def jed(bits, name, pins):
    return f'\x02Device {name}\n*QF{len(bits)}*QP{pins}*F0*L0 ' + ''.join(map(str, bits)) + '*\x03'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks, maps = 0, 0
    with tempfile.TemporaryDirectory(prefix='csim-pla24-') as tmp:
        root = Path(tmp)
        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr
        for name, (pins, rows, columns, outputs, polarity) in GEOMETRY.items():
            work = root / name; work.mkdir()
            io = name != 'f161'
            width, count = 2 * len(columns), len(outputs)
            stride = width + count
            def blank():
                bits = ([0] * width + [1] * count) * rows
                if io: bits += [1] * 440  # all output-enable terms true
                return bits + [0] * count
            def row(bits, term, destinations, *literals):
                first = term * stride
                bits[first:first + width] = [1] * width
                for literal in literals: bits[first + literal] = 0
                bits[first + width:first + stride] = [int(i not in destinations) for i in range(count)]
            def enable(bits, output, *literals):
                first = 1728 + (9 - output) * 44
                bits[first:first + 44] = [1] * 44
                for literal in literals: bits[first + literal] = 0
            def write(bits, filename='test.jed', device=None, qp=None):
                nonlocal maps
                maps += 1
                (work / filename).write_text(jed(bits, name if device is None else device,
                                                pins if qp is None else qp))
            def simulate(order, vectors, directives='', explicit=False):
                header = directives + 'ORDER:' + ','.join(order) + ';\nVECTORS:\n'
                si = work / 'test.si'
                si.write_text(header + '\n'.join(vectors) + '\n')
                args = ['-fl', '-u', library, *([name] if explicit else []), 'test']
                text = run('csim', args, work)
                assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors), text
                wrong = vectors.copy()
                wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
                si.write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', args, work, 1)
                si.write_text(header + '\n'.join(vectors) + '\n')
            def observe(inputs, vectors, directives=''):
                order = [f'P{p}' for p in inputs] + [f'P{p}' for p in outputs]
                if not io:
                    order = ['P17'] + order
                    vectors = ['0' + v for v in vectors]
                simulate(order, vectors, directives)
            # Every literal in every physical shared row; multiple outputs
            # share each term, including mixed output polarities.
            inputs = [p for p in columns if p not in outputs]
            for term, pin, inverse in itertools.product(range(rows), inputs, (0, 1)):
                bits = blank(); dest = {term % count, (term + 1) % count}
                bits[polarity:] = [(term + i) % 2 for i in range(count)]
                row(bits, term, dest, 2 * columns.index(pin) + inverse)
                write(bits)
                observe([pin], [str(a) + ''.join('LH'[(a ^ inverse if i in dest else 0) ^ bits[polarity+i]]
                                                for i in range(count)) for a in (0, 1, 0)])
            # Every OR crosspoint independently, then true/false products
            # and disconnected live products, including entirely empty sums.
            for term, dest in itertools.product(range(rows), range(count)):
                bits = blank(); row(bits, term, {dest}); write(bits)
                observe([], [''.join('H' if i == dest else 'L' for i in range(count))])
            for dest, inverse, mode in itertools.product(range(count), (0, 1), ('empty', 'true', 'false', 'disconnected')):
                bits = blank(); bits[polarity+dest] = inverse
                if mode != 'empty':
                    row(bits, rows-1, set() if mode == 'disconnected' else {dest},
                        *((0, 1) if mode == 'false' else ()))
                write(bits)
                observe([], [''.join('LH'[(int(mode == 'true') ^ inverse) if i == dest else 0]
                                     for i in range(count))])
            # Physical row starts remain the fault identifiers even when
            # synthetic false rows are needed for empty sums.
            for term in range(rows):
                dest = term % count; bits = blank(); row(bits, term, {dest}, 0, 1); write(bits)
                observe([], [''.join('H' if i == dest else 'L' for i in range(count))], f'STUCKH {term*stride};\n')
                row(bits, term, {dest}); write(bits)
                observe([], ['L'*count], f'STUCKL {term*stride};\n')
            if io:
                # Each OE term and each physical-feedback column, both
                # polarities. Disabled output drivers accept external levels.
                for dest, pin, inverse in itertools.product(range(count), inputs, (0, 1)):
                    bits = blank(); row(bits, 0, {dest})
                    enable(bits, dest, 2*columns.index(pin)+inverse); write(bits)
                    observe([pin], [str(a)+''.join(('H' if a^inverse else 'Z') if i==dest else 'L'
                                                  for i in range(count)) for a in (0,1,0)])
                for src, dest, inverse, low in itertools.product(range(count), range(count), (0,1), (0,1)):
                    if src == dest: continue
                    bits=blank(); bits[polarity+src]=low
                    row(bits, 0, {src}, 0)
                    row(bits, 1, {dest}, 2*columns.index(outputs[src])+inverse); write(bits)
                    observe([1], [str(a)+''.join('LH'[(a^low) if i==src else (a^low^inverse) if i==dest else 0]
                                                for i in range(count)) for a in (0,1,0)])
                for src in range(count):
                    dest=(src+1)%count; bits=blank(); enable(bits,src,0,1)
                    row(bits,0,{dest},2*columns.index(outputs[src]));write(bits)
                    other=[i for i in range(count) if i != src]
                    simulate([f'P{outputs[src]}']+[f'P{outputs[i]}' for i in other],
                             [str(a)+''.join('LH'[a if i==dest else 0] for i in other) for a in (0,1,0)])
            else:
                bits=blank();row(bits,0,set(range(count)),0);write(bits)
                simulate(['P17','P7']+[f'P{p}' for p in outputs],
                         [f'{ce}{a}'+('Z' if ce else 'LH'[a])*count for ce,a in ((0,0),(0,1),(1,0),(1,1),(0,1))])
                # Omitted CE retains the decoder's normal enabled default.
                simulate(['P7']+[f'P{p}' for p in outputs], [str(a)+'LH'[a]*count for a in (0,1)])
            # Full shared sums have row-permutation equivalence. Changing
            # one routed output or its polarity must produce a counterexample.
            left,right=blank(),blank()
            row(left,0,set(range(count)),0);row(right,rows-1,set(range(count)),0)
            write(left,'left.jed');write(right,'right.jed')
            assert 'Equivalent:' in run('jedcompare',['left.jed','right.jed'],work)
            right[polarity]=1;write(right,'right.jed')
            assert 'Not equivalent:' in run('jedcompare',['left.jed','right.jed'],work,1)
            right=left.copy();right[width]=1;write(right,'right.jed')
            assert 'Not equivalent:' in run('jedcompare',['left.jed','right.jed'],work,1)
            # A disconnected row must not introduce an input dependency.
            right=left.copy();row(right,rows-1,set(),2);write(right,'right.jed')
            result=run('jedcompare',['left.jed','right.jed'],work)
            assert 'Equivalent:' in result
            counts=re.findall(r', (\d+) used inputs',result)
            assert len(counts)==2 and counts[0]==counts[1],result
            if io:
                direct,feedback=blank(),blank()
                row(direct,0,{0,1},0)
                row(feedback,0,{0},0)
                row(feedback,1,{1},2*columns.index(outputs[0]))
                write(direct,'direct.jed');write(feedback,'feedback.jed')
                assert 'Equivalent:' in run('jedcompare',['--sequential','direct.jed','feedback.jed'],work)
                feedback[polarity+1]=1;write(feedback,'feedback.jed')
                assert 'Not equivalent:' in run('jedcompare',['--sequential','direct.jed','feedback.jed'],work,1)
            # Neither selector addresses nor synthetic false rows are faults.
            write(left)
            (work/'test.si').write_text(f'STUCKH {polarity};\nORDER:P{outputs[0]};\nVECTORS:L\n')
            assert 'bad fault id' in run('csim',['-f','-u',library,'test'],work,1)
            # Restore valid vectors before checking map admission. Explicit
            # simulation permits QP override; strict comparison rejects it.
            order = ['P'+str(inputs[0])] + [f'P{p}' for p in outputs]
            vectors = [str(a) + 'LH'[a] * count for a in (0, 1)]
            if not io:
                order = ['P17'] + order
                vectors = ['0' + v for v in vectors]
            simulate(order, vectors, explicit=True)
            for bits in (left[:-1],left+[0]):
                write(bits)
                text = run('csim',['-f','-u',library,name,'test'],work,1)
                assert f'has {len(bits)} fuses, device {name} has {len(left)}' in text
                run('jedcompare',['test.jed','test.jed'],work,2)
            write(left,qp=20)
            simulate(order, vectors, explicit=True)
            text = run('jedcompare',['test.jed','test.jed'],work,2)
            assert f'has QP20, device {name} has {pins} pins' in text
            write(left,device='unknown');run('csim',['-f','-u',library,'test'],work,1)
            write(left,device='');run('csim',['-f','-u',library,'test'],work,1)
            simulate(order, vectors, explicit=True)
    print(f'PASS: {maps} independent PLA maps, {checks} checks')


if __name__ == '__main__':
    main()
