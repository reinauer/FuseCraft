#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL23S8 fixed registers accept external drive through disabled pads."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from defects import fuses

# AMD 1988 data book, pp. 5-172 and 5-177: the four middle outputs
# always feed back from their pads, with no independent register path.
# pin: output-enable row, data row, feedback column, polarity fuse
CELLS = {17: (26, 27, 14, 6219), 16: (43, 44, 20, 6221),
         15: (76, 77, 26, 6223), 14: (97, 98, 34, 6225)}


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = designs = vector_count = 0
    with tempfile.TemporaryDirectory(prefix='pal23s8-pad-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            result = subprocess.run([str(exe), *map(str, args)], cwd=work,
                                    env=env, capture_output=True, text=True,
                                    timeout=30)
            checks += 1
            text = result.stdout + result.stderr
            assert result.returncode == expected, (work.name, args, text)
            return text

        for pin, negative, inverse, oe_inverse, late in itertools.product(
                CELLS, (0, 1), (0, 1), (0, 1), (False, True)):
            oe_row, data_row, column, pol_bit = CELLS[pin]
            q, observe = ('z', 'early') if late else ('early', 'z')
            work = root / f'{pin}-{negative}-{inverse}-{oe_inverse}-{late}'
            work.mkdir()
            source = ('Name test;Device p23s8;pin 1=clk;pin 2=a;pin 3=en;'
                      f'pin {pin}={"!" if negative else ""}{q};'
                      f'pin 19={observe};{q}.d=a;'
                      f'{q}.oe={"!" if oe_inverse else ""}en;'
                      f'{observe}={"!" if inverse else ""}{q};')
            (work / 'test.pld').write_text(source.replace(';', ';\n'))
            run('cupl', ['-jam0', '-u', library, 'test.pld'], work)
            expected = [0] * 6234
            for row, literal in [(oe_row, 4+oe_inverse), (data_row, 0),
                                 (0, None), (1, column+(negative ^ inverse))]:
                expected[row*46:(row+1)*46] = [1] * 46
                if literal is not None:
                    expected[row*46+literal] = 0
            expected[pol_bit] = 1-negative
            expected[6211:6214] = [1, 1, 1]
            assert fuses(work / 'test.jed') == expected
            enabled, disabled = str(1 ^ oe_inverse), str(oe_inverse)
            vectors = []
            for state in (0, 1):
                vectors.append('C'+str(state)+enabled+'LH'[state]+'LH'[state ^ inverse])
                for external in (0, 1, 0):
                    vectors.append('0'+str(1-state)+disabled+str(external)+
                                   'LH'[external ^ inverse])
                vectors += ['00'+disabled+'ZX', '00'+disabled+'XX', '00XXX',
                            '0'+str(1-state)+enabled+'LH'[state]+'LH'[state ^ inverse],
                            'C'+str(1-state)+disabled+'0'+'LH'[inverse],
                            '0'+str(state)+enabled+'LH'[1-state]+'LH'[(1-state) ^ inverse]]
            header = f'ORDER:clk,a,en,{q},{observe};\nVECTORS:\n'
            (work / 'test.si').write_text(header+'\n'.join(vectors)+'\n')
            output = run('csim', ['-l', '-u', library, 'test'], work)
            assert re.findall(r'^\d{4}: (.*)$', output, re.M) == vectors
            assert 'invalid test value' not in output
            vector_count += len(vectors)
            # Accepting external input must not suppress the separate
            # direction mismatch when the output actively drives its pad.
            for control in (enabled, 'X'):
                wrong = [vectors[0], '00'+control+'0X']
                (work / 'test.si').write_text(header+'\n'.join(wrong)+'\n')
                text = run('csim', ['-l', '-u', library, 'test'], work, 1)
                assert 'user expected (0)' in text and 'invalid test value' not in text
            wrong = vectors.copy()
            wrong[2] = wrong[2][:-1]+'LH'[inverse]
            (work / 'test.si').write_text(header+'\n'.join(wrong)+'\n')
            assert 'user expected' in run('csim', ['-l', '-u', library, 'test'], work, 1)
            designs += 1

        # Buried register nodes remain output-only. They are not physical
        # pins and must not acquire numeric stimulus through this repair.
        for node in range(21, 27):
            work = root / f'buried-{node}'
            work.mkdir()
            (work / 'test.pld').write_text(
                f'Name test;Device p23s8;pin 1=clk;pin 2=a;pinnode {node}=r;r.d=a;')
            run('cupl', ['-am0', '-u', library, 'test.pld'], work)
            for level in ('0', '1'):
                (work / 'test.si').write_text('ORDER:clk,a,r;\nVECTORS:\n00'+level+'\n')
                assert 'invalid test value' in run('csim', ['-l', '-u', library, 'test'], work, 1)
        print(f'PAL23S8 pin direction: {designs} maps, {vector_count} vectors, {checks} checks')


if __name__ == '__main__':
    main()
