#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PLC18V8Z cell modes, pin muxes and register controls."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def row(bits, first, *columns):
    bits[first:first + 36] = [1] * 36
    for column in columns:
        bits[first + column] = 0


def write_map(path, bits):
    path.write_text('\x02raw*QF2689*QP20*L0 ' + ''.join(map(str, bits)) + '*\x030000\n')


def blank():
    bits = [0] * 2689
    for mc in range(8):
        bits[2601 + 2 * mc] = 1  # unused macrocells are inputs
    return bits


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='plc18-jed-') as tmp:
        root = Path(tmp)
        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            assert p.returncode == expected, (work.name, args, p.stdout, p.stderr)
            checks += 1
            return p.stdout + p.stderr
        def simulate(work, order, vectors, flags='-fl', device=None):
            si = work / 'test.si'
            header = 'ORDER:' + order + ';\nVECTORS:\n'
            si.write_text(header + '\n'.join(vectors) + '\n')
            text = run('csim', [flags, '-u', library, *([device] if device else []), 'test'], work)
            assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors)
            wrong = vectors.copy()
            wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
            si.write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', [flags, '-u', library, *([device] if device else []), 'test'], work, 1)
        for mc, mode, xor, global_mode in itertools.product(range(8), range(4), (0, 1), (0, 1)):
            if mode == 3 and not global_mode:
                continue
            work = root / f'raw-{mc}-{mode}-{xor}-{global_mode}'
            work.mkdir()
            pin, other = 19 - mc, (mc + 1) % 8
            bits = blank()
            bits[2616] = global_mode
            bits[2592 + mc] = xor
            bits[2600 + 2*mc:2602 + 2*mc] = [mode & 1, mode >> 1]
            row(bits, (mc*9 + 1)*36, 0)  # pin 2 OR (pin 3 AND !pin 4)
            row(bits, (mc*9 + 2)*36, 4, 9)
            row(bits, mc*9*36, 12)  # direction from pin 5
            row(bits, 2617, 20)  # synchronous preset from pin 7
            row(bits, 2653, 16)  # asynchronous reset from pin 6
            bits[2592 + other] = 1
            bits[2600 + 2*other:2602 + 2*other] = [1, 0]  # fixed observer
            row(bits, (other*9 + 1)*36, mc*4 + 2)
            write_map(work / 'test.jed', bits)
            state = previous = 0
            vectors = []
            steps = []
            for a, b, c, enable, disable in itertools.product((0, 1), repeat=5):
                for clock in (0, 1, 0):
                    steps.append((clock, a, b, c, enable, disable, 0, 0))
            steps += [(0,0,0,0,1,0,1,0),(0,0,0,0,1,0,0,0),
                      (0,0,0,0,1,0,0,1),(1,0,0,0,1,0,0,1),
                      (0,0,0,0,1,0,0,0)]
            for clock, a, b, c, enable, disable, reset, preset in steps:
                data = a | (b & (1-c))
                if reset:
                    state = 0
                elif clock and not previous:
                    state = 1 if preset else data ^ xor
                previous = clock
                external = a ^ b ^ c
                level = (1-state) if mode == 3 else data ^ (1-xor)
                enabled = (not disable) if mode == 3 else enable if mode == 0 else mode == 1
                shown = 'LH'[level] if enabled else 'Z' if mode == 3 else str(external)
                feedback = state if mode == 3 else 0 if mode == 1 else level if enabled else external
                vectors.append(''.join(map(str, (clock,a,b,c,enable,reset,preset,disable))) + shown + 'LH'[feedback])
            order = ','.join('P'+str(p) for p in (1,2,3,4,5,6,7,11,pin,19-other))
            simulate(work, order, vectors)
            if mc == 0:
                for device in ('f18v8z', 'f18v8zd', 'f18v8zs'):
                    simulate(work, order, vectors, device=device)
        # Pins 1/11 are ordinary array inputs when the shared mode is clear.
        for pin, column in ((1,32),(11,34)):
            work = root / f'input-{pin}'
            work.mkdir()
            bits = blank()
            bits[2592], bits[2600], bits[2601] = 1, 1, 0
            row(bits, 36, column)
            write_map(work / 'test.jed', bits)
            simulate(work, f'P{pin},P19', ['0L', '1H', '0L'])
            bits[2616] = 1
            write_map(work / 'test.jed', bits)
            assert 'clock or enable pin used' in run('csim', ['-f','-u',library,'test'], work, 1)
        # With no registers, unused preset/reset rows cannot consume inputs.
        work = root / 'unused-controls'
        work.mkdir()
        bits = blank()
        bits[2592], bits[2600], bits[2601], bits[2616] = 1, 1, 0, 1
        row(bits, 36, 0)
        row(bits, 2617, 32)
        row(bits, 2653, 34)
        write_map(work / 'test.jed', bits)
        simulate(work, 'P2,P19', ['0L', '1H', '0L'])
        for device, mc, low, inverse, registered in itertools.product(
                ('f18v8z','f18v8zd','f18v8zs'), range(8), (0,1), (0,1), (False,True)):
            if registered and device == 'f18v8zs':
                continue
            work = root / f'compiled-{device}-{mc}-{low}-{inverse}-{registered}'
            work.mkdir()
            source = (f'Name test;Device {device};pin 1=clk;pin 2=a;pin 3=en;'
                      f'pin 4=rst;pin 5=pre;pin 11=disable;pin {19-mc}={"!" if low else ""}q;')
            source += (f'q.d={"!" if inverse else ""}a;q.ar=rst;q.sp=pre;' if registered else
                       f'q={"!" if inverse else ""}a;q.oe=en;')
            (work / 'test.pld').write_text(source)
            run('cupl', ['-jaxm1','-u',library,'test.pld'], work)
            state, vectors = 1-low, []
            for clock, a, en, reset, preset, disable in [
                    ('0',0,1,0,0,0),('C',1,1,0,0,0),('0',0,0,0,0,0),
                    ('C',0,0,0,0,1),('0',0,1,0,0,0),('0',0,1,1,0,0),
                    ('0',0,1,0,1,0),('C',0,1,0,1,0),('0',0,1,0,0,0)]:
                if registered:
                    if reset: state = 1-low
                    elif clock == 'C': state = low if preset else a ^ inverse
                    value = 'Z' if disable else 'LH'[state]
                else:
                    clock = '0'
                    value = 'LH'[a ^ inverse] if en else 'Z'
                vectors.append(f'{clock}{a}{en}{reset}{preset}{disable}' + value)
            for flags in ('-l','-fl'):
                simulate(work, 'clk,a,en,rst,pre,disable,q', vectors, flags)
        # Prove maps directly, without any source or ABS names.
        for registered in (False, True):
            work = root / f'proof-{registered}'
            work.mkdir()
            bits = blank()
            bits[2592], bits[2600], bits[2601], bits[2616] = 1, 1, int(registered), int(registered)
            row(bits, 36, 0)
            write_map(work/'test.jed', bits)
            args = ['--sequential'] if registered else []
            assert 'Equivalent:' in run('jedcompare', [*args,'test.jed','test.jed'], work)
            bits[2592] ^= 1
            write_map(work/'other.jed', bits)
            assert 'Not equivalent' in run('jedcompare', [*args,'test.jed','other.jed'], work, 1)
            if registered:
                text = run('jedcompare', ['--sequential','--preload-left','R19=0',
                           '--preload-right','R19=1','test.jed','test.jed'], work, 1)
                assert 'Step 0:' in text
                bits[2616] = 0
                write_map(work/'other.jed', bits)
                assert 'requires the clock/enable configuration' in run(
                    'csim', ['-f','-u',library,'other'], work, 1)
    print(f'PASS: {checks} PLC18V8Z simulation and negative-vector checks')


if __name__ == '__main__':
    main()
