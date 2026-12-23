#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The ispGAL16Z8 TC fuse does not change normal logic or power control."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

# Lattice GAL Data Book (1990), pp.97,99,104-110. TC controls output
# drivers only while programming or diagnosing, not during normal logic.
DIP_TO_LCC = [0,2,3,4,5,6,7,9,10,11,12,13,14,16,17,18,19,20,21,23,24,25,26,27,28]
MODES = {'ms': (0, 1), 'ma': (1, 1), 's': (1, 0)}


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent/'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent)); env.pop('LIBCUPL', None)
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='gal16z8-tc-') as temporary:
        root = Path(temporary)
        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir/(tool+('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=root, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (args, p.returncode, p.stdout, p.stderr)
            return p.stdout+p.stderr
        for lcc, mode, mc, polarity in itertools.product((False, True), MODES, range(8), (0, 1)):
            pin = lambda p: DIP_TO_LCC[p] if lcc else p
            device = 'g16z8'+mode+('lcc' if lcc else '')
            automatic = 'g16z8'+('lcc' if lcc else '')
            bits = [0]*2195
            bits[2120:2192] = [1]*72
            bits[2192:2194] = MODES[mode]
            bits[2048+mc] = polarity
            if mode != 'ma': bits[2120+mc] = 0
            def row(index, *columns):
                bits[32*index:32*(index+1)] = [1]*32
                for column in columns: bits[32*index+column] = 0
            if mode == 'ma': row(8*mc)
            # DIP pin4 is an ordinary data input. A false CP interpretation
            # would remove this column and incorrectly freeze the circuit.
            row(8*mc+(mode == 'ma'), 4)
            def write(name, tc):
                bits[2194] = tc
                (root/name).write_text(f'\x02raw*QF2195*QP{28 if lcc else 24}*L0 '+''.join(map(str,bits))+'*\x030000\n')
            if mode == 'ms':
                order = [1,4,13,22-mc]
                vectors = [f'C{a}0'+'LH'[1^a^polarity] for a in (0,1,0)]
                vectors += ['01'+'1Z', 'C11Z', '010'+'LH'[polarity]]
            else:
                order = [4,22-mc]
                vectors = [str(a)+'LH'[1^a^polarity] for a in (0,1,0)]
            header = 'ORDER:'+','.join(f'P{pin(p)}' for p in order)+';\nVECTORS:\n'
            for tc in (0,1):
                write('test.jed', tc)
                (root/'test.si').write_text(header+'\n'.join(vectors)+'\n')
                for selected in (device, automatic):
                    out = run('csim', ['-fl', '-u', library, selected, 'test'])
                    assert len(re.findall(r'^\d{4}:', out, re.M)) == len(vectors)
                wrong = vectors.copy(); wrong[-1] = wrong[-1][:-1]+('H' if wrong[-1][-1] == 'L' else 'L')
                (root/'test.si').write_text(header+'\n'.join(wrong)+'\n')
                assert 'user expected' in run('csim', ['-fl', '-u', library, device, 'test'], 1)
                maps += 1
            write('left.jed', 0); write('right.jed', 1)
            args = ['-d', device, '-u', library, '--sequential']
            if mode == 'ms':
                listing = run('jedcompare', ['-d', device, '-u', library, '--list-state', 'left.jed'])
                names = re.findall(r'^(R\d+)=', listing, re.M)
                assert len(names) == 1, listing
                initial = names[0]+'=s'
                args += ['--preload-left', initial, '--preload-right', initial]
            assert 'Equivalent:' in run('jedcompare', [*args, 'left.jed', 'right.jed'])
            bits[(8*mc+(mode == 'ma'))*32+4: (8*mc+(mode == 'ma'))*32+6] = [1,0]
            write('different.jed', 1)
            assert 'Not equivalent:' in run('jedcompare', [*args, 'left.jed', 'different.jed'], 1)
            # TC is writable; SYN and AC0 still determine the selected view.
            bits[2192:2194] = MODES['s' if mode == 'ma' else 'ma']
            write('wrong-mode.jed', 1)
            assert 'mode' in run('jedcompare', ['-d', device, '-u', library, 'wrong-mode.jed', 'wrong-mode.jed'], 2).lower()
    print(f'PASS: {maps} ispGAL16Z8 TC maps and {checks} checks')


if __name__ == '__main__': main()
