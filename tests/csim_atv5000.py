#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""ATV5000 regional/universal arrays and storage from raw and compiled maps."""
import itertools
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

PINS = [*range(4,16),17,18,19,*range(21,32),*range(38,50),51,52,53,*range(55,66)]
CLOCKS = [2,32,36,66]
LCLOCKS = [1,34,35,68]
INPUTS = {1:66,2:64,32:72,34:74,35:76,36:78,66:70,68:68}


def pad_column(mc):
    q,j = divmod(mc,13)
    return [128-4*j,82+4*j,132+4*j,182-4*j][q]


def reg_column(mc):
    q,j = divmod(mc,13)
    return 12+4*j if q%2 else 60-4*j


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL',None)
    count = 0
    with tempfile.TemporaryDirectory(prefix='atv5000-jed-') as tmp:
        root = Path(tmp)
        def run(tool,args,work,expected=0):
            nonlocal count
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,
                               capture_output=True,text=True,timeout=45)
            assert p.returncode == expected, (work.name,tool,args,p.stdout,p.stderr)
            count += 1
            if count%500==0:print(f'{count} checks: {work.name}',flush=True)
            return p.stdout+p.stderr
        def blank():
            bits = [0]*163164
            for mc in range(52):
                base = 162624+9*mc
                for k in (1,4,6,7,8): bits[base+k]=1
            return bits
        def row(bits,first,width=184,*cols):
            bits[first:first+width]=[1]*width
            for col in cols: bits[first+col]=0
        def write(work,bits,name='test'):
            (work/(name+'.jed')).write_text('\x02raw*QF163164*QP68*L0 '+''.join(map(str,bits))+'*\x030000\n')
        def simulate(work,order,vectors,negative=True):
            si=work/'test.si'
            si.write_text('ORDER:'+order+';\nVECTORS:\n'+'\n'.join(vectors)+'\n')
            output=run('csim',['-fl','-u',library,'test'],work)
            assert len(re.findall(r'^\d{4}:',output,re.M)) == len(vectors)
            if negative:
                wrong=vectors.copy();wrong[-1]=wrong[-1][:-1]+('H' if wrong[-1][-1]=='L' else 'L')
                si.write_text('ORDER:'+order+';\nVECTORS:\n'+'\n'.join(wrong)+'\n')
                assert 'user expected' in run('csim',['-fl','-u',library,'test'],work,1)
        # Keep all 128 flip-flops live at once to exercise the complete
        # cell view and simultaneous updates across the four quadrants.
        work=root/'dense';work.mkdir();bits=blank()
        for mc in range(52):
            cfg=162624+mc*9;glob=mc*1840;local=95680+mc*800
            bits[cfg]=bits[cfg+3]=bits[cfg+6]=0
            bits[cfg+2]=bits[cfg+5]=1
            row(bits,glob+1288);row(bits,glob);row(bits,glob+1656)
            row(bits,local,80,INPUTS[1])
            row(bits,local+240,80,reg_column(mc)+2)
            row(bits,local+320,80,(mc%13%6)*2)
            row(bits,local+480,80,INPUTS[1])
        for cell in range(24):
            bits[163092+cell*3:163092+cell*3+3]=[1,1,0]
            row(bits,137280+cell*736)
            row(bits,154944+cell*320,80,INPUTS[1])
        write(work,bits)
        simulate(work,','.join('P'+str(p) for p in [*CLOCKS,1,*PINS]),
            ['00000'+'L'*52,'CCCC1'+'H'*52,'CCCC0'+'H'*52,'CCCC0'+'L'*52])
        if '--dense-only' in sys.argv:
            print(f'PASS: {count} dense ATV5000 decoder checks')
            return
        # Existing feedback fixtures also apply to the emitted map. This
        # checks declaration polarity separately from physical fuse inputs.
        variants=json.loads((Path(__file__).parent/'defects/b040.json').read_text())['variants']
        for index,case in enumerate(variants):
            work=root/f'feedback-{index}';work.mkdir()
            (work/'test.pld').write_text('Name test;Device v5000;'+case['source'])
            run('cupl',['-jaxm1','-u',library,'test.pld'],work)
            text=case['vectors'];order=text.split('ORDER:')[1].split(';')[0]
            vectors=text.split('VECTORS:')[1].strip().splitlines()
            simulate(work,order,vectors)
        if '--feedback-only' in sys.argv:
            print(f'PASS: {count} ATV5000 feedback decoder checks')
            return
        events=[(0,0,0,0,1),(0,1,0,0,1),(1,1,0,0,1),(0,0,0,0,1),
                (1,1,0,0,1),(0,0,1,0,1),(0,0,0,1,1),(0,0,0,0,0),
                (1,0,0,0,1),(0,1,0,0,1)]
        # Physical cells: all product-sharing choices, both polarities,
        # regional and product clocks, AR/AP, and pre-enable feedback.
        for mc,kind,positive in itertools.product(range(52),('comb','d','t'),(0,1)):
            quadrant=mc//13;pin=PINS[mc];other=mc//13*13+(mc+1)%13
            cfg=162624+9*mc;glob=1840*mc;local=95680+800*mc
            work=root/f'raw-{mc}-{kind}-{positive}';work.mkdir()
            bits=blank();bits[cfg]=0;bits[cfg+3]=1
            bits[cfg+1]=int(kind!='t');bits[cfg+6]=int(kind=='comb');bits[cfg+7]=positive
            clock=CLOCKS[quadrant]
            inputs=[p for p in INPUTS if p!=clock][:4]
            data,reset,preset,enable=inputs
            # Exercise the last regional data row; another output observes Q1.
            row(bits,local+(8 if kind!='comb' else 5)*80,80,INPUTS[data])
            row(bits,glob+1288,184,INPUTS[enable])
            row(bits,glob+184,184,INPUTS[reset]);row(bits,glob+368,184,INPUTS[preset])
            row(bits,glob,184,INPUTS[clock])
            row(bits,other*1840+1288)
            row(bits,95680+other*800+240,80,reg_column(mc))
            state=0;previous=0;vectors=[]
            for ck,a,ar,ap,en in events:
                if ar: state=0
                elif ap: state=1
                elif ck and not previous: state=state^a if kind=='t' else 0 if kind=='comb' else a
                previous=ck
                # A combinational output uses B; its independent Q1 uses A=0.
                raw=state
                level=(a if kind=='comb' else state)^(1-positive)
                vectors.append(''.join(map(str,(ck,a,ar,ap,en)))+('LH'[level] if en else 'Z')+'LH'[raw])
            order=','.join('P'+str(p) for p in [clock,*inputs,pin,PINS[other]])
            write(work,bits);simulate(work,order,vectors)
            if mc in (0,13,26,39) and positive:
                row(bits,glob+1288);write(work,bits)
                output=run('jedcompare',['--sequential','test.jed','test.jed'],work)
                assert 'EQUIVALENT' in output.upper(),output
        # All four sum-sharing configurations and the independent universal
        # bus tap when Q1 drives the output.
        for mc,mode,registered in itertools.product(range(52),range(4),(0,1)):
            work=root/f'sharing-{mc}-{mode}-{registered}';work.mkdir()
            bits=blank();cfg=162624+9*mc;glob=1840*mc;local=95680+800*mc
            bits[cfg]=mode&1;bits[cfg+3]=mode>>1;bits[cfg+6]=1-registered
            bits[cfg+7]=mc%2
            clock=CLOCKS[mc//13];inputs=[p for p in INPUTS if p!=clock][:3]
            for index,p in enumerate(inputs): row(bits,local+index*240,80,INPUTS[p])
            row(bits,glob,184,INPUTS[clock]);row(bits,glob+1288)
            other=(mc+13)%52
            row(bits,1840*other+1288)
            row(bits,1840*other+736,184,pad_column(mc))
            vectors=[]
            for a,b,c in itertools.product((0,1),repeat=3):
                inputs_q=a if mode&1 else a|b|(c if mode&2 else 0)
                comb=b|(a if not mode&1 else 0)|(c if mode&2 else 0)
                for ck in (0,1,0):
                    if ck: state=inputs_q
                    elif not vectors: state=0
                    out=(state if registered else comb)^(1-mc%2)
                    bus=(b|(c if mode&2 else 0)) if registered and mode&1 else out
                    vectors.append(f'{ck}{a}{b}{c}'+'LH'[out]+'LH'[bus])
            write(work,bits)
            simulate(work,','.join('P'+str(p) for p in [clock,*inputs,PINS[mc],PINS[other]]),vectors)
        # Every buried cell and every Q2, including the reversed numbering
        # in alternate quadrants. Both local and universal data terms enter.
        for secondary, index, kind in itertools.chain(
                itertools.product((False,),range(24),('comb','d','t')),
                itertools.product((True,),range(52),('d','t'))):
            q,j=divmod(index,13 if secondary else 6)
            work=root/f'internal-{secondary}-{index}-{kind}';work.mkdir()
            bits=blank();other=q*13
            data,reset,preset=[p for p in INPUTS if p!=CLOCKS[q]][:3]
            if secondary:
                glob=index*1840;local=95680+800*index;cfg=162624+9*index
                node=93+q*13+(j if q%2 else 12-j)
                bits[cfg+4]=int(kind=='d');bits[cfg+5]=1
                first=glob+1104;regional=local+480;ck=glob+1656;ar=glob+1472;ap=local+720
                column=reg_column(index)+2;ap_width=80
            else:
                cell=q*6+(j if q%2 else 5-j)
                glob=137280+cell*736;local=154944+cell*320;cfg=163092+cell*3
                node=69+index
                bits[cfg]=int(kind!='t');bits[cfg+1]=1;bits[cfg+2]=int(kind=='comb')
                first=glob+552;regional=local+240;ck=glob;ar=glob+184;ap=glob+368
                column=j*2;ap_width=184
            row(bits,regional,80,INPUTS[data]);row(bits,first,184,INPUTS[data])
            row(bits,ck);row(bits,ar,184,INPUTS[reset]);row(bits,ap,ap_width,INPUTS[preset])
            row(bits,1840*other+1288);row(bits,95680+other*800+240,80,column)
            state=0;previous=0;vectors=[]
            for clk,a,rst,pre in [(0,0,0,0),(1,1,0,0),(0,0,0,0),(1,1,0,0),(0,0,1,0),(0,0,0,1),(1,0,0,0)]:
                if rst:state=0
                elif pre:state=1
                elif clk and not previous:state=state^a if kind=='t' else a
                previous=clk
                vectors.append(f'{clk}{a}{rst}{pre}'+'LH'[a if kind=='comb' else state])
            write(work,bits)
            simulate(work,','.join('P'+str(p) for p in [CLOCKS[q],data,reset,preset,PINS[other]]),vectors)
            if kind=='d' and j==0:
                # A seed mismatch must be visible before any clock edge.
                out=run('jedcompare',['--sequential','--preload-left',f'R{node}=0',
                    '--preload-right',f'R{node}=1','test.jed','test.jed'],work,1)
                assert 'Not equivalent' in out and 'Step 0:' in out,out
        # Each input latch is transparent while its regional latch clock is
        # low, then holds the sampled pad while high.
        for mc in range(52):
            work=root/f'latch-{mc}';work.mkdir();bits=blank()
            cfg=162624+9*mc;bits[cfg+8]=0
            other=(mc+13)%52
            row(bits,other*1840+1288);row(bits,other*1840+736,184,pad_column(mc))
            write(work,bits)
            simulate(work,f'P{LCLOCKS[mc//13]},P{PINS[mc]},P{PINS[other]}',
                ['00L','01H','11H','10H','00L','10L','11L','01H'])
            if mc%13==0:
                out=run('jedcompare',['--sequential','test.jed','test.jed'],work,2)
                assert 'indeterminate' in out,out
            data=2 if LCLOCKS[mc//13]!=2 else 32
            row(bits,mc*1840+1288)
            row(bits,95680+mc*800+240,80,INPUTS[data]);write(work,bits)
            simulate(work,f'P{LCLOCKS[mc//13]},P{data},P{PINS[other]}',
                ['00L','01H','11H','10H','00L','10L','11L','01H'])

        # The pad keeps following Q1 while its feedback latch holds an
        # earlier value. Check D/T, output polarity and all quadrants.
        for mc,kind,positive in itertools.product(range(52),('d','t'),(0,1)):
            work=root/f'registered-latch-{mc}-{kind}-{positive}';work.mkdir()
            bits=blank();cfg=162624+9*mc;glob=mc*1840
            bits[cfg]=bits[cfg+3]=bits[cfg+6]=bits[cfg+8]=0
            bits[cfg+1]=int(kind=='d');bits[cfg+7]=positive
            other=(mc+13)%52;clock=CLOCKS[mc//13];latch=LCLOCKS[mc//13]
            data=next(p for p in INPUTS if p not in (clock,latch))
            row(bits,glob,184,INPUTS[clock]);row(bits,glob+1288)
            row(bits,95680+mc*800,80,INPUTS[data])
            row(bits,other*1840+1288);row(bits,other*1840+736,184,pad_column(mc))
            state=hold=previous=0;vectors=[]
            for ck,le,a in [(0,0,0),(1,0,1),(0,1,0),(1,1,1),(0,0,0),(1,0,1)]:
                if ck and not previous:state=state^a if kind=='t' else a
                previous=ck;pad=state^(1-positive)
                if le==0:hold=pad
                vectors.append(f'{ck}{le}{a}'+'LH'[pad]+'LH'[hold])
            write(work,bits)
            simulate(work,','.join('P'+str(p) for p in [clock,latch,data,PINS[mc],PINS[other]]),vectors)
        # When OE disables the driver, the latch samples an external pad
        # level and holds it independently of subsequent external changes.
        for mc in (0,13,26,39):
            work=root/f'external-latch-{mc}';work.mkdir();bits=blank()
            latch=LCLOCKS[mc//13];data,enable=[p for p in INPUTS if p!=latch][:2]
            bits[162624+9*mc+8]=0;other=(mc+13)%52
            row(bits,95680+mc*800+240,80,INPUTS[data])
            row(bits,mc*1840+1288,184,INPUTS[enable])
            row(bits,other*1840+1288);row(bits,other*1840+736,184,pad_column(mc))
            write(work,bits)
            simulate(work,','.join('P'+str(p) for p in [latch,data,enable,PINS[mc],PINS[other]]),
                ['001LL','011HH','101LH','1000H','0000L','1001L','0001H','001LL'])

        work=root/'combinational-proof';work.mkdir();bits=blank()
        row(bits,1288);row(bits,95680+240,80,INPUTS[1]);write(work,bits)
        run('jedcompare',['test.jed','test.jed'],work)
        bits[162631]=0;write(work,bits,'other')
        output=run('jedcompare',['test.jed','other.jed'],work,1)
        assert 'P4 is' in output,output
        # Compiled maps independently exercise the fitter's term placement.
        for mc,kind,low in itertools.product(range(52),('comb','d','t'),(0,1)):
            work=root/f'compiled-{mc}-{kind}-{low}';work.mkdir()
            clk=CLOCKS[mc//13];data=1 if clk!=1 else 2
            eq='q=a;' if kind=='comb' else f'q.{kind}=a;'
            (work/'test.pld').write_text(f'Name test;Device v5000;pin {clk}=clk;pin {data}=a;'
                f'pin {PINS[mc]}={"!" if low else ""}q;'+eq)
            run('cupl',['-jaxm1','-u',library,'test.pld'],work)
            vectors=['00L','01H','00L'] if kind=='comb' else ['00L','C1H','00H','C1'+('L' if kind=='t' else 'H'),'C0'+('L' if kind=='t' else 'L')]
            simulate(work,'clk,a,q',vectors)
        # Compare compiler placement in every available buried/secondary
        # entry against the physical data path, without using its ABS file.
        for pin in [*range(69,81),*range(93,145)]:
            q=(pin-69)//6 if pin<93 else (pin-93)//13
            work=root/f'compiled-node-{pin}';work.mkdir()
            clock=CLOCKS[q];data=1
            (work/'test.pld').write_text(f'Name test;Device v5000;pin {clock}=clk;pin {data}=a;'
                f'pinnode {pin}=q;pin {PINS[q*13]}=y;q.d=a;y=q;')
            run('cupl',['-jaxm1','-u',library,'test.pld'],work)
            simulate(work,'clk,a,y',['00L','C1H','00H','C0L'])
        # Six and ten local terms select the larger sharing configurations;
        # four physical pad inputs force universal term allocation.
        for mc,terms in itertools.product(range(52),(6,10,4)):
            work=root/f'capacity-{mc}-{terms}';work.mkdir()
            inputs=list(INPUTS)[:4 if terms==6 else 5]
            if terms==4:
                inputs=[PINS[(mc+13+k)%52] for k in range(4)]
            declarations=''.join(f'pin {p}=a{i};' for i,p in enumerate(inputs))
            expr='#'.join(f'a{i}&a{j}' for i,j in itertools.combinations(range(len(inputs)),2))
            if terms==4:expr='#'.join(f'a{i}' for i in range(4))
            (work/'test.pld').write_text(f'Name test;Device v5000;{declarations}pin {PINS[mc]}=y;y={expr};')
            run('cupl',['-jaxm1','-u',library,'test.pld'],work)
            vectors=[''.join(map(str,values))+'LH'[sum(values)>=(1 if terms==4 else 2)]
                     for values in itertools.product((0,1),repeat=len(inputs))]
            simulate(work,','.join([*(f'a{i}' for i in range(len(inputs))),'y']),vectors)
        print(f'PASS: {count} ATV5000 decoder checks')


if __name__=='__main__': main()
