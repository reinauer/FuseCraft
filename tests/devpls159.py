#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PLS159 raw record audit, native compiler maps and both plotting formats."""
import hashlib
import itertools
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT/'tools'))
import devcompile
from devlang import binary, catalog, model, syntax
from devlang.compare import images, u16
from devlang.pls155 import Logic, RoutedSum
from devlang.hardware import Mux
from csim_pls159 import B_PINS, F_PINS, COLUMNS, control, term
from defects import fuses


def blank():
    bits = [0]*2108
    for fuse in (2091, 2105, 2107):
        bits[fuse] = 1
    return bits


def hl(bits, archive=False):
    def group(first, positions, glyph):
        return ''.join(glyph[2*bits[first+p]+bits[first+p+1]] for p in positions)

    def inputs(first):
        return ('*I'+group(first, [6,4,2,0], '0HL-')+
                '*BI'+group(first, range(30,23,-2), '0HL-')+
                '*QP'+group(first, range(22,7,-2), '0HL-'))

    text = '*E'+group(0, [2106,2104], '0A-.' if archive else '0A.-')
    text += '*F/F'+''.join('A.'[v] for v in bits[2092:2100])
    text += '*POL'+''.join('LH'[v] for v in bits[2100:2104])
    for row in range(32):
        first = 54*row
        text += f'*T{row:02d}*C'+group(first, [32], '0.A-')+inputs(first)
        text += '*QN'+group(first, range(38,54,2), '0HL-')
        for label, start, count in [('*BO',34,4)]:
            text += label+''.join('A.'[v] for v in bits[first+start:first+start+count])
    for row in [10,9,8,5,7,6,4,3,2,1,0]:
        first = 1728+33*row
        name = ['D0','D1','D2','D3','LA','LB','RA','PA','RB','PB','FC'][row]
        text += f'*T{name}*C'
        text += group(first,[32],'0.A-') if row == 10 and not archive else '.-'[bits[first+32]]
        text += inputs(first)
    return text


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent/'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    source = (ROOT/'devices/families/pls159.dev').read_text()
    h, = model.models(syntax.parse(source))
    data = devcompile.compile_text(source)
    archive = devcompile.compile_directory(ROOT/'devices', ['f159'], hardware=False)
    new, old, default = (images(v)['f159'] for v in (data, archive, library.read_bytes()))
    assert (h['array'].rows,h['array'].columns,h['array'].first_fuse)==(32,54,0)
    assert (h['control_array'].rows,h['control_array'].columns,h['control_array'].first_fuse)==(11,33,1728)
    assert set(h['fuse_owners'])==set(range(2108))
    assert h['columns']=={p:(c,c+1) for p,c in COLUMNS.items()}
    assert h['complement'].operation=='not'
    csum, cg = h['complement'].inputs[0].inputs
    assert csum == RoutedSum(h['array'],33)
    assert cg.selector.positions==(2091,) and cg.sources['connected']==h['control_array'].product(10)
    assert cg.sources['disconnected']==0
    for i, bank in enumerate(h['banks']):
        assert bank['preset']==h['control_array'].product(7+2*i) and bank['reset']==h['control_array'].product(6+2*i)
        assert bank['simultaneous']=='preset' and bank['load']==h['control_array'].product(4+i)
        assert bank['enable'].selector.positions==(2104+2*i,2105+2*i)
        assert bank['enable'].sources==dict(enabled_idle=1,enabled=1,pin_controlled=syntax.symbol('inverted(pin(11))'),disabled=0)
    for i,cell in enumerate(h['cells'][:4]):
        assert cell['pin']==B_PINS[i] and cell['sum']==RoutedSum(h['array'],37-i)
        assert cell['polarity'].positions==(2103-i,)
        assert cell['enable']==h['control_array'].product(i)
        assert cell['output'].sources==dict(active_low=Logic('not',(cell['sum'],)),active_high=cell['sum'])
        assert cell['feedback'].source==syntax.symbol(f'pin_level({B_PINS[i]})')
    for i,cell in enumerate(h['cells'][4:]):
        register = cell['register']; bank = h['banks'][i//4]
        assert cell['pin']==F_PINS[i] and cell['mode'].positions==(2099-i,)
        assert register.kind=='jk' and register.power_up=='unspecified'
        assert cell['simulation_startup']=='low'
        assert register.asynchronous_preset==bank['preset'] and register.asynchronous_reset==bank['reset']
        j,k=register.data['j'],register.data['k']
        pad=syntax.symbol(f'pin_level({F_PINS[i]})')
        assert j==Logic('or',(cell['j'],Logic('and',(bank['load'],Logic('not',(pad,))))))
        assert k.inputs[:2]==(cell['k'],Logic('and',(bank['load'],pad)))
        fold=k.inputs[2]
        assert isinstance(fold,Mux) and fold.selector==cell['mode'] and fold.sources['jk']==0
        assert fold.sources['controlled']==Logic('and',(Logic('not',(h['control_array'].product(10),)),Logic('not',(j,))))
        assert cell['output']==Logic('not',(register,)) and cell['feedback'].source==register
    assert default==catalog.preserve_compatibility(new,old,'f159')
    a,b=map(catalog.records,(default,old))
    for offset,was,now in [(0,19,1),(37,70,43)]:
        assert u16(b[3][0],offset)==was and u16(a[3][0],offset)==now
        struct.pack_into('<H',b[3][0],offset,now)
    assert b[3][0][9:11]==bytes((0,12)) and a[3][0][9:11]==bytes(2)
    b[3][0][10]=0
    assert b[11]==[bytes(24)] and not a[11]
    b[11]=[]
    assert hashlib.sha256(b''.join(b[8])).hexdigest()=='b16a3e07d7e57a21019746af0b5d05f5a333a84cfb385f8f00e273d2633a6ec9'
    a[8]=b[8]=[]  # Both native plot formats are checked fuse by fuse below.
    assert a==b,'unreviewed PLS159 archival byte difference'
    sentinel=catalog.records(old)
    for row in sentinel[7]:row[26]=(u16(row,0)*17+u16(row,2)+row[4])%256
    sentinel[7].reverse()
    attached=catalog.records(catalog.preserve_compatibility(new,binary.image(sentinel),'f159'))
    assert all(row[26]==(u16(row,0)*17+u16(row,2)+row[4])%256 for row in attached[7])
    invalid=[('pins = 20','pins = 24'),('fuses = 2108','fuses = 2107'),
             ('ground = 10','ground = 9'),('rows = 32','rows = 31'),
             ('columns = 54','columns = 52'),('literal_columns = 33','literal_columns = 32'),
             ('first_fuse = 1728','first_fuse = 1729'),('connected = 0','connected = 1'),
             ('generation_fuse = 2091','generation_fuse = 2090'),('input_column = 32','input_column = 31'),
             ('preset = product(controls, 7)','preset = product(controls, 6)'),
             ('simultaneous = preset','simultaneous = reset'),('load = product(controls, 4)','load = product(controls, 5)'),
             ('enable_fuses = [2104, 2105]','enable_fuses = [2105, 2104]'),
             ('pin_controlled = 2','pin_controlled = 3'),('default_enable = pin_controlled','default_enable = enabled'),
             ('high = 0 low = 1','high = 2 low = 3'),('2103 - index','2102 - index'),
             ('37 - index','36 - index'),('2099 - index','2098 - index'),
             ('52 - 2 * index','53 - 2 * index'),('edge = rising','edge = falling'),
             ('power_up = unspecified','power_up = low'),('simulation_startup = low','simulation_startup = high'),
             ('source = inverted(q)','source = q'),('source = pin_level(pin)','source = sum'),
             ('pin = 12 index = 0 bank = 0','pin = 12 index = 0 bank = 1'),
             ('foldback(inverted(j))','foldback(j)'),
             ('setting mode { fuses = [2099 - index] controlled = 0 jk = 1 }',
              'setting mode { fuses = [2099 - index] controlled = 0 jk = 1 } '
              'setting extra { fuses = [2099 - index] controlled = 0 jk = 1 }')]
    for before,after in invalid:
        assert before in source
        try:devcompile.compile_text(source.replace(before,after,1))
        except syntax.Error:pass
        else:raise AssertionError(('accepted malformed PLS159',after))
    maps=checks=0
    with tempfile.TemporaryDirectory(prefix='devpls159-') as temp:
        root=Path(temp)
        explicit,archived=root/'model.dl',root/'archive.dl'
        explicit.write_bytes(data);archived.write_bytes(archive)
        libraries=[('default',library),('model',explicit),('archive',archived)]

        def run(tool,args,work=root,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe'if os.name=='nt'else''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=30)
            checks+=1
            assert p.returncode==expected,(work.name,tool,args,p.returncode,p.stdout,p.stderr)
            return p.stdout+p.stderr

        def design(body,expected,order,vectors,plots=False):
            nonlocal maps
            for label,library in libraries:
                work=root/label;work.mkdir(exist_ok=True)
                (work/'test.pld').write_text(body.replace(';',';\n'))
                run('cupl',['-jiaxfm0','-u',library,'test.pld'],work)
                actual=fuses(work/'test.jed')
                assert actual==expected,(label,body,[(i,x,y)for i,(x,y)in enumerate(zip(actual,expected))if x!=y])
                text=re.sub(r'\s+','',(work/'test.hl').read_text()).strip('\x02\x03')
                assert text==hl(expected,label=='archive'),(label,text,hl(expected,label=='archive'))
                if plots and label!='archive':
                    text=(work/'test.doc').read_text().split('Fuse Plot',1)[1].split('LEGEND',1)[0]
                    addresses=[]
                    for address,chars in re.findall(r'(\d{5})\s+([x-]+)',text):
                        first=int(address);addresses+=list(range(first,first+len(chars)))
                        assert [int(c=='-')for c in chars]==expected[first:first+len(chars)]
                    assert addresses==list(range(2108))
                (work/'test.si').write_text('ORDER:'+order+';\nVECTORS:\n'+'\n'.join(vectors)+'\n')
                for flag in ('-l','-fl'):run('csim',[flag,'-u',library,'test'],work)
                maps+=1

        for label,library in libraries:
            run('devlib_read_test',[library,'f159',root/'read.image'])
            assert (root/'read.image').read_bytes()==dict(default=default,model=new,archive=old)[label]
        for p,inverse,low,dest in itertools.product([2,3,4,5],(0,1),(0,1),range(4)):
            expected=blank();term(expected,0,[COLUMNS[p]+inverse],[37-dest]);control(expected,1728+33*dest)
            expected[2103-dest]=1-low
            body=f'Name test;Device f159;pin {p}=a;pin {B_PINS[dest]}={"!"if low else""}q;q={"!"if inverse else""}a;'
            design(body,expected,'a,q',[str(a)+'LH'[a^inverse]for a in (0,1,0)],p==2 and not inverse)
        for p,inverse,mc,kind in itertools.product([2,3,4,5],(0,1),range(8),('d','jk')):
            other=next(i for i in [2,3,4,5]if i!=p)
            expected=blank();term(expected,0,[COLUMNS[p]+1-inverse],[52-2*mc])
            body=f'Name test;Device f159;pin 1=clk;pin {p}=a;pin {other}=b;pin 11=oe;pin {F_PINS[mc]}=q;'
            if kind=='d':body+=f'q.d={"!"if inverse else""}a;'
            else:
                body+=f'q.j={"!"if inverse else""}a;q.k=b;'
                term(expected,1,[COLUMNS[other]+1],[53-2*mc]);expected[2099-mc]=1
            q=0;vectors=[]
            for a,b,oe in itertools.product((0,1),repeat=3):
                for clk in (0,1):
                    if clk:
                        j=1-(a^inverse);k=1-b
                        q=j if kind=='d'else int((j and not q)or(not k and q))
                    vectors.append(f'{clk}{a}{b}{oe}'+('Z'if oe else'HL'[q]))
            design(body,expected,'clk,a,b,oe,q',vectors,True)
        # Preset/reset use their own single-product bank arrays. Check the
        # entire emitted map and both simulation paths for every register,
        # including simultaneous assertion and either release order.
        for mc,pinv,rinv in itertools.product(range(8),(0,1),(0,1)):
            bank=mc//4;expected=blank();term(expected,0,[1],[52-2*mc])
            control(expected,1959+66*bank,[2+pinv]);control(expected,1926+66*bank,[4+rinv])
            body=(f'Name test;Device f159;pin 1=clk;pin 2=a;pin 3=p;pin 4=r;pin 11=oe;'
                  f'pin {F_PINS[mc]}=q;q.d=a;q.ap={"!"if pinv else""}p;q.ar={"!"if rinv else""}r;')
            q=0;vectors=[]
            for p,r,a in itertools.product((0,1),repeat=3):
                for clk in (0,1):
                    if p^pinv:q=1
                    elif r^rinv:q=0
                    elif clk:q=1-a
                    vectors.append(f'{clk}{a}{p}{r}0'+'HL'[q])
            design(body,expected,'clk,a,p,r,oe,q',vectors,True)
        for label,library in libraries:
            for bank in range(2):
                (root/'test.pld').write_text((f'Name test;Device f159;pin 1=clk;pin 2=a;pin 3=b;'
                    f'pin {12+4*bank}=q;q.d=a;q.ap=a#b;').replace(';',';\n'))
                text=run('cupl',['-jm0','-u',library,'test.pld'],expected=1)
                assert '[0006cc] excessive number of product terms' in text,text
        # Exercise every enable encoding and both FC generation states
        # in native H/L output. Explicit initialization fixtures avoid
        # relying on source expressions to select inactive bank resources.
        for ea,eb,fc in itertools.product(range(4),range(4),(0,1)):
            expected=blank();term(expected,0,[1],[52])
            expected[2091]=fc
            expected[2104:2108]=[ea&1,ea>>1,eb&1,eb>>1]
            for label,image in [('model',new),('archive',old)]:
                records=catalog.records(image)
                records[9]=[struct.pack('<IIB',f,f,expected[f])for f in (2091,2104,2105,2106,2107)]
                fixture=root/'initial.dl'
                fixture.write_bytes(catalog.pack_library([dict(name='f159',image=binary.image(records))]))
                (root/'test.pld').write_text('Name test;Device f159;pin 1=clk;pin 2=a;pin 12=q;q.d=a;')
                run('cupl',['-jim0','-u',fixture,'test.pld'])
                assert fuses(root/'test.jed')==expected,(label,ea,eb,fc)
                text=re.sub(r'\s+','',(root/'test.hl').read_text()).strip('\x02\x03')
                assert text==hl(expected,label=='archive'),(label,ea,eb,fc,text)
        # Thirty-two distinct shared terms fit; a thirty-third does not.
        inputs=[2,3,4,5,6,7,8]
        terms=[' & '.join(('!'if not n>>i&1 else'')+f'a{i}'for i in range(7))
               for n in range(128)if n.bit_count()%2]
        prefix='Name test;Device f159;'+''.join(f'pin {p}=a{i};'for i,p in enumerate(inputs))+'pin 9=q;q='
        for label,library in libraries:
            for count,status in [(32,0),(33,1)]:
                (root/'test.pld').write_text(prefix.replace(';',';\n')+' #\n'.join(terms[:count])+';\n')
                run('cupl',['-jm0','-u',library,'test.pld'],expected=status)
                if not status:
                    bits=fuses(root/'test.jed')
                    assert sum(any(bits[54*r:54*r+54])for r in range(32))==32
    print(f'PASS: {maps} complete PLS159 compiler maps, {checks} native checks, {len(invalid)} invalid models')


if __name__=='__main__':main()
