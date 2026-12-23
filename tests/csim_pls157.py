#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Independent PLS157 shared-array, fold-back and register-control maps."""
import itertools
import os
import re
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT/'tools'))
from devlang import binary, catalog

# Signetics PLS157 logic/program tables. Numbered coordinates:
# Data I/O Logic Diagram Package, September 1990, printed page 49.
B_PINS = [6, 7, 8, 9, 12, 19]
F_PINS = list(range(13,19))
B_COUNT, F_COUNT = 6, 6
BANK_FUSES = (2106, 2104)
BANK_PINS = (F_PINS[:4], F_PINS[4:])
B_ROWS = tuple(1761 + 33*i for i in range(B_COUNT))
LOAD_ROWS = (1728, 1959)
INPUTS = [2, 3, 4, 5] + F_PINS + B_PINS
COLUMNS = {p: 2*i for i, p in enumerate(INPUTS)}


def blank():
    bits = [0]*2108
    bits[2091] = 1
    bits[2098:2104] = [1]*6
    bits[2104:2108] = [1, 0, 1, 0]
    return bits


def term(bits, number, literals=(), outputs=(), complement=False, generate=False):
    first = 54*number
    bits[first:first+54] = [1]*54
    for column in literals:
        bits[first+column] = 0
    bits[first+32] = int(not complement)
    bits[first+33] = int(not generate)
    for column in outputs:
        bits[first+column] = 0


def control(bits, first, literals=(), complement=False):
    bits[first:first+33] = [1]*33
    for column in literals:
        bits[first+column] = 0
    bits[first+32] = int(not complement)


def async_controls(bits, bank, preset, reset):
    if bank == 0:
        term(bits, 30, preset, [41])
        term(bits, 31, reset, [40])
    else:
        control(bits, 2025, preset)
        control(bits, 1992, reset)


def jed(bits, name='f157', pins=20):
    return '\x02'+(f'Device {name}\n' if name else 'raw\n')+f'*QF{len(bits)}*QP{pins}*L0 '+''.join(map(str,bits))+'*\x030000\n'


def conjunction(values):
    values = list(values)
    return 0 if 0 in values else None if None in values else 1


def disjunction(values):
    values = list(values)
    return 1 if 1 in values else None if None in values else 0


def inverse(value):
    return None if value is None else 1-value


