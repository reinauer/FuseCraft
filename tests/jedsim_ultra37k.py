# SPDX-License-Identifier: BSD-2-Clause
"""Construct Ultra37000 registers and malformed images."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

COUNT, STRIDE, WIDTH = 30348, 7579, 11
STEER, CONFIG, OES = 6786, 6978, 7090
PIM = OES + 3 * 16 + 11
TAIL = 4 * STRIDE

# Data from the pad of macrocell 2, clock c0, output on the pad of
# macrocell 0, as (data, clock, output) pins of each package.
PINS = {'cy37064p100a': (93, 11, 91), 'cy37064vp100a': (93, 11, 91), 'cy37064p44j': (3, 10, 2),
        'cy37064p44a': (41, 4, 40), 'cy37064vp44y': (3, 10, 2), 'cy37064p84j': (5, 20, 3),
        'cy37064vp100bb': (5, 42, 35)}


def register():
    """Macrocell 0 a D register on c0 of lane 8 (pad 2); everything else unused."""
    image = ['0'] * COUNT
    for j in range(4):
        base = j * STRIDE
        for k in range(16):
            image[base + CONFIG + 7*k:base + CONFIG + 7*k + 7] = '1111001'
        for lane in range(39):
            image[base + PIM + WIDTH*lane:base + PIM + WIDTH*(lane+1)] = '1' * (WIDTH - 1) + '0'
    image[TAIL:TAIL + 24] = '1100' * 5 + '0000'
    image[CONFIG:CONFIG + 7] = '0000101'
    image[STEER] = '1'
    image[0:78] = '1' * 78
    image[2 * 8] = '0'
    image[PIM + WIDTH*8:PIM + WIDTH*9] = '0' + '1' * (WIDTH - 1)
    image[OES:OES + 3] = '100'
    return image


def write(chip, image, note=''):
    bits = ''.join(image)
    total = sum(int(bits[i:i+8][::-1], 2) for i in range(0, len(bits), 8)) & 65535
    body = f'\x02{chip}*\r\nQF{len(bits)}*\r\n{note}L0 {bits}*\r\nC{total:04X}*\r\n\x03'.encode()
    Path('ultra.jed').write_bytes(body + f'{sum(body) & 65535:04X}'.encode())


def images():
    for name, pins in PINS.items():
        write(name, register())
        yield name, dict(pins=dict(zip('dcy', pins)), inputs=['d', 'c'], bidir=[], outputs=['y'],
                         steps=['00', '10', '11', '01', '00', '01'], expect=list('LLHHHL'))


def test(tool):
    def run(*args, error=''):
        p = subprocess.run([tool, *args, 'ultra.jed'], capture_output=True, text=True, timeout=20)
        if error:
            assert p.returncode == 2 and error.lower() in p.stderr.lower(), (args, p.stderr)
        else:
            assert p.returncode == 0, (args, p.stderr)
        return p.stdout

    def graph(*args, **kwargs):
        return run('--strict', '--equations', '--format=graph-json', *args, **kwargs)

    def levels(data, clk, out, script):
        result = run('-e', script.format(d=data, c=clk))
        return ''.join(x.split(f'P{out}=')[1][0] for x in result.splitlines())

    listed = subprocess.check_output([tool, '--devices'], text=True)
    names = {s.split()[0] for s in listed.splitlines() if s.startswith('cy37')}
    for name, meta in images():
        assert name in names, name
        model = json.loads(graph())
        assert model['device'] == name and len(model['storage']) == 1
        data, clk, out = meta['pins'].values()
        assert {p['pin'] for p in model['ports']} == {data, clk, out}, model['ports']
        if name.endswith('bb'):
            assert {p['ball'] for p in model['ports']} == {'A5', 'E2', 'D5'}, model['ports']
        script = 'set {d}=1; step; clock {c}; set {d}=0; clock {c}'
        assert levels(data, clk, out, script) == 'LHL', name
        fmt = run('--formats')
        for form in ('json', 'graph-json', 'verilog', 'vhdl', 'abel --profile=portable',
                     'cupl --profile=portable'):
            assert form + '\tyes' in fmt, (name, fmt)
        assert 'cupl\tno' in fmt
    for size in ('032', '064', '128', '192', '256', '384', '512'):
        assert any(n.startswith('cy37' + size) for n in names), size

    bits = register()
    data, clk, out = PINS['cy37064p100a']
    # Warp's header names the die and pins; the package note the rest.
    write('Cypress cy37064p100 Jedec Fuse File: t.jed\r\n\r\ncy37064p100', bits)
    assert json.loads(graph())['device'] == 'cy37064p100a'
    write('c37064', bits)
    graph(error='requires a package')
    write('c37064', bits, 'NOTE PACKAGE cy37064vp100-100bbc*\r\n')
    assert json.loads(graph())['device'] == 'cy37064vp100bb'
    graph('-d', 'cy37064p100a', error='disagree')
    write('c37064', bits)
    assert json.loads(graph('-d', 'CY37064P100-125AC'))['device'] == 'cy37064p100a'
    graph('-d', 'CY37064P100-125AX', error='temperature')
    graph('-d', 'cy37064p100q', error='package')
    graph('-d', 'cy37128p100a', error='disagree')
    write('cy37128p100a', bits)
    graph(error='fuse count')
    write('cy37064p100a', bits[:-1])
    graph(error='fuse count')
    write('cy37064p100a', bits, 'QP84*\r\n')
    graph(error='pin count')

    # Inverted output, then a T register: two clocks with T=1 return.
    bits[CONFIG + 4] = '0'
    write('cy37064p100a', bits)
    assert levels(data, clk, out, 'set {d}=1; step; clock {c}; set {d}=0; clock {c}') == 'HLH'
    bits[CONFIG + 4] = '1'
    bits[CONFIG + 2:CONFIG + 4] = '10'
    write('cy37064p100a', bits)
    assert levels(data, clk, out, 'set {d}=1; step; clock {c}; clock {c}; set {d}=0; clock {c}') == 'LHLL'
    assert 'MC0.t' in run('--equations')
    bits[CONFIG + 2:CONFIG + 4] = '00'

    # The block bit of c0 makes the register falling-edge.
    pol = OES + 48
    bits[pol] = '1'
    write('cy37064p100a', bits)
    assert 'MC0.ck  =>\n    !P11' in run('--equations')
    bits[pol] = '0'

    # An input register on the dedicated input (in2, field 2), clocked by c1.
    bits[PIM + WIDTH*8:PIM + WIDTH*9] = '1' * (WIDTH - 1) + '0'
    bits[PIM + WIDTH*2:PIM + WIDTH*3] = '0' + '1' * (WIDTH - 1)
    bits[16] = '1'
    bits[2 * 2] = '0'
    write('cy37064p100a', bits)
    text = run('--equations')
    assert 'MC0.d  =>\n    P36\n' in text, text
    bits[TAIL + 8:TAIL + 12] = '1010'
    write('cy37064p100a', bits)
    text = run('--equations')
    assert 'IN2_0.d  =>\n    P36\n' in text and 'IN2_0.ck  =>\n    P15\n' in text, text
    bits[TAIL + 21] = '1'
    write('cy37064p100a', bits)
    assert 'IN2_0.ck  =>\n    !P15\n' in run('--equations')
    bits[TAIL + 8:TAIL + 12] = '1001'
    write('cy37064p100a', bits)
    assert 'IN2_1.d  =>\n    IN2_0\n' in run('--equations')
    bits[TAIL + 8:TAIL + 12] = '1100'
    bits[TAIL + 21] = '0'

    # Selector checks.
    bits[PIM + WIDTH*2 + 1] = '0'
    write('cy37064p100a', bits)
    graph(error='invalid Ultra37000 interconnect selector')
    bits[PIM + WIDTH*2:PIM + WIDTH*3] = '1' * WIDTH
    write('cy37064p100a', bits)
    graph(error='invalid Ultra37000 interconnect selector')
    bits[PIM + WIDTH*2:PIM + WIDTH*3] = '1' * (WIDTH - 1) + '0'
    write('cy37064p100a', bits)
    graph(error='unused interconnect lane')
    bits[PIM + WIDTH*2:PIM + WIDTH*3] = '0' + '1' * (WIDTH - 1)
    bits[OES + 2] = '1'
    write('cy37064p100a', bits)
    graph(error='output enable selection')
    bits[OES + 2] = '0'

    # Active-low output enable through the first term of the half block.
    bits[OES:OES + 3] = '010'
    bits[80 * 78:81 * 78] = '1' * 78
    bits[80 * 78 + 2 * 2 + 1] = '0'
    bits[pol + 4] = '1'
    write('cy37064p100a', bits)
    assert 'P91.oe  =>\n    P36\n' in run('--equations')
    write('cy37064p100a', bits)
    run('--equations', '--format=cupl', error='--profile=portable')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        prev = os.getcwd()
        try:
            os.chdir(tmp)
            test(sys.argv[1])
        finally:
            # Windows cannot remove the current directory of a process.
            os.chdir(prev)
    print('TEST-OK')
