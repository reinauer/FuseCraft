#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL20X split XOR products, register controls and package feedback."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC, DIP24_TO_MLCC

# AMD PAL Device Data Book (1988), pp.5-113 through 5-121.
# Fuse rows use a dense four-row group per output. The schematic spaces
# groups eight row numbers apart but does not insert unused fuse rows.
COLUMNS = [p for pair in zip(range(2, 12), range(23, 13, -1)) for p in pair]
OUTPUTS = list(range(23, 13, -1))
NAMES = {f'p20x{n}{suffix}' for n in (4, 8, 10) for suffix in ('', 'lcc', 'mlcc')}


def geometry(name):
    suffix = 'mlcc' if name.endswith('mlcc') else 'lcc' if name.endswith('lcc') else ''
    count = int(name[4:len(name)-len(suffix)] if suffix else name[4:])
    mapping = {'': tuple(range(25)), 'lcc': DIP24_TO_LCC, 'mlcc': DIP24_TO_MLCC}[suffix]
    return mapping, set(range((10-count)//2, (10+count)//2))


def row(bits, index, *literals):
    bits[index*40:(index+1)*40] = [1]*40
    for literal in literals:
        bits[index*40+literal] = 0


def blank(registered):
    bits = [0]*1600
    for mc in set(range(10))-registered:
        row(bits, mc*4)
    return bits


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal20x-') as tmp:
        root = Path(tmp)
        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == expected, (work.name, tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout+p.stderr

        for name in sorted(NAMES):
            work = root/name
            work.mkdir()
            mapping, registered = geometry(name)
            physical = lambda pin: mapping[pin]
            pins = 24 if len(mapping) == 25 and mapping[24] == 24 else 28
            def write_map(bits, file='test.jed', title=True, qp=None):
                header = f'Device {name}' if title else 'raw'
                (work/file).write_text(f'\x02{header}*QF{len(bits)}*QP{pins if qp is None else qp}*L0 ' +
                                       ''.join(map(str, bits))+'*\x030000\n')
            def order(*numbers):
                return ['P'+str(physical(p)) for p in numbers]
            def simulate(numbers, vectors, directives=''):
                header = directives+'ORDER:'+','.join(order(*numbers))+';\nVECTORS:\n'
                (work/'test.si').write_text(header+'\n'.join(vectors)+'\n')
                result = run('csim', ['-fl', '-u', library, name, 'test'], work)
                assert len(re.findall(r'^\d{4}:', result, re.M)) == len(vectors)
                wrong = vectors.copy()
                assert wrong[-1][-1] in 'LH'
                wrong[-1] = wrong[-1][:-1]+('H' if wrong[-1][-1]=='L' else 'L')
                (work/'test.si').write_text(header+'\n'.join(wrong)+'\n')
                assert 'user expected' in run('csim', ['-fl', '-u', library, name, 'test'], work, 1)

            # Every row and literal independently, including every OE row.
            for index, inverse in itertools.product(range(40), (0, 1)):
                mc, term = divmod(index, 4)
                bits = blank(registered)
                row(bits, index, inverse)
                write_map(bits)
                vectors = []
                for a in (0, 1, 0):
                    outputs = ''.join('Z' if i == mc and mc not in registered and term == 0 and not (a^inverse)
                                      else 'LH'[1 ^ (a^inverse if i==mc and (term or mc in registered) else 0)]
                                      for i in range(10))
                    vectors.append('C'+str(a)+outputs)
                # A changed final output must be binary even when the tested OE is off.
                if vectors[-1][-1]=='Z':
                    vectors.append('C'+str(1^inverse)+'H'*10)
                simulate([1, 2, *OUTPUTS], vectors)

            # Both OR pairs feed the XOR. Terms within a pair OR together;
            # simultaneous true operands cancel, rather than being ORed.
            for pin, inverse in itertools.product(range(2, 12), (0, 1)):
                bits = blank(registered)
                for mc in range(10):
                    row(bits, mc*4+(0 if mc in registered else 1), 2*COLUMNS.index(pin)+inverse)
                    if mc in registered:
                        row(bits, mc*4+2, 4)  # pin3, other XOR operand
                write_map(bits)
                if pin == 3:
                    vectors = ['C'+str(a)+''.join('LH'[1^inverse if mc in registered else 1^a^inverse]
                               for mc in range(10)) for a in (0, 1, 0)]
                    simulate([1, pin, *OUTPUTS], vectors)
                else:
                    vectors = ['C'+f'{a}{b}'+''.join('LH'[1^a^inverse^(b if mc in registered else 0)]
                               for mc in range(10)) for a,b in itertools.product((0,1,0), repeat=2)]
                    simulate([1, pin, 3, *OUTPUTS], vectors)

            # Power-up, held clock, falling edge and clocks while disabled.
            bits = blank(registered)
            for mc in range(10):
                row(bits, mc*4+(0 if mc in registered else 1), 0)
            write_map(bits)
            state = 0
            vectors = []
            previous = '0'
            for clk,a,disable in [('0',0,0),('0',1,0),('1',1,0),('1',0,0),('0',0,0),
                                  ('C',0,1),('0',1,0),('C',1,1),('0',0,0)]:
                if clk=='C' or clk=='1' and previous=='0': state=a
                previous = '0' if clk=='C' else clk
                vectors.append(f'{clk}{a}{disable}'+''.join('Z' if mc in registered and disable else
                               'LH'[1^(state if mc in registered else a)] for mc in range(10)))
            simulate([1,2,13,*OUTPUTS], vectors)

            # Raw register feedback stays Q-bar while the pad is disabled.
            # Combinational feedback follows an externally driven pad.
            for source in range(10):
                dest = next(mc for mc in sorted(registered) if mc != source)
                for inverse in (0,1):
                    bits = blank(registered)
                    row(bits, source*4+(0 if source in registered else 1), 0)
                    if source not in registered: row(bits, source*4, 8)  # pin4=OE
                    row(bits, dest*4, 2*COLUMNS.index(OUTPUTS[source])+inverse)
                    write_map(bits)
                    states = [0]*10
                    vectors=[]
                    for a,en,external in itertools.product((0,1), repeat=3):
                        for clk in ('0','C','0'):
                            level = 1^states[source] if source in registered else 1^a if en else external
                            if clk=='C':
                                states[dest] = level^inverse
                                if source in registered: states[source]=a
                            pad = ('Z' if not en else 'LH'[1^states[source]]) if source in registered else ('LH'[1^a] if en else str(external))
                            out = 'Z' if not en else 'LH'[1^states[dest]]
                            vectors.append(f'{clk}{a}{en}{1-en}{pad}{out}')
                    vectors.append('0010' + ('LH'[1^states[source]] if source in registered else 'H')+'LH'[1^states[dest]])
                    simulate([1,2,4,13,OUTPUTS[source],OUTPUTS[dest]], vectors)

            # Preserve false physical rows and XOR boundaries for faults.
            bits=blank(registered)
            write_map(bits)
            for mc in registered:
                for term in range(4):
                    simulate([1, OUTPUTS[mc]], ['CL'], f'STUCKH {40*(4*mc+term)};\n')

            # Reorder each OR pair: a non-reflexive sequential equivalence
            # proof, from reset and from arbitrary corresponding preloads.
            bits=blank(registered)
            for mc in range(10): row(bits,4*mc+(0 if mc in registered else 1),0)
            other=bits.copy()
            for mc in range(10):
                start=40*(4*mc+(0 if mc in registered else 1))
                other[start:start+80]=other[start+40:start+80]+other[start:start+40]
            write_map(bits,'left.jed');write_map(other,'right.jed')
            listing=run('jedcompare',['--list-state','left.jed'],work)
            states=re.findall(r'^(R\d+)=([01X])$',listing,re.M)
            assert set(states)=={(f'R{physical(OUTPUTS[mc])}','0') for mc in registered}
            args=['--sequential','--max-states','32768']
            assert 'Equivalent:' in run('jedcompare',[*args,'left.jed','right.jed'],work)
            seed=','.join(s+'=seed'+s for s,v in states)
            assert 'Equivalent:' in run('jedcompare',[*args,'--preload-left',seed,'--preload-right',seed,'left.jed','right.jed'],work)
            row(other,4*min(registered)+2)
            write_map(other,'right.jed')
            assert 'Not equivalent' in run('jedcompare',[*args,'left.jed','right.jed'],work,1)
            zero=','.join(s+'=0' for s,v in states);one=','.join(s+'=1' for s,v in states)
            assert 'Step 0:' in run('jedcompare',[*args,'--preload-left',zero,'--preload-right',one,'left.jed','left.jed'],work,1)

            write_map(bits,title=False)
            run('csim',['-fl','test'],work,1)
            write_map(bits,qp=pins+1)
            assert f'QP{pins+1}' in run('jedcompare',['test.jed','test.jed'],work,2)
            write_map(bits[:-1])
            assert 'has 1599 fuses' in run('csim',['-fl',name,'test'],work,1)
    print(f'PASS: {checks} PAL20X product, feedback, control and equivalence checks')


if __name__ == '__main__':
    main()
