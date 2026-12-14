# SPDX-License-Identifier: BSD-2-Clause
"""Build CoolRunner-II readback images without a vendor installation."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import coolrunner2

QF = [12274, 12278, 25808, 25812, 55341, 123249, 209357, 296403]


def encode(part, bits, lengths, width):
    # Split into normal programmer records to exercise the JEDEC parser.
    records = ['\x02fixture', f'QF{len(bits)}', 'N DEVICE ' + part.upper()]
    start = 0
    for block in range(len(lengths)//16):
        sections = [('ZIA', [width]*40), ('PLA AND array', [80]*56),
                    ('PLA OR array', [16]*56),
                    ('I/O Macrocell Config', lengths[16*block:16*block+16])]
        for title, sizes in sections:
            records.append(f'Note Block {block} {title}')
            for length in sizes:
                records.append(f'L{start:06d} ' + bits[start:start+length])
                start += length
    records.extend(['Note Global', f'L{start:06d} ' + bits[start:]])
    checksum = sum(int(bits[i:i+8][::-1], 2) for i in range(0, len(bits), 8)) & 65535
    data = '*\r\n'.join(records + [f'C{checksum:04X}', '\x03']).encode()
    return data + b'%04X' % (sum(data) & 65535)


def fixtures():
    text = (ROOT / 'third_party/prjcombine/coolrunner2.txt').read_text(encoding='utf-8')
    models = dict(coolrunner2.models(text))
    assert [m[1] for m in models.values()] == QF
    for chip, package, _, pins in coolrunner2.packages(text):
        width, count, special, banks, sizes, routes = models[chip]
        offsets = []
        blocks = []
        pos = 0
        for i, size in enumerate(sizes):
            if i % 16 == 0:
                blocks.append(pos)
                pos += 40*width+5376
            offsets.append(pos)
            pos += size
        clk = special[0]
        assert clk in pins, chip+package
        out = max(k for k in pins if k != clk and k < len(sizes))
        key, inp = next((key, src-1) for key, src in routes[0].items()
                        if src > 0 and src-1 in pins and src-1 not in (clk, out, len(sizes)))
        b = ['1']*count
        start = blocks[out//16]
        b[start:start+width] = key[::-1]
        b[start+width*40] = '0'
        b[start+width*40+4480+out%16] = '0'
        ip, op = offsets[inp], offsets[out]
        if len(sizes) <= 64:
            b[ip+11:ip+13] = '00'
            b[op:op+5] = '00000'
            b[op+9:op+11] = '00'
            b[op+17:op+24] = '0000000'
        else:
            b[ip+5] = '0'
            b[ip+11:ip+13] = '00'
            b[op:op+6] = '000000'
            b[op+13:op+17] = '0000'
            b[op+20:op+23] = '000'
            b[op+27:op+29] = '00'
        b[pos:pos+3] = '100'
        meta = dict(inputs=['d', 'c'], outputs=['y'], bidir=[],
                    pins={key: pins[k][0] for key, k in zip('dcy', (inp, clk, out))},
                    balls={key: pins[k][1] for key, k in zip('dcy', (inp, clk, out))},
                    steps=['00', '10', '11', '01', '00', '01'], expect=list('LLHHHL'))
        yield chip, package, meta, b, sizes, width, op, start


def images():
    for chip, pkg, meta, b, sizes, width, op, start in fixtures():
        Path('cr.jed').write_bytes(encode(chip+'-6-'+pkg, ''.join(b), sizes, width))
        yield chip+pkg, meta



def special_images():
    chip, pkg, meta, b, sizes, width, op, start = next(fixtures())
    for name, changes, steps, expected in [
            ('ddr', {op+4: '1', op+26: '0'}, ['00', '01', '11', '10'], 'HLLH'),
            ('latch', {op+9: '01'}, ['00', '10', '11', '01', '00'], 'LLHLL'),
            ('open_drain', {op+19: '10001'}, ['00', '10', '00'], 'LZL'),
            ('toggle', {op+9: '10'}, ['00', '10', '11', '10', '11'], 'LLHHL')]:
        bits = b.copy()
        for offset, value in changes.items():
            bits[offset:offset+len(value)] = value
        Path('cr.jed').write_bytes(encode(chip+'-6-'+pkg, ''.join(bits), sizes, width))
        yield name, dict(meta, steps=steps, expect=list(expected))

    # A buried register in the first block drives the final block over
    # a separate interconnect lane. Exercise all four larger densities.
    text = (ROOT / 'third_party/prjcombine/coolrunner2.txt').read_text()
    models = dict(coolrunner2.models(text))
    seen = set()
    for chip, pkg, meta, bits, sizes, width, op, start in fixtures():
        if 16 not in sizes or chip in seen:
            continue
        seen.add(chip)
        rows = models[chip][-1]
        dest = next(i for i, x in enumerate(sizes) if x == 16)
        assert dest < 16 and start > 0
        lane, key = next((i, pattern) for i, row in enumerate(rows)
                         for pattern, src in row.items() if src == -1-dest and i != 0)
        base = 40*width
        bits[:width] = bits[start:start+width]
        bits[base] = '0'
        bits[base+4480+dest] = '0'
        config = base+5376+sum(sizes[:dest])
        bits[config:config+16] = '0000010111001100'
        pos = start+lane*width
        bits[pos:pos+width] = key[::-1]
        bits[start+base] = '1'
        bits[start+base+2*lane] = '0'
        bits[op+20] = '1'
        Path('cr.jed').write_bytes(encode(chip+'-6-'+pkg, ''.join(bits), sizes, width))
        yield chip+' buried', meta
    assert len(seen) == 4



def test(tool):
    def run(*args, error=None):
        p = subprocess.run([tool, *args, 'cr.jed'], capture_output=True, text=True, timeout=20)
        if error:
            assert p.returncode == 2 and error in p.stderr, (args, error, p.stderr)
        else:
            assert not p.returncode, (args, p.stderr)
        return p.stdout

    def graph(*args, **kwargs):
        return run('--equations', '--strict', '--format=graph-json', *args, **kwargs)

    names = set()
    for name, meta in images():
        names.add(name)
        g = json.loads(graph())
        assert g['device'] == name and len(g['storage']) == 1, (name, g)
        assert {p['pin']: p['ball'] for p in g['ports']} == {
            meta['pins'][n]: meta['balls'][n] for n in 'dcy'}, name
        d, c, y = meta['pins'].values()
        out = run('-e', f'set {d}=1;step;clock {c};set {d}=0;clock {c}')
        assert ''.join(x.split(f'P{y}=')[1][0] for x in out.splitlines()) == 'LHL', (name, out)
        if meta['balls']['d']:
            ball = meta['balls']['d']
            assert run('-e', f'set BALL_{ball}=1;step;clock {c};set {d}=0;clock {c}') == out
        fmt = run('--formats')
        for kind in ['json', 'graph-json', 'verilog', 'vhdl', 'abel --profile=portable',
                     'ahdl --profile=portable', 'plusasm --profile=portable', 'opal']:
            assert kind+'\tyes' in fmt, (name, fmt)
        assert 'cupl\tno' in fmt and 'galette\tno' in fmt
    for name, meta in special_images():
        d, c, y = meta['pins'].values()
        commands = ';'.join(f'set {d}={a};step' if name == 'open_drain' else
                            f'set {d}={a} {c}={b};step' for a, b in meta['steps'])
        out = run('-e', commands)
        levels = [x.split(f'P{y}=')[1][0] for x in out.splitlines()]
        assert levels == meta['expect'], (name, out)
    listed = subprocess.check_output([tool, '--devices'], text=True)
    assert len(names) == 42
    assert {s.split()[0] for s in listed.splitlines() if s.startswith('xc2c')} == names

    chip, pkg, meta, b, sizes, width, op, start = next(fixtures())
    d, c, y = meta['pins'].values()
    path = Path('cr.jed')

    def install(changes):
        bits = b.copy()
        for offset, value in changes.items():
            bits[offset:offset+len(value)] = value
        path.write_bytes(encode(chip+'-6-'+pkg, ''.join(bits), sizes, width))

    install({})
    graph('-d', 'xc2c32vq44', error='disagree')
    graph('-d', 'xc2c32xx44', error='unknown CoolRunner')
    install({start: '0'*width})
    graph(error='ZIA')
    install({op: '10000'})
    graph(error='clock code')
    install({op+20: '1001'})
    graph(error='output enable')
    install({op+4: '1', op+26: '0'})
    state, = json.loads(graph())['storage']
    assert state['initial'] and state['dual_edge']
    out = run('-e', f'step;set {c}=1;step;set {d}=1 {c}=0;step')
    assert ''.join(x.split(f'P{y}=')[1][0] for x in out.splitlines()) == 'HLH', out
    install({op+9: '01'})
    assert json.loads(graph())['storage'][0]['latch']
    install({op+9: '10'})
    assert json.loads(graph())['storage'][0]['toggle']
    install({op+19: '10001'})
    out = run('-e', f'step;set {d}=1;step')
    assert ''.join(x.split(f'P{y}=')[1][0] for x in out.splitlines()) == 'LZ', out


if __name__ == '__main__':
    tool = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as directory:
        prev = os.getcwd()
        try:
            os.chdir(directory)
            test(tool)
        finally:
            os.chdir(prev)
