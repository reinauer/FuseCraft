#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL22XP10 raw arrays, pad feedback, polarity and compiler maps."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC
from defects import fuses


# AMD Programmable Logic Handbook/Data Book (1988), pp.5-271, 5-275 and
# 5-279: ninety 44-input products, ten independent OE terms and eight
# data terms per output, split into two and six products feeding XOR.
# Both package drawings retain twelve inputs.
INPUTS = [(2, 0), (1, 2), *[(p, 4*(p-2)) for p in range(3, 12)], (13, 38)]
OUTPUTS = list(range(23, 13, -1))
FEEDBACK = [40, *range(6, 35, 4), 42]
QF, WIDTH, POLARITY = 3970, 44, 3960


def product(bits, row, *columns):
    bits[row*WIDTH:(row+1)*WIDTH] = [1]*WIDTH
    for column in columns:
        bits[row*WIDTH+column] = 0


def blank(phase=0, enabled=True):
    bits = [0]*POLARITY + [(mc+phase) % 2 for mc in range(10)]
    if enabled:
        for mc in range(10):
            product(bits, 9*mc)
    return bits


def write_map(path, bits, name, pins):
    path.write_text('\x02' + (f'Device {name}\n' if name else 'raw\n') +
                    f'*QF{len(bits)}*QP{pins}*L0 ' + ''.join(map(str, bits)) + '*\x030000\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='pal22xp10-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            result = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                                    capture_output=True, text=True, timeout=60)
            checks += 1
            assert result.returncode == expected, (work.name, args, result.stdout, result.stderr)
            return result.stdout + result.stderr

        def simulate(work, order, vectors, flags='-fl', device=None, negative=False):
            header = 'ORDER:' + ','.join(order) + ';\nVECTORS:\n'
            path = work / 'test.si'
            path.write_text(header + '\n'.join(vectors) + '\n')
            args = [flags, '-u', library, *([device] if device else []), 'test']
            text = run('csim', args, work)
            assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors), text
            if negative:
                wrong = vectors.copy()
                assert wrong[-1][-1] in 'LH'
                wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
                path.write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', args, work, 1)
                path.write_text(header + '\n'.join(vectors) + '\n')

        for lcc in (False, True):
            name = 'p22xp10' + ('lcc' if lcc else '')
            pins = 28 if lcc else 24
            physical = lambda p: DIP24_TO_LCC[p] if lcc else p
            work = root / name
            work.mkdir()

            def write(bits, filename='test.jed', device=name, qp=pins):
                write_map(work / filename, bits, device, qp)

            # Every row sees each dedicated-input literal, with both
            # output polarities. The OE row is not part of the data sum.
            for index, (pin, column), inverse in itertools.product(range(90), INPUTS, (0, 1)):
                mc, within = divmod(index, 9)
                phase = (index+column//2+inverse) % 2
                bits = blank(phase)
                product(bits, index, column+inverse)
                write(bits)
                vectors = [str(a) + ''.join(
                    'Z' if cell == mc and within == 0 and not (a ^ inverse) else
                    'LH'[1 ^ bits[POLARITY+cell] ^ (a ^ inverse if cell == mc and within else 0)]
                    for cell in range(10)) for a in (0, 1, 0)]
                simulate(work, ['P'+str(physical(pin)), *['P'+str(physical(p)) for p in OUTPUTS]], vectors)

            # Two active XOR operands must cancel; a single OR bank
            # cannot implement this truth table. Cover every cross-bank
            # product pair with both literal and output polarities.
            for mc, left, right, phase, inverse in itertools.product(range(10), range(2), range(6), (0, 1), (0, 1)):
                bits = blank(phase)
                product(bits, 9*mc+1+left, inverse)
                product(bits, 9*mc+3+right, 4)
                write(bits)
                vectors = [str(a)+str(b)+'LH'[1 ^ bits[POLARITY+mc] ^ a ^ inverse ^ b]
                           for a,b in itertools.product((0,1), repeat=2)]
                simulate(work, ['P'+str(physical(p)) for p in (2,3,OUTPUTS[mc])], vectors, negative=True)

            # A disabled I/O must feed back its externally driven pad.
            # Exercise every pad against every other cell in both senses.
            for source, target, phase, inverse in itertools.product(range(10), range(10), (0, 1), (0, 1)):
                if source == target:
                    continue
                bits = blank(phase, False)
                product(bits, 9*target)
                product(bits, 9*target+1, FEEDBACK[source]+inverse)
                write(bits)
                vectors = [str(a)+'LH'[1 ^ bits[POLARITY+target] ^ a ^ inverse] for a in (0, 1, 0)]
                simulate(work, ['P'+str(physical(OUTPUTS[p])) for p in (source, target)], vectors, negative=True)

            # Driven-pad feedback includes both XOR operands and the
            # source polarity, independently of the receiving polarity.
            for source,target,phase,inverse in itertools.product(range(10),range(10),(0,1),(0,1)):
                if source==target:continue
                bits=blank(phase,False)
                product(bits,9*source);product(bits,9*target)
                product(bits,9*source+1,0);product(bits,9*source+3,4)
                product(bits,9*target+1,FEEDBACK[source]+inverse)
                write(bits);vectors=[]
                for a,b in itertools.product((0,1),repeat=2):
                    driven=a^b^1^bits[POLARITY+source]
                    target_value=driven^inverse^1^bits[POLARITY+target]
                    vectors.append(str(a)+str(b)+'LH'[driven]+'LH'[target_value])
                simulate(work,['P'+str(physical(p)) for p in (2,3,OUTPUTS[source],OUTPUTS[target])],vectors,negative=True)

            # Constant and contradictory products retain their Boolean
            # meaning independently of output polarity.
            for literals, value in (((), 1), ((0, 1), 0)):
                bits = blank()
                for mc in range(10):
                    product(bits, 9*mc+1, *literals)
                write(bits)
                simulate(work, ['P'+str(physical(p)) for p in OUTPUTS],
                         [''.join('LH'[value ^ (1-bits[POLARITY+mc])] for mc in range(10))], negative=True)

            base, split, opposite = blank(), blank(), blank()
            for mc in range(10):
                product(base, 9*mc+1, 0)
                product(base, 9*mc+3, 8)
                product(split, 9*mc+1, 0, 4)
                product(split, 9*mc+2, 0, 5)
                product(split, 9*mc+3, 8, 4)
                product(split, 9*mc+4, 8, 5)
                product(opposite, 9*mc+1, 0)
                product(opposite, 9*mc+3, 8)
            opposite[-1] ^= 1
            for filename, bits in [('base.jed', base), ('split.jed', split), ('opposite.jed', opposite)]:
                write(bits, filename)
            assert 'Equivalent:' in run('jedcompare', ['base.jed', 'split.jed'], work)
            assert 'Not equivalent:' in run('jedcompare', ['base.jed', 'opposite.jed'], work, 1)
            exclusive, inclusive = blank(), blank()
            for mc in range(10):
                product(exclusive,9*mc+1,0,9)
                product(exclusive,9*mc+2,1,8)
                product(inclusive,9*mc+1,0)
                product(inclusive,9*mc+2,8)
            write(exclusive,'exclusive.jed');write(inclusive,'inclusive.jed')
            assert 'Equivalent:' in run('jedcompare',['base.jed','exclusive.jed'],work)
            assert 'Not equivalent:' in run('jedcompare',['base.jed','inclusive.jed'],work,1)
            state = run('jedcompare', ['--list-state', 'base.jed'], work)
            assert not re.search(r'\bR\d+=', state), state
            assert 'Equivalent:' in run('jedcompare', ['--sequential', 'base.jed', 'split.jed'], work)

            # Keep valid vectors while checking map admission. Interactive
            # simulation permits an explicit package override; comparison
            # requires the map's QP to agree with the chosen interface.
            write(base)
            order, vectors = ['P'+str(physical(2)), 'P'+str(physical(4)), 'P'+str(physical(23))], ['00H', '10L', '11H']
            simulate(work, order, vectors)
            for bits in (base[:-1], base+[0]):
                write(bits)
                text = run('csim', ['-fl', '-u', library, name, 'test'], work, 1)
                assert f'has {len(bits)} fuses, device {name} has {QF}' in text
            for title in ('', 'p20r8'):
                write(base, device=title)
                text = run('csim', ['-fl', '-u', library, 'test'], work, 1)
                assert 'no device for JEDEC file' in text
                assert 'no supported device matches this map' in text
            other_pins = 24 if lcc else 28
            write(base, qp=other_pins)
            simulate(work, order, vectors, device=name)
            text = run('jedcompare', ['test.jed', 'test.jed'], work, 2)
            assert f'has QP{other_pins}, device {name} has {pins} pins' in text
            write(base, device='')
            simulate(work, ['P'+str(physical(2)), 'P'+str(physical(4)), 'P'+str(physical(23))], ['00H', '10L', '11H'], device=name.upper())

            # Compiler maps use a separate full-map oracle, including OE,
            # every unused row and every polarity bit; then both simulation
            # paths see the same physical pin assignment and named polarity.
            for (pin, column), phase, inverse in itertools.product(INPUTS, (0, 1), (0, 1)):
                source = f'Name test; Device {name}; pin {physical(pin)}=a;'
                expected = [0]*QF
                for mc, output in enumerate(OUTPUTS):
                    negative = (mc+phase) % 2
                    source += f'pin {physical(output)}={"!" if negative else ""}q{mc};q{mc}={"!" if inverse else ""}a;'
                    product(expected, 9*mc)
                    product(expected, 9*mc+1, column+inverse)
                    expected[POLARITY+mc] = 1-negative
                (work / 'test.pld').write_text(source)
                run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
                assert fuses(work / 'test.jed') == expected, (name, pin, phase, inverse)
                maps += 1
                for flags in ('-l', '-fl'):
                    simulate(work, ['a', *[f'q{mc}' for mc in range(10)]],
                             [str(a)+'LH'[a ^ inverse]*10 for a in (0, 1, 0)], flags, negative=True)
                (work / 'test.pld').unlink()
    print(f'PASS: {maps} full compiler maps; {checks} PAL22XP10 checks')


if __name__ == '__main__':
    main()
