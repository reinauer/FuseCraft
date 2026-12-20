# SPDX-License-Identifier: BSD-2-Clause
"""Construct a register, a gated output and malformed FLASH370 images."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

# (data, clock, output) for each physical placement.
PINS = {
    1: {'j': (10, 13, 2), 'y': (10, 13, 2), 'a': (4, 7, 40)},
    2: {'j': (10, 13, 2), 'y': (10, 13, 2)},
    3: {'j': (41, 20, 3), 'a': (36, 11, 91)},
    4: {'j': (41, 20, 3), 'a': (36, 11, 91), 'y': (41, 20, 3), 'g': (41, 20, 3)},
    5: {code: (59, 19, 143) for code in 'agu'},
}


def register(n):
    # All macrocells except the first are combinational with OE off.
    count, blocks, stride = [(13274, 2, 6384), (28578, 4, 7140), (28724, 4, 7174),
                             (57604, 8, 7197), (57732, 8, 7213)][n-1]
    width = 4 if n <= 3 else 5
    lanes = 36 if n == 1 else 39
    image = ['0'] * count
    for j in range(blocks):
        pos = 12768 + 96*j if n == 1 else stride*j + 6900
        for cell in range(16):
            cfg = ('0' if n < 3 else '00')
            if cell == j == 0:
                cfg += '00110'
            else:
                cfg += '110' if n in (2, 4) and cell % 2 else '11100'
            image[pos:pos+len(cfg)] = cfg
            pos += len(cfg)
        start = 12986 + 144*j if n == 1 else stride*(j+1) - lanes*width
        image[start:start+width*lanes] = ('1111' if width == 4 else '11110') * lanes
        if j == 0:
            lane = 4 if n == 1 else 0 if n == 2 else 2
            image[start+width*lane:start+width*(lane+1)] = '1000' if n == 1 else '0'*width
            image[6*lanes:8*lanes] = '1'*(2*lanes)
            image[6*lanes+2*lane] = '0'
            image[172*lanes] = '1'
    assert len(image) == count
    return image


def write(chip, image, note='', hex_form=False, padding='0'):
    bits = ''.join(image)
    total = sum(int(bits[i:i+8][::-1], 2) for i in range(0, len(bits), 8)) & 65535
    records = 'L0 ' + bits
    if hex_form:
        records = ''
        for start in range(0, len(bits), 509):
            chunk = bits[start:start+509]
            chunk += padding * (-len(chunk) % 4)
            records += f'K{start} {int(chunk, 2):0{len(chunk)//4}X}*\r\n'
        records = records[:-3]
    body = f'\x02{chip}*\r\nQF{len(bits)}*\r\n{note}{records}*\r\nC{total:04X}*\r\n\x03'.encode()
    tx = 23 * body.count(b'\n') if hex_form else sum(body)
    Path('flash.jed').write_bytes(body + f'{tx & 65535:04X}'.encode())


def images():
    for n, packages in PINS.items():
        for code, pins in packages.items():
            for version in ('', 'i'):
                name = f'cy7c37{n}{version}{code}'
                write(name, register(n))
                yield name, dict(pins=dict(zip('dcy', pins)), inputs=['d', 'c'], bidir=[],
                                 outputs=['y'], steps=['00', '10', '11', '01', '00', '01'],
                                 expect=list('LLHHHL'))


def test(tool):
    def run(*args, error=''):
        p = subprocess.run([tool, *args, 'flash.jed'], capture_output=True, text=True, timeout=20)
        if error:
            assert p.returncode == 2 and error.lower() in p.stderr.lower(), (args, p.stderr)
        else:
            assert p.returncode == 0, (args, p.stderr)
        return p.stdout

    def graph(*args, **kwargs):
        return run('--strict', '--equations', '--format=graph-json', *args, **kwargs)

    listed = subprocess.check_output([tool, '--devices'], text=True)
    names = set()
    for name, meta in images():
        names.add(name)
        model = json.loads(graph())
        assert model['device'] == name and len(model['storage']) == 1
        data, clk, out = meta['pins'].values()
        assert {p['pin'] for p in model['ports']} == {data, clk, out}
        if name.endswith('g'):
            coords = {p['ball'] for p in model['ports']}
            assert coords == ({'B5', 'F2', 'K6'} if out == 3 else {'R9', 'H13', 'C8'})
        result = run('-e', f'set {data}=1; step; clock {clk}; set {data}=0; clock {clk}')
        assert ''.join(x.split(f'P{out}=')[1][0] for x in result.splitlines()) == 'LHL', result
        fmt = run('--formats')
        for form in ('json', 'graph-json', 'verilog', 'vhdl', 'opal',
                     'abel --profile=portable', 'ahdl --profile=portable',
                     'plusasm --profile=portable', 'cupl --profile=portable'):
            assert form + '\tyes' in fmt, (name, fmt)
        assert 'cupl\tno' in fmt and 'galette\tno' in fmt
    assert len(names) == 28
    assert names == {s.split()[0] for s in listed.splitlines() if s.startswith('cy7c37')}

    bits = register(1)
    write('c371', bits)
    graph(error='requires a package')
    expected = graph('-d', 'C371', '--package', 'J')
    assert expected == graph('-d', 'CY7C371-143JC')
    graph('-d', 'CY7C371-999JC', error='ordering code')
    note = 'NOTE PACKAGE CY7C371-143JC*\r\n'
    for hex_form in (False, True):
        write('c371', bits, note, hex_form)
        assert graph() == expected
        graph('-d', 'c371a', error='disagree')
        graph('-d', 'c372j', error='disagree')
        path = Path('flash.jed')
        path.write_bytes(path.read_bytes()[:-4] + b'1234')
        graph(error='transmission checksum')
    write('c371', bits, note, True, '1')
    graph(error='padding')
    write('c371', bits, note + 'L0 0*\r\n', True)
    graph(error='mixed')
    write('c371j', bits, 'QP84*\r\n')
    graph(error='pin count')
    write('c373ig', register(3))
    graph(error='package')
    write('c371j', bits[:-1])
    graph(error='fuse count')
    bits[13002:13006] = '1111'
    write('c371j', bits)
    graph(error='unused matrix lane')
    bits[13002:13006] = '1100'
    write('c371ij', bits)
    graph(error='programming pin')

    for n, offset in ((1, 12961), (2, 28561), (3, 28708), (4, 57588), (5, 57716)):
        part = f'c37{n}' + ('a' if n == 5 else 'j')
        bits = register(n)
        for mode in (1, 2, 3):
            bits[offset:offset+2] = f'{mode:02b}'
            write(part, bits)
            if mode == 3 and n in (2, 4):
                graph(error='input latch')
            else:
                storage = json.loads(graph())['storage']
                assert len(storage) == (3 if mode == 1 else 2)
                assert sum(s['latch'] for s in storage) == (mode == 3)
        if n == 3:
            # The edge bit inverts the clock of the input register or latch.
            bits[28700] = '1'
            for mode, ext in (('10', 'ck'), ('11', 'le')):
                bits[offset:offset+2] = mode
                write(part, bits)
                text = run('--equations')
                assert f'IN2_0.{ext}  =>\n    !P' in text, text

    # Mode 2 is a T flip-flop on the same clock.
    for n, chip, (data, clk, out) in ((1, 'c371j', PINS[1]['j']), (4, 'c374ia', PINS[4]['a'])):
        bits = register(n)
        pos = 12768 if n == 1 else 6900
        width = 1 if n < 3 else 2
        bits[pos+width:pos+width+2] = '10'
        write(chip, bits)
        result = run('-e', f'set {data}=1; step; clock {clk}; clock {clk}; set {data}=0; clock {clk}')
        assert ''.join(x.split(f'P{out}=')[1][0] for x in result.splitlines()) == 'LHLL', result
        assert 'MC0.t' in run('--equations')

    # A set bit after the mode of a buried cell stores the pad of its
    # I/O cell instead of the cell's sum: Warp's input latches.
    # Cell 0 reads cell 1 through matrix lane 5 or 0.
    for n, chip, lane, code, pad in ((2, 'c372j', 5, '0000', 2), (4, 'c374j', 0, '01101', 3)):
        bits = register(n)
        size = 1 if n < 3 else 2
        cell = 6900 + size + 5
        bits[cell:cell+size+3] = '0' * (size + 2) + '1'
        width, stride = len(code), (7140 if n == 2 else 7197)
        old = 0 if n == 2 else 2
        start = stride - 39*width
        bits[start+width*old:start+width*(old+1)] = '1'*(width-1) + ('1' if width == 4 else '0')
        bits[start+width*lane:start+width*(lane+1)] = code
        bits[6*39:8*39] = '1'*(2*39)
        bits[6*39+2*lane] = '0'
        write(chip, bits)
        text = run('--equations')
        assert f'MC1.d  =>\n    P{pad}.io\n' in text and 'MC1.ck' in text, text
        # The block clock bit inverts the stored pad's clock as well.
        polarity = 6900 + 8 * (size + 5) + 8 * (size + 3)
        bits[polarity] = '1'
        write(chip, bits)
        text = run('--equations')
        assert f'MC1.d  =>\n    P{pad}.io\n' in text and 'MC1.ck  =>\n    !P' in text, text
        bits[polarity] = '0'
        bits[cell+size:cell+size+2] = '11'
        write(chip, bits)
        run('--equations', error='combinatorial buried cell input')

    # Asynchronous clear and preset reach the register independently
    # of the output enable and the inverted clock.
    bits = register(1)
    bits[12978] = '1'
    bits[12772:12774] = '01'
    for row, lane, choice in ((0, 11, '1100'), (2, 9, '0110'), (83, 17, '1110')):
        bits[row*72:row*72+72] = '1'*72
        bits[row*72+lane*2] = '0'
        bits[12986+lane*4:12990+lane*4] = choice
    write('c371j', bits)
    result = run('-e', 'step;set 11=1 10=1 13=1;step;set 13=0;step;set 32=1;step;'
                 'set 33=1;step;set 32=0;step;set 11=0;step')
    assert ''.join(x.split('P2=')[1][0] for x in result.splitlines()) == 'ZLHLLHZ', result


if __name__ == '__main__':
    binary = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as directory:
        here = os.getcwd()
        try:
            os.chdir(directory)
            test(binary)
        finally:
            os.chdir(here)
