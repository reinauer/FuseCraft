#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check PAL23S8 observation against its six physical buried-register paths."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from defects import fuses

# AMD Programmable Logic Handbook/Data Book (1988), pp. 5-172, 5-173,
# 5-177. OBS selects inverted buried Q, independently of output polarity.
# Each selected buffer remains gated by that pin's output enable.
# pin: buried node, OE row, D row, BSR D row, feedback column, BSR column,
#      OE polarity fuse, output polarity fuse
CELLS = {
    18: (25, 9, 10, 20, 6, 10, 6214, 6215),
    17: (23, 26, 27, 35, 14, 18, 6218, 6219),
    16: (21, 43, 44, 56, 20, 22, 6220, 6221),
    15: (22, 76, 77, 66, 26, 24, 6222, 6223),
    14: (24, 97, 98, 89, 34, 30, 6224, 6225),
    13: (26, 112, 113, 106, 42, 38, 6226, 6227),
}


def invert(value):
    return None if value is None else 1-value


def mux(select, ordinary, observed):
    return observed if select == 1 else ordinary if select == 0 else (
        ordinary if ordinary == observed else None)


def text_level(value):
    return 'X' if value is None else value if value == 'Z' else 'LH'[value]


def main():
    jedec = len(sys.argv) > 2 and sys.argv[2] == "--jedec"
    mode = "-fl" if jedec else "-l"
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = designs = vectors_checked = 0
    with tempfile.TemporaryDirectory(prefix='pal23s8-observe-') as temp:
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

        for pin in CELLS:
            node, oe_row, data_row, bsr_row, column, bsr_col, oe_bit, pol_bit = CELLS[pin]
            for registered, negative, inverse, b_inverse, owner in itertools.product(
                    (True, False) if pin in (13, 18) else (True,),
                    (0, 1), (0, 1), (0, 1), ('q', 'r', 'buried')):
                work = root / f'{pin}-{registered}-{negative}-{inverse}-{b_inverse}-{owner}'
                work.mkdir()
                source = ('Name test;Device p23s8;pin 1=clk;pin 2=a;pin 3=b;'
                          'pin 4=obs;pin 5=en;' + f'pin {pin}={"!" if negative else ""}q;'
                          f'pinnode {node}=r;pin 19=pad;pin 12=buried;'
                          f'q{".d" if registered else ""}={"!" if inverse else ""}a;'
                          f'r.d={"!" if b_inverse else ""}b;q.oe=en;'
                          f'{owner}.obs=obs;pad=q{".io" if pin in (13, 18) else ""};buried=r;')
                (work / 'test.pld').write_text(source.replace(';', ';\n'))
                run('cupl', ['-jam0', '-u', library, 'test.pld'], work)
                # Predict every fuse, including unused contradictory rows,
                # common OBS, all selected polarities and feedback choices.
                expected = [0] * 6234

                def row(number, literal=None):
                    expected[46*number:46*(number+1)] = [1] * 46
                    if literal is not None:
                        expected[46*number+literal] = 0

                row(oe_row, 12)
                row(data_row, inverse)
                row(bsr_row, 4+b_inverse)
                row(132, 8)
                row(0)
                row(1, column+negative)
                row(123)
                row(124, bsr_col+1)
                expected[pol_bit] = 1-negative
                if pin in (13, 18):
                    expected[pol_bit+1] = int(not registered)
                    expected[pol_bit+2] = 1
                expected[6211:6214] = expected[6231:6234] = [1, 1, 1]
                actual = fuses(work / 'test.jed')
                assert actual == expected, (work.name, [i for i,(a,b) in enumerate(zip(actual,expected)) if a != b])
                vectors = []
                for a, b in itertools.product((0, 1), repeat=2):
                    q_state, r_state = a ^ inverse, b ^ b_inverse
                    vectors.append('C' + str(a) + str(b) + '01' +
                                   text_level(q_state) * 2 + text_level(r_state))
                    for data, obs, en in itertools.product((0, 1), (0, 1, None), (0, 1, None)):
                        normal = (q_state if registered else data ^ inverse) ^ negative
                        physical = mux(obs, normal, invert(r_state))
                        driven = physical if en == 1 else 'Z' if en == 0 else None
                        logical = invert(driven) if driven in (0, 1) and negative else driven
                        # A disabled, undriven physical feedback path is
                        # unknown. Explicit external drive is tested below.
                        pad = None if driven == 'Z' else logical
                        vectors.append('0' + str(data) + str(b) +
                                       ('X' if obs is None else str(obs)) +
                                       ('X' if en is None else str(en)) +
                                       text_level(logical) + text_level(pad) + text_level(r_state))
                # External pin levels must replace, not retain, a previous
                # driven observation value when OE is disabled.
                external_vectors = ['C1101' + text_level(1 ^ inverse)*2 +
                                    text_level(1 ^ b_inverse)]
                for external, obs in itertools.product((0, 1), (0, 1, None)):
                    external_vectors.append('000' + ('X' if obs is None else str(obs)) +
                                   '0' + str(external) + text_level(external) +
                                   text_level(1 ^ b_inverse))
                # Unknown buried state is never fabricated from D or from
                # the associated output register. OBS=0 still selects Q.
                vectors.extend([
                    'C0X01' + text_level(inverse)*2 + 'X',
                    '00X11XXX',
                    '00XX1XXX',
                    '00X01' + text_level(inverse)*2 + 'X',
                ])
                header = 'ORDER:clk,a,b,obs,en,q,pad,buried;\nVECTORS:\n'
                (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                output = run('csim', [mode, '-u', library, 'test'], work)
                assert len(re.findall(r'^\d{4}:', output, re.M)) == len(vectors)
                vectors_checked += len(vectors)
                designs += 1
                (work / 'test.si').write_text(header + '\n'.join(external_vectors) + '\n')
                # Every disabled observation pad accepts external drive;
                # ordinary and explicit .io feedback see the same level.
                output = run('csim', [mode, '-u', library, 'test'], work)
                assert re.findall(r'^\d{4}: (.*)$', output, re.M) == external_vectors
                errors = re.findall(r'\[(\w+)\]', output)
                assert errors == ['0026sa'], errors
                vectors_checked += len(external_vectors)
                wrong = vectors.copy()
                wrong[5] = wrong[5][:5] + ('H' if wrong[5][5] == 'L' else 'L') + wrong[5][6:]
                (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', [mode, '-u', library, 'test'], work, 1)

        # Explicit register feedback observes retained Q while OBS selects
        # buried Q at the pad. The outer two pins remain ordinary outputs.
        for pin, negative, inverse in itertools.product((13, 18), (0, 1), (0, 1)):
            node, oe_row, data_row, bsr_row, column, bsr_col, oe_bit, pol_bit = CELLS[pin]
            work = root / f'register-{pin}-{negative}-{inverse}'
            work.mkdir()
            source = ('Name test;Device p23s8;pin 1=clk;pin 2=a;pin 3=b;'
                      'pin 4=obs;pin 5=en;' + f'pin {pin}={"!" if negative else ""}q;'
                      f'pinnode {node}=r;pin 19=reg;pin 12=buried;'
                      f'q.d={"!" if inverse else ""}a;r.d=b;q.oe=en;'
                      'r.obs=obs;reg=q.dfb;buried=r;')
            (work / 'test.pld').write_text(source.replace(';', ';\n'))
            run('cupl', ['-jam0', '-u', library, 'test.pld'], work)
            expected = [0] * 6234
            for number, literal in [(oe_row, 12), (data_row, inverse),
                                    (bsr_row, 4), (132, 8), (0, None),
                                    (1, column+1), (123, None), (124, bsr_col+1)]:
                expected[number*46:(number+1)*46] = [1] * 46
                if literal is not None:
                    expected[number*46+literal] = 0
            expected[pol_bit] = 1-negative
            expected[6211:6214] = expected[6231:6234] = [1, 1, 1]
            assert fuses(work / 'test.jed') == expected
            vectors = []
            for a, b in itertools.product((0, 1), repeat=2):
                state = a ^ inverse
                vectors.append('C'+str(a)+str(b)+'01'+text_level(state)*2+text_level(b))
                for obs, en in itertools.product((0, 1, None), (0, 1, None)):
                    physical = mux(obs, state ^ negative, invert(b))
                    driven = physical if en == 1 else 'Z' if en == 0 else None
                    logical = invert(driven) if driven in (0, 1) and negative else driven
                    vectors.append('0'+str(1-a)+str(1-b)+
                                   ('X' if obs is None else str(obs))+
                                   ('X' if en is None else str(en))+
                                   text_level(logical)+text_level(state)+text_level(b))
            header = 'ORDER:clk,a,b,obs,en,q,reg,buried;\nVECTORS:\n'
            (work / 'test.si').write_text(header+'\n'.join(vectors)+'\n')
            run('csim', [mode, '-u', library, 'test'], work)
            designs += 1
            vectors_checked += len(vectors)

        # ABS need not carry unused buried registers. Observation of an
        # absent Q is unknown, including when a declaration names it but
        # supplies no equation. Without OBS the ordinary path is retained.
        for pin, negative, declare, observe in itertools.product(CELLS, (0, 1), (False, True), (False, True)):
            work = root / f'missing-{pin}-{negative}-{declare}-{observe}'
            work.mkdir()
            source = ('Name test;Device p23s8;pin 1=clk;pin 2=a;'
                      'pin 4=obs;pin 5=en;'+f'pin {pin}={"!" if negative else ""}q;'
                      'q.d=a;q.oe=en;')
            if declare:
                source += f'pinnode {CELLS[pin][0]}=r;'
            if observe:
                source += 'q.obs=obs;'
            (work / 'test.pld').write_text(source.replace(';', ';\n'))
            run('cupl', ['-jam0', '-u', library, 'test.pld'], work)
            expected = [0] * 6234
            for number, literal in [(CELLS[pin][1], 12), (CELLS[pin][2], 0)]:
                expected[number*46:(number+1)*46] = [1] * 46
                expected[number*46+literal] = 0
            expected[CELLS[pin][7]] = 1-negative
            if observe:
                expected[6072:6118] = [1]*8+[0]+[1]*37
            assert fuses(work / 'test.jed') == expected
            vectors = ['C001L', '0011'+('X' if observe else 'L'),
                       '00X1'+('X' if observe else 'L'), '0010Z',
                       'C101H', '0011'+('X' if observe else 'H'), '0001H']
            if jedec and observe:
                # The map includes constant-zero D for the unused BSR.
                # Each clock therefore establishes Q=0, unlike missing ABS state.
                observed = 1-negative
                vectors[1] = '0011'+text_level(observed)
                vectors[2] = '00X1'+text_level(mux(None, 0, observed))
                vectors[5] = '0011'+text_level(observed)
            (work / 'test.si').write_text('ORDER:clk,a,obs,en,q;\nVECTORS:\n'+'\n'.join(vectors)+'\n')
            run('csim', [mode, '-u', library, 'test'], work)
            designs += 1
            vectors_checked += len(vectors)
        print(f'PAL23S8 observation: {designs} maps, {vectors_checked} vectors, {checks} checks')


if __name__ == '__main__':
    main()