def settle(bits, state, external):
    bvalues = [external.get(p) for p in B_PINS]
    complement = 0
    previous = None
    for _ in range(64):
        values = [external.get(p) for p in INPUTS]
        values[4:10] = state
        values[10:] = bvalues

        def product(first):
            literals = []
            for i, value in enumerate(values):
                high, low = bits[first+2*i:first+2*i+2]
                if not high and not low:
                    return 0
                if not high: literals.append(value)
                if not low: literals.append(inverse(value))
            if not bits[first+32]: literals.append(complement)
            return conjunction(literals)

        terms = [product(54*i) for i in range(32)]

        def total(column):
            return disjunction(terms[i] for i in range(32) if not bits[54*i+column])

        fc = product(2058)
        next_complement = inverse(disjunction([total(33)]+([] if bits[2091] else [fc])))
        enables = [product(B_ROWS[i]) for i in range(B_COUNT)]
        drives = [(total(39-i) if bits[2097-i] else inverse(total(39-i)))
                  if enables[i] else None for i in range(B_COUNT)]
        next_b = [drives[i] if enables[i] else external.get(p) for i, p in enumerate(B_PINS)]
        presets = [total(41), product(2025)]
        resets = [total(40), product(1992)]
        next_state = [1 if presets[int(i>=4)] else 0 if resets[int(i>=4)] else q
                      for i, q in enumerate(state)]
        current = next_b, next_complement, next_state
        if current == previous:
            outputs = dict(zip(B_PINS, drives))
            data = []
            for i, p in enumerate(F_PINS):
                bank = int(i>=4)
                first = BANK_FUSES[bank]
                choice = bits[first]+2*bits[first+1]
                enabled = choice < 2 or (choice == 2 and external.get(11) == 0)
                outputs[p] = inverse(state[i]) if enabled else None
                pad = outputs[p] if enabled else external.get(p)
                load = product(LOAD_ROWS[bank])
                j = disjunction([total(52-2*i), conjunction([load, inverse(pad)])])
                k = disjunction([total(53-2*i), conjunction([load, pad]),
                                 0 if bits[2103-i] else conjunction([inverse(fc), inverse(j)])])
                candidate = disjunction([conjunction([j, inverse(state[i])]),
                                         conjunction([inverse(k), state[i]])])
                data.append(1 if presets[bank] else 0 if resets[bank] else candidate)
            return next_state, data, outputs
        previous = current
        bvalues, complement, state = current
    raise AssertionError('oscillating independent PLS157 circuit')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent/'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    maps = checks = vector_count = 0
    with tempfile.TemporaryDirectory(prefix='pls157-raw-') as tmp:
        work = Path(tmp)

        def run(tool, args, expected=0, timeout=30):
            nonlocal checks
            exe = bindir/(tool+('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str,args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=timeout)
            checks += 1
            assert p.returncode == expected, (args, p.returncode, p.stdout, p.stderr)
            return p.stdout+p.stderr

        def simulate(bits, steps, negative=False, directive='', changing_direction=None, reference=None):
            nonlocal maps, vector_count
            oracle_bits = bits if reference is None else reference
            state, previous_clock = [0]*F_COUNT, 0  # Explicit catalog startup convention.
            order = [1, 2, 3, 4, 5, 11] + B_PINS + F_PINS
            vectors = []
            for change in steps:
                external = {p: 0 for p in order}
                external.update({p: None for p in B_PINS+F_PINS})
                external.update(change)
                state, data, outputs = settle(oracle_bits, state, external)
                if external[1] and not previous_clock:
                    state = data
                    state, data, outputs = settle(oracle_bits, state, external)
                previous_clock = external[1]
                assert all(q in (0,1) for q in state), (change, state)
                vectors.append(''.join(str(external[p]) if p <= 5 or p == 11 or p in change else
                                       'Z' if outputs[p] is None else 'LH'[outputs[p]] for p in order))
            (work/'test.jed').write_text(jed(bits))
            header = directive+'ORDER:'+','.join(f'P{p}' for p in order)+';\nVECTORS:\n'
            (work/'test.si').write_text(header+'\n'.join(vectors)+'\n')
            trace=run('csim', ['-fl','-u',library,'test'],1 if changing_direction else 0)
            if changing_direction:
                # Numeric SI levels drive an input and also demand input
                # direction. A self-enable gate can turn that pad into an
                # output of the same level. Check the full physical trace
                # and require that only this deliberate direction mismatch
                # is diagnosed, rather than ignoring simulation failures.
                actual=re.findall(r'^\d+: ([01XLHZ]+)$',trace,re.M)
                normalize=lambda value:value.translate(str.maketrans('LH','01'))
                assert list(map(normalize,actual))==list(map(normalize,vectors)),(actual,vectors)
                errors=re.findall(r'user expected \([01]\) for (P\d+)',trace)
                assert errors and set(errors)=={f'P{changing_direction}'},trace
                assert trace.count('[0019sa]')==len(errors),trace
            if negative:
                wrong = vectors.copy()
                wrong[-1] = wrong[-1][:-1]+('L' if wrong[-1][-1]=='H' else 'H')
                (work/'test.si').write_text(header+'\n'.join(wrong)+'\n')
                assert 'user expected' in run('csim',['-fl','-u',library,'test'],1)
            maps += 1
            vector_count += len(vectors)

        # Every shared product, literal polarity and B sum route. Independent
        # term and destination strides ensure the whole main plane is used.
        for row, column in itertools.product(range(32), range(32)):
            source = INPUTS[column//2]
            dest = (row+column//2)%B_COUNT
            if B_PINS[dest] == source: dest = (dest+1)%B_COUNT
            bits = blank()
            term(bits,row,[column],[39-dest])
            control(bits,B_ROWS[dest])
            bits[2097-dest] = row%2
            if source in F_PINS:
                i = F_PINS.index(source)
                term(bits,(row+1)%32,[COLUMNS[2]],[52-2*i])
                term(bits,(row+2)%32,[COLUMNS[2]+1],[53-2*i])
                steps = [{1: clk,2: data} for data in (0,1,0) for clk in (0,1)]
            else:
                steps = [{source: value} for value in (0,1,0)]
            simulate(bits,steps,negative=row==0 and column==0)
        # Every product reaches both shared A-bank controls and every J/K
        # OR column. Exercise
        # held, set, reset and toggle states rather than only one edge.
        for row, column in itertools.product(range(32), range(40,54)):
            bits = blank()
            term(bits,row,[COLUMNS[2]],[column])
            simulate(bits,[{1:clk,2:a} for a in (0,1,1,0,1) for clk in (0,1)])
        # All literal coordinates of direction, load and fold-back products.
        for first, column in itertools.product(range(1728,2091,33), range(32)):
            source = INPUTS[column//2]
            bits = blank()
            changing_direction=None
            if first in B_ROWS:
                dest = B_ROWS.index(first)
                term(bits,0,[],[39-dest])
                if B_PINS[dest] == source:
                    # Match the driven level to the self-enable literal.
                    # Both externally driven states then settle, and a
                    # second output observes the resolved physical pad.
                    changing_direction=source
                    observer=(dest+1)%B_COUNT
                    bits[2097-dest]=1-column%2
                    term(bits,1,[COLUMNS[source]],[39-observer])
                    control(bits,B_ROWS[observer])
                    bits[2097-observer]=1
            elif first in LOAD_ROWS:
                bank = LOAD_ROWS.index(first)
                bits[BANK_FUSES[bank]:BANK_FUSES[bank]+2] = [1,1]
            else:
                bits[2098:2104] = [0]*F_COUNT
            control(bits,first,[column])
            if source in F_PINS:
                q=F_PINS.index(source)
                term(bits,30,[COLUMNS[2]],[52-2*q])
                term(bits,31,[COLUMNS[2]+1],[53-2*q])
            steps = []
            for a,clk in itertools.product((0,1,0),(0,1)):
                values={1:clk}
                if source not in F_PINS:values[source]=a
                else:values[2]=a
                if first in LOAD_ROWS:
                    for p in BANK_PINS[bank]: values[p]=a^(p%2)
                steps.append(values)
            try:
                simulate(bits,steps,changing_direction=changing_direction)
            except AssertionError as error:
                raise AssertionError((first,column)) from error
        # Complement generation/propagation through every main row and the
        # independent fold-back generator, including all control consumers.
        for generating in range(33):
            bits = blank()
            if generating < 32: term(bits,generating,[COLUMNS[2]],generate=True)
            else:
                control(bits,2058,[COLUMNS[2]])
                bits[2091]=0
            consumer = (generating+1)%32
            term(bits,consumer,[],[39],complement=True)
            control(bits,B_ROWS[0])
            simulate(bits,[{2:a} for a in (0,1,0)])
        for first in range(1728,2091,33):
            bits=blank();term(bits,0,[COLUMNS[2]],generate=True)
            control(bits,first,complement=True)
            if first in B_ROWS:term(bits,1,[],[39-B_ROWS.index(first)])
            elif first in LOAD_ROWS:
                bank=LOAD_ROWS.index(first);bits[BANK_FUSES[bank]:BANK_FUSES[bank]+2]=[1,1]
            else:bits[2098:2104]=[0]*F_COUNT
            steps=[]
            for a,clk in itertools.product((0,1,0),(0,1)):
                values={1:clk,2:a}
                if first in LOAD_ROWS:values.update({p:p%2 for p in BANK_PINS[bank]})
                steps.append(values)
            simulate(bits,steps)
        # Fill every J/K sum, then add all pad-load and fold-back inputs.
        # This reaches the 34-row K-frame bound on all six registers.
        for mode,enabled in itertools.product((0,1),(0,1)):
            dense=blank();dense[2098:2104]=[mode]*F_COUNT
            dense[2104:2108]=[1,0 if enabled else 1,1,0 if enabled else 1]
            for row in range(32):term(dense,row,[0],range(42,54))
            control(dense,LOAD_ROWS[0],[2]);control(dense,LOAD_ROWS[1],[2])
            steps=[]
            for data,load,clock in itertools.product((0,1),repeat=3):
                values={1:clock,2:data,3:load}
                if not enabled:values.update({p:data^(p%2)for p in F_PINS})
                steps.append(values)
            simulate(dense,steps)
        for mc, mode, enable in itertools.product(range(F_COUNT),(0,1),range(4)):
            bits=blank();bits[2103-mc]=mode
            bits[BANK_FUSES[int(mc>=4)]:BANK_FUSES[int(mc>=4)]+2]=[enable&1,enable>>1]
            term(bits,0,[COLUMNS[2]],[52-2*mc])
            term(bits,1,[COLUMNS[3]],[53-2*mc])
            control(bits,2058,[COLUMNS[4]])
            simulate(bits,[{1:clk,2:j,3:k,4:fc,11:oe}
                           for j,k,fc,oe in itertools.product((0,1),repeat=4) for clk in (0,1)])
        # Asynchronous preset dominates simultaneous reset in each bank.
        for bank in range(2):
            bits=blank();async_controls(bits,bank,[0],[2])
            simulate(bits,[{2:p,3:r,1:c} for p,r,c in itertools.product((0,1),repeat=3)])
        # With no clock edge, X controls represent either binary level.
        # Check the complete asynchronous truth table on every register in
        # both modes without requiring precision for ambiguous clock edges.
        for pin,mode in itertools.product(F_PINS,(0,1)):
            i=F_PINS.index(pin);bank=int(i>=4)
            unknown=blank();unknown[2103-i]=mode
            async_controls(unknown,bank,[0],[2])
            (work/'test.jed').write_text(jed(unknown))
            vectors=[];wanted=[]
            for initial,preset,reset in itertools.product((0,1),'01X','01X'):
                vectors.extend([f'{initial}{1-initial}*','00*',f'{preset}{reset}*'])
                values=lambda c:(0,1) if c=='X' else (int(c),)
                outcomes={1 if p else 0 if r else initial
                          for p,r in itertools.product(values(preset),values(reset))}
                expected='HL'[outcomes.pop()] if len(outcomes)==1 else 'X'
                wanted.extend(['HL'[initial],'HL'[initial],expected])
            (work/'test.si').write_text(f'ORDER:P2,P3,P{pin};\nVECTORS:\n'+'\n'.join(vectors)+'\n')
            trace=run('csim',['-fl','-u',library,'test'])
            actual=re.findall(r'^\d+: ([01XLHZ]+)$',trace,re.M)
            assert [v[-1]for v in actual]==wanted,(pin,mode,actual,wanted)
            maps+=1;vector_count+=len(vectors)
        # A driven B pad feeds its selected physical polarity back; an
        # externally driven disabled pad remains a logic input.
        for source,dest,low in itertools.product(range(B_COUNT),range(B_COUNT),(0,1)):
            if source==dest:continue
            bits=blank();term(bits,0,[0],[39-source]);term(bits,1,[COLUMNS[B_PINS[source]]],[39-dest])
            control(bits,B_ROWS[source],[2]);control(bits,B_ROWS[dest])
            bits[2097-source]=low;bits[2097-dest]=1
            simulate(bits,[{2:a,3:1} for a in (0,1,0)]+[{2:a,3:0,B_PINS[source]:1-a} for a in (0,1)])
        # Every initial register bit is independent and shared between maps.
        # All six registers capture one input, so this proof exercises all
        # 64 preload assignments without carrying unrelated held-state
        # histories through an unnecessarily large graph.
        bits=blank()
        for i in range(F_COUNT):
            term(bits,2*i,[0],[52-2*i]);term(bits,2*i+1,[1],[53-2*i])
        (work/'left.jed').write_text(jed(bits))
        alternate=bits.copy()
        for i in range(F_COUNT):
            term(alternate,16+2*i,[0],[52-2*i]);term(alternate,17+2*i,[1],[53-2*i])
            alternate[108*i:108*(i+1)]=[0]*108
        (work/'right.jed').write_text(jed(alternate))
        states=run('jedcompare',['-u',library,'--list-state','left.jed'])
        assert all(f'R{p}=0' in states for p in F_PINS)
        seeds=','.join(f'R{p}=initial{p}' for p in F_PINS)
        args=['-u',library,'--sequential','--preload-left',seeds,'--preload-right',seeds]
        proof=run('jedcompare',[*args,'left.jed','right.jed'],timeout=400)
        assert 'Equivalent:' in proof and '64 initial assignments' in proof,proof
        print(next(line for line in proof.splitlines() if 'Equivalent:' in line))
        for pin in F_PINS:
            assert 'Step 0:' in run('jedcompare',['-u',library,'--sequential','--preload-left',f'R{pin}=0',
                                                '--preload-right',f'R{pin}=1','left.jed','left.jed'],1)
        changed=bits.copy();changed[52]=1
        (work/'right.jed').write_text(jed(changed))
        assert 'Not equivalent:' in run('jedcompare',[*args,'left.jed','right.jed'],1)
        # Floating disabled pads cannot establish a load state without an
        # external driver. Oscillating complement feedback is also a real
        # indeterminate circuit, not evidence that two designs differ.
        loading=blank();term(loading,0,[COLUMNS[13]],[39]);control(loading,B_ROWS[0])
        control(loading,LOAD_ROWS[0],[0]);loading[2106:2108]=[1,1]
        (work/'loading.jed').write_text(jed(loading))
        text=run('jedcompare',[*args,'loading.jed','loading.jed'],2)
        assert 'indeterminate in a reachable state'in text and 'Not equivalent:'not in text,text
        oscillating=blank();term(oscillating,0,[],[39],complement=True,generate=True)
        control(oscillating,B_ROWS[0])
        (work/'loop.jed').write_text(jed(oscillating))
        text=run('jedcompare',['-u',library,'--sequential','loop.jed','loop.jed'],2)
        assert 'unstable output'in text and 'Not equivalent:'not in text,text
        # Addressed stuck-product faults apply to hardware products, never
        # to the internal graph nodes used to represent sums or JK logic.
        for row in range(32):
            faultmap=blank();term(faultmap,row,[0],[39]);control(faultmap,B_ROWS[0])
            faultmap[2097]=1
            (work/'test.jed').write_text(jed(faultmap))
            for level in (0,1):
                (work/'test.si').write_text(f'STUCK{"H"if level else"L"} {54*row};\nORDER:P2,P6;\nVECTORS:0'+
                                           'LH'[level]+'\n1'+'LH'[level]+'\n')
                run('csim',['-fl','-u',library,'test'])
        # Every independently addressed control product accepts stuck faults.
        # Build expected behavior from a constant product in a separate map.
        for first,level in itertools.product(range(1728,2091,33),(0,1)):
            faultmap=blank();control(faultmap,first,[0]);driven=[]
            if first in B_ROWS:
                dest=B_ROWS.index(first);term(faultmap,0,[],[39-dest]);faultmap[2097-dest]=1
            elif first in LOAD_ROWS:
                bank=LOAD_ROWS.index(first);driven=BANK_PINS[bank]
                faultmap[BANK_FUSES[bank]:BANK_FUSES[bank]+2]=[1,1]
                term(faultmap,0,[COLUMNS[driven[0]]],[39]);control(faultmap,B_ROWS[0])
            else:
                for i in range(F_COUNT):
                    term(faultmap,2*i,[2],[52-2*i]);term(faultmap,2*i+1,[3],[53-2*i])
                if first==2058:
                    faultmap[2098:2104]=[0]*F_COUNT
                    for i in range(F_COUNT):faultmap[54*(2*i+1):54*(2*i+2)]=[0]*54
            expected=faultmap.copy();expected[first:first+33]=[level]*33
            steps=[{1:clk,2:a,3:b} for a,b,clk in itertools.product((0,1),(0,1),(0,1))]
            for values in steps:values.update({p:values[3]^(p%2) for p in driven})
            simulate(faultmap,steps,directive=f'STUCK{"H"if level else"L"} {first};\n',reference=expected)
        # A real decoded complement gate has no hardware fuse address.
        # Its internal sentinel must never become a legal STUCK target;
        # decimal wraparound must not redirect a fault to physical row zero.
        faultmap=blank()
        term(faultmap,0,[0],generate=True)
        term(faultmap,1,[],[39],complement=True)
        control(faultmap,B_ROWS[0])
        faultmap[2097]=1
        (work/'test.jed').write_text(jed(faultmap))
        normal='ORDER:P2,P6;\nVECTORS:0H\n1L\n'
        (work/'test.si').write_text(normal)
        run('csim',['-fl','-u',library,'test'])
        for address in (1,54+1,1729,2091,2092,2104,2108,
                        2147483648,4294967295,4294967296,4294967350):
            for level in ('H','L'):
                (work/'test.si').write_text(f'STUCK{level} {address};\n'+normal)
                text=run('csim',['-fl','-u',library,'test'],1)
                assert 'bad fault id' in text and 'user expected' not in text,(address,text)
        # The guard still accepts a real control-array product address.
        faultmap=blank();term(faultmap,0,[0],[39]);control(faultmap,B_ROWS[0],[2])
        faultmap[2097]=1
        (work/'test.jed').write_text(jed(faultmap))
        for level,vectors in [('H','00L\n10H\n01L\n11H\n'),
                              ('L','00Z\n10Z\n01Z\n11Z\n')]:
            (work/'test.si').write_text(f'STUCK{level} {B_ROWS[0]};\nORDER:P2,P3,P6;\nVECTORS:\n'+vectors)
            run('csim',['-fl','-u',library,'test'])
        # Admit exactly this interface. Byte9 is independent PROM metadata,
        # while the package occupies byte8 of the library header.
        simulate(bits,[{1:0,2:0,3:1},{1:1,2:1,3:0}])
        original=next(e['image']for e in catalog.entries(library.read_bytes())if e['name']=='f157')
        for offset,value in [(8,24),(9,1),(17,2)]:
            records=catalog.records(original);records[3][0][offset]=value
            mutant=work/'mutant.dl';mutant.write_bytes(catalog.pack_library([dict(name='f157',image=binary.image(records))]))
            text=run('csim',['-fl','-u',mutant,'f157','test'],0 if offset==9 else 1)
            if offset!=9:assert 'cannot be simulated from a JEDEC file'in text,text
        (work/'test.jed').write_text(jed(bits,pins=24))
        run('csim',['-fl','-u',library,'f157','test'])
        assert 'has QP'in run('jedcompare',['-u',library,'test.jed','test.jed'],2)
        for name,pins,value in [('f157',24,bits),('f157',20,bits[:-1]),('f157',20,bits+[0]),
                                ('f157lcc',20,bits),('',20,bits)]:
            (work/'wrong.jed').write_text(jed(value,name,pins))
            run('jedcompare',['-u',library,'wrong.jed','wrong.jed'],2)
    print(f'PASS: {maps} independent PLS157 maps, {vector_count} vectors, {checks} checks')


if __name__=='__main__':main()
