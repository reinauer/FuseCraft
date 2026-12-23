#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL20XRP two-plus-six XOR products and pre-register polarity."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC

# AMD PAL Device Data Book (1988), pp.5-278 through 5-283. The
# registered XOR operands contain two and six products respectively.
OUTPUTS = list(range(23, 13, -1))
COLUMNS = [p for pair in zip(range(2, 12), OUTPUTS) for p in pair]
NAMES = {f'p20xrp{n}{suffix}' for n in (4, 6, 8, 10) for suffix in ('', 'lcc')}


def geometry(name):
    count = int(name.removesuffix('lcc')[6:])
    registered = set(range((10-count)//2, (10+count)//2))
    starts, cursor = [], 0
    for mc in range(10):
        starts.append(cursor)
        cursor += 8 if mc in registered else 9
    mapping = DIP24_TO_LCC if name.endswith('lcc') else tuple(range(25))
    return mapping, registered, starts, cursor


def row(bits, index, *literals):
    bits[index*40:(index+1)*40] = [1]*40
    for literal in literals:
        bits[index*40+literal] = 0


def blank(registered, starts, rows, polarities):
    bits = [0]*(rows*40) + list(polarities)
    for mc in set(range(10))-registered:
        row(bits, starts[mc])
    return bits


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent/'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal20xrp-') as tmp:
        root = Path(tmp)
        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir/(tool+('.exe' if os.name == 'nt' else ''))
            result = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                                    capture_output=True, text=True, timeout=60)
            checks += 1
            assert result.returncode == expected, (work.name, tool, args, result.returncode, result.stdout, result.stderr)
            return result.stdout+result.stderr

        for name in sorted(NAMES):
            work = root/name
            work.mkdir()
            mapping, registered, starts, rows = geometry(name)
            pins = 28 if name.endswith('lcc') else 24
            def write_map(bits, file='test.jed', title=True, qp=None):
                header = f'Device {name}' if title else 'raw'
                (work/file).write_text(f'\x02{header}*QF{len(bits)}*QP{pins if qp is None else qp}*L0 '+
                                       ''.join(map(str, bits))+'*\x030000\n')
            def simulate(numbers, vectors, directives=''):
                header = directives+'ORDER:'+','.join('P'+str(mapping[p]) for p in numbers)+';\nVECTORS:\n'
                (work/'test.si').write_text(header+'\n'.join(vectors)+'\n')
                result = run('csim', ['-fl', '-u', library, name, 'test'], work)
                assert len(re.findall(r'^\d{4}:', result, re.M)) == len(vectors)
                wrong = vectors.copy()
                assert wrong[-1][-1] in 'LH'
                wrong[-1] = wrong[-1][:-1]+('H' if wrong[-1][-1] == 'L' else 'L')
                (work/'test.si').write_text(header+'\n'.join(wrong)+'\n')
                assert 'user expected' in run('csim', ['-fl', '-u', library, name, 'test'], work, 1)

            for phase in (0, 1):
                polarity = [(mc+phase)%2 for mc in range(10)]
                # Every physical row and both literals, at both selector values.
                for index, inverse in itertools.product(range(rows), (0, 1)):
                    mc = max(i for i, start in enumerate(starts) if start <= index)
                    oe = mc not in registered and index == starts[mc]
                    bits = blank(registered, starts, rows, polarity)
                    row(bits, index, inverse)
                    write_map(bits)
                    vectors = []
                    for a in (0, 1, 0):
                        values = ''.join('Z' if i == mc and oe and not (a^inverse) else
                                         'LH'[1^polarity[i]^((a^inverse) if i == mc and not oe else 0)]
                                         for i in range(10))
                        vectors.append('C'+str(a)+values)
                    if vectors[-1][-1] == 'Z':
                        vectors.append('C'+str(1^inverse)+''.join('LH'[1^p] for p in polarity))
                    simulate([1, 2, *OUTPUTS], vectors)

                # All dedicated inputs enter both XOR operands, with
                # independent cancellation and combinational polarity.
                for pin, inverse in itertools.product(range(2, 12), (0, 1)):
                    bits = blank(registered, starts, rows, polarity)
                    for mc in range(10):
                        row(bits, starts[mc]+(0 if mc in registered else 1), 2*COLUMNS.index(pin)+inverse)
                        if mc in registered: row(bits, starts[mc]+2, 4)
                    write_map(bits)
                    events = [(a, a) for a in (0, 1, 0)] if pin == 3 else itertools.product((0, 1, 0), repeat=2)
                    vectors = ['C'+(str(a) if pin == 3 else f'{a}{b}')+''.join(
                        'LH'[1^polarity[mc]^a^inverse^(b if mc in registered else 0)] for mc in range(10)) for a, b in events]
                    simulate([1, pin, *([] if pin == 3 else [3]), *OUTPUTS], vectors)

                # Reset sets raw Q low regardless of polarity. Held/falling
                # clocks do not capture, and OE never stops a rising edge.
                bits = blank(registered, starts, rows, polarity)
                for mc in range(10): row(bits, starts[mc]+(0 if mc in registered else 1), 0)
                write_map(bits)
                states = [0]*10
                vectors = []
                previous = '0'
                for clk, a, disable in [('0', 0, 0), ('0', 1, 0), ('1', 1, 0), ('1', 0, 0),
                                        ('0', 0, 0), ('C', 0, 1), ('0', 1, 0), ('C', 1, 1), ('0', 0, 0)]:
                    if clk == 'C' or clk == '1' and previous == '0':
                        states = [a^p for p in polarity]
                    previous = '0' if clk == 'C' else clk
                    vectors.append(f'{clk}{a}{disable}'+''.join('Z' if mc in registered and disable else
                        'LH'[1^(states[mc] if mc in registered else a^polarity[mc])] for mc in range(10)))
                simulate([1, 2, 13, *OUTPUTS], vectors)

                for source in range(10):
                    dest = next(mc for mc in sorted(registered) if mc != source)
                    bits = blank(registered, starts, rows, polarity)
                    row(bits, starts[source]+(0 if source in registered else 1), 0)
                    if source not in registered: row(bits, starts[source], 8)
                    row(bits, starts[dest], 2*COLUMNS.index(OUTPUTS[source]))
                    write_map(bits)
                    states = [0]*10
                    vectors = []
                    for a, en, external in itertools.product((0, 1), repeat=3):
                        for clk in ('0', 'C', '0'):
                            level = 1^states[source] if source in registered else 1^a^polarity[source] if en else external
                            if clk == 'C':
                                states[dest] = level^polarity[dest]
                                if source in registered: states[source] = a^polarity[source]
                            pad = ('Z' if not en else 'LH'[1^states[source]]) if source in registered else ('LH'[1^a^polarity[source]] if en else str(external))
                            output = 'Z' if not en else 'LH'[1^states[dest]]
                            vectors.append(f'{clk}{a}{en}{1-en}{pad}{output}')
                    vectors.append('0010'+('LH'[1^states[source]] if source in registered else 'LH'[1^polarity[source]])+'LH'[1^states[dest]])
                    simulate([1, 2, 4, 13, OUTPUTS[source], OUTPUTS[dest]], vectors)

                bits = blank(registered, starts, rows, polarity)
                write_map(bits)
                for mc in registered:
                    for term in (0, 1, 2, 7):
                        simulate([1, OUTPUTS[mc]], ['C'+'LH'[polarity[mc]]], f'STUCKH {40*(starts[mc]+term)};\n')

            # Distinct row permutations are equivalent from reset and from
            # arbitrary matching register states. Changed polarity is not.
            polarity = [mc%2 for mc in range(10)]
            bits = blank(registered, starts, rows, polarity)
            for mc in range(10): row(bits, starts[mc]+(0 if mc in registered else 1), 0)
            other = bits.copy()
            for mc in range(10):
                start = 40*(starts[mc]+(0 if mc in registered else 1))
                other[start:start+80] = other[start+40:start+80]+other[start:start+40]
            write_map(bits, 'left.jed'); write_map(other, 'right.jed')
            listing = run('jedcompare', ['--list-state', 'left.jed'], work)
            states = re.findall(r'^(R\d+)=([01X])$', listing, re.M)
            assert set(states) == {(f'R{mapping[OUTPUTS[mc]]}', '0') for mc in registered}
            args = ['--sequential', '--max-states', '32768']
            assert 'Equivalent:' in run('jedcompare', [*args, 'left.jed', 'right.jed'], work)
            seed = ','.join(state+'=seed'+state for state, value in states)
            assert 'Equivalent:' in run('jedcompare', [*args, '--preload-left', seed, '--preload-right', seed, 'left.jed', 'right.jed'], work)
            other[40*rows+min(registered)] ^= 1
            write_map(other, 'right.jed')
            assert 'Not equivalent' in run('jedcompare', [*args, 'left.jed', 'right.jed'], work, 1)
            zero = ','.join(state+'=0' for state, value in states)
            one = ','.join(state+'=1' for state, value in states)
            assert 'Step 0:' in run('jedcompare', [*args, '--preload-left', zero, '--preload-right', one, 'left.jed', 'left.jed'], work, 1)
            write_map(bits, title=False)
            run('csim', ['-fl', 'test'], work, 1)
            write_map(bits, qp=pins+1)
            assert f'QP{pins+1}' in run('jedcompare', ['test.jed', 'test.jed'], work, 2)
            write_map(bits[:-1])
            assert f'has {len(bits)-1} fuses' in run('csim', ['-fl', name, 'test'], work, 1)
    print(f'PASS: {checks} PAL20XRP raw-array, polarity, feedback and equivalence checks')


if __name__ == '__main__':
    main()
