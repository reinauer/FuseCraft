# SPDX-License-Identifier: BSD-2-Clause
"""Check all compatibility layouts and the shared export interface."""
import gzip
import json
import os
import re
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT.parent / 'src/sim/pld/tests'))
from devices import DEVICES
from equations import jedec, probe_map, put_term

BIN = Path(sys.argv[1]).resolve()


def run(tool, *args, expected=0, env=None):
    name = tool + ('.exe' if os.name == 'nt' else '')
    p = subprocess.run([BIN / name, *args], capture_output=True, text=True, timeout=30, env=env)
    assert p.returncode == expected, (args, p.returncode, p.stdout[:100], p.stderr[:500])
    if expected:
        assert p.stderr and not p.stdout, (args, p.stdout[:100])
    return p.stdout


def layouts():
    assert len(DEVICES) == 80
    for d in DEVICES:
        bits = probe_map(d, [('X', '!Y')])
        if d.kind == 'T':
            put_term(bits, d.address - d.width, d.width, [], {})
        if d.kind == '6001':
            bits[8218:8222] = [1] * 4  # bypass both input banks
        if d.kind == 'V8':
            bits[64*d.width + 80] = 1  # enable the programmed product
        f = Path(d.name + '.jed')
        f.write_bytes(jedec(d, bits))
        args = ('--no-names', '--equations', f)
        graph = json.loads(run('jedsim', *args, '--format=graph-json'))
        assert run('jedsim', *args, '--format=opal').strip(), d
        if d.name == 'EC16P8':
            run('jed2pld', '-s', '-o', '-', f, expected=2)
            for fmt in ('opal', 'cupl'):
                text = run('jed2pld', '-s', '-o', '-', '-dEC16P8', '--format=' + fmt, f)
                assert run('jed2pld', '--version').splitlines()[0] in text
        # Unresolvable LIBCUPL suppresses system library search. Explicit
        # -u must still fail even though this model is built into the CLI.
        isolated = dict(os.environ, LIBCUPL=str(Path('absent.dl').resolve()))
        assert graph == json.loads(run('jedsim', *args, '--format=graph-json', env=isolated)), d
        named = run('jedsim', '--equations', '--labels', '--format=graph-json', f)
        assert named == run('jed2pld', '-s', '-o', '-', '--format=graph-json', f, env=isolated), d
        if d.name == 'PAL16L8':
            run('jedsim', *args, '-u', 'absent.dl', env=isolated, expected=2)
            run('jed2pld', '-s', '-o', '-', '--format=verilog', '-u', 'absent.dl',
                f, env=isolated, expected=2)
        nodes = {n[0] for n in graph['nodes']}
        assert graph['npins'] == d.pins, d
        for port in graph['ports']:
            assert {port['data'], port['enable']} <= nodes, (d, port)
        assert run('jedsim', *args, '--json') == run(
            'jedsim', *args, '-d', graph['device'], '--format=json'), d
        assert graph == json.loads(run('jedsim', *args, '-d', d.name, '--format=graph-json')), d
        run('jedsim', '--no-names', '-e', 'step', f)
        if d.kind in ('C', 'T', '6001', 'V10', 'V8'):
            cmd = f'step;set P{d.x}=1;step;set P{d.y}=1;step'
            actual = run('jedsim', '--no-names', '-e', cmd, f)
            levels = ''.join(line.split(f'P{d.output}=')[1][0] for line in actual.splitlines())
            assert levels == ('HLH' if d.negative else 'LHL'), (d, actual)
        if d.kind == 'MAPL':
            for jk in (0, 1):
                node = 11 if d.name == 'MAPL128' else 3
                bits[14622+node] = jk
                bits[14595+node] = jk  # enable D or keep K low
                for i in range(3):
                    bits[14568+i] = 1  # keep the page register cleared
                put_term(bits, 14394, 58, [], {})
                f.write_bytes(jedec(d, bits))
                actual = run('jedsim', '--no-names', '-e', 'set P6=1;step;set P1=1;step', f)
                assert f'P{d.output}=H' in actual.splitlines()[-1], (d, actual)


def boolean():
    # Read the emitted equations independently of the graph. Check every
    # input combination against the expected results from the source RTL.
    stem = ROOT / 'xc9500/comb-xc9536pc44'
    f = Path('comb.jed')
    f.write_bytes(gzip.decompress(stem.with_suffix('.jed.gz').read_bytes()))
    meta = json.loads(stem.with_suffix('.json').read_text())
    for fmt, args in [('opal', []), ('opal', ['-a']), ('abel', ['--profile=portable']),
                      ('ahdl', ['--profile=portable']), ('plusasm', ['--profile=portable'])]:
        opts = ['--format=' + fmt, *args]
        source = run('jedsim', '--equations', *opts, f)
        assert source == run('jed2pld', '-s', '-o', '-', *opts, f)
        body = source.split('BEGIN' if fmt == 'ahdl' else 'equations', 1)[1]
        logic = dict(re.findall(r'^ *([a-zA-Z0-9]+) = ([^;\n]+);?$', body, re.M))
        for step, expected in zip(meta['steps'], meta['expect']):
            values = dict(zip(('P%d' % meta['pins'][k] for k in meta['inputs']), map(int, step)))
            values.update({'0': 0, '1': 1, 'VCC': 1, 'GND': 0, 'vcc': 1, 'gnd': 0})

            def evaluate(key):
                if key not in values:
                    parts = logic[key].split()
                    if len(parts) == 1:
                        values[key] = (1 - evaluate(parts[0][1:]) if parts[0][0] in '!/'
                                       else evaluate(parts[0]))
                    else:
                        left, op, right = parts
                        a, b = evaluate(left), evaluate(right)
                        values[key] = {'*': a & b, '&': a & b, '+': a | b, '#': a | b,
                                       '$': a ^ b, ':+:': a ^ b}[op]
                return values[key]

            actual = ''.join('LH'[evaluate('P%d' % meta['pins'][k])] for k in meta['outputs'])
            assert actual == expected, (opts, step, actual, expected)
    for fmt in ('ahdl', 'plusasm'):
        run('jedsim', '--equations', '--format=' + fmt, f, expected=2)
    # without the profile, abel is the same-device ABEL-HDL source
    assert "device '" in run('jedsim', '--equations', '--format=abel', f)
    source = run('jedsim', '--equations', '--pld', '--profile=portable', f)
    assert re.search(r'Device\s+virtual;', source, re.I)
    Path('portable.pld').write_text(source)
    run('cupl', '-a', '-u', BIN.parent / 'share/fusecraft/fusecraft.dl', 'portable.pld')


def signatures():
    for name, start in [('GAL16V8', 2056), ('GAL20V8', 2568), ('GAL22V10', 5828), ('GAL6001', 8222)]:
        d = next(device for device in DEVICES if device.name == name)
        bits = probe_map(d, [('X', '!Y')])
        path = Path(name + '.jed')
        args = ('--equations', '--no-names', path)
        for printable in (True, False):
            data = (b'PLD-0123' if printable else b'X*/;Y' + bytes(3)) + bytes(name == 'GAL6001')
            bits[start:start+8*len(data)] = [int(b) for byte in data for b in f'{byte:08b}']
            path.write_bytes(jedec(d, bits))
            for fmt in ('json', 'graph-json'):
                doc = json.loads(run('jedsim', *args, '--format=' + fmt))
                assert doc.get('signature') == data.hex(), name
            source = run('jedsim', *args, '--pld')
            if printable:
                assert 'PartNo   PLD-0123;' in source
            else:
                assert '@ues ' + data.hex() in source and 'X*/;Y' not in source
                run('jedsim', *args, '--strict', '--pld', expected=2)


def names():
    f = Path('labels.jed')
    source = gzip.decompress((ROOT/'xc9500/comb-xc9536pc44.jed.gz').read_bytes())
    def notes(words):
        data = source.split(b'\x03')[0].replace(b'QP44*', b'QP44*NOTE PINS ' + words + b'*')
        f.write_bytes(data + b'\x030000')

    notes(b'/GATE:34 Status:9')
    flags = ('--equations', '--format=graph-json', f)
    def ports(*args):
        graph = json.loads(run('jedsim', *flags, *args))
        return {p['pin']: p for p in graph['ports']}
    assert ports()[34]['name'] == 'P34'
    named = ports('--labels')
    assert named[34]['name'] == 'P34_GATE' and named[34]['active_low_label']
    assert named[9]['name'] == 'P9_Status'
    assert 'GATE' in run('jed2pld', '-s', '-o', '-', *flags[1:])
    Path('labels.pld').write_text('Name labels; Device xc9536pc44; Pin 34=Companion;\n')
    assert ports('--labels')[34]['name'].lower() == 'p34_companion'
    pins = Path('labels.pins')
    pins.write_text('/Board:34\n')
    actual = ports('--pins', pins)
    assert actual[34]['name'] == 'P34_Board' and actual[9]['name'] == 'P9_Status'
    assert 'Status' in run('jedsim', '--equations', '--pld', '--pins', pins, f)
    run('jedsim', *flags, '--no-names', '--labels', expected=2)
    run('jedsim', *flags, '--no-names', '--pins', pins, expected=2)
    pins.write_text('a'*79 + ':9\n')
    assert ports('--pins', pins)[9]['name'] == 'P9_' + 'a'*79
    pins.write_text('a'*79 + ':9 /pin:34 JPin9_0:4 bad*/%:12\n')
    args = ('--equations', f, '--pins', pins)
    labeled = run('jedsim', *args, '--pld', '--profile=portable')
    assert 'JPin9_1 label ' + 'a'*79 in labeled
    assert 'JPin34_0 label pin' in labeled and 'bad%2A/%25' in labeled
    Path('aliased.pld').write_text(labeled)
    run('cupl', '-a', '-u', BIN.parent / 'share/fusecraft/fusecraft.dl', 'aliased.pld')
    signals = json.loads(run('jedsim', *args, '--json'))['signals']
    labels = {s['pin']: s['label'] for s in signals if 'label' in s}
    assert labels == {9: 'a'*79, 34: 'pin', 12: 'bad*/%'}, labels
    for invalid in (b'a:18 a:9', b'Gnd:1 gnd:2', b'a:9 b:9', b'a:45', b'a:0', b'a:4z', b'a'*80 + b':9'):
        notes(invalid)
        run('jedsim', *flags, '--labels', expected=2)
        run('jedsim', *flags, '--no-names')


def cli():
    f = Path('bus.jed')
    f.write_bytes(gzip.decompress((ROOT/'xc9500/bus-xc9536pc44.jed.gz').read_bytes()))
    assert 'xc9536pc44' in run('jedsim', '--devices')
    assert 'verilog\tyes' in run('jedsim', '--formats', f)
    for fmt in ('json', 'text', 'graph-json', 'verilog', 'vhdl', 'cupl'):
        arg = '--format=' + fmt
        reference = run('jedsim', '--equations', '--no-names', arg, f)
        assert reference == run('jed2pld', '-s', '-o', '-', arg, f)
        assert reference == run('jedsim', '-d', 'xc9536', '--package', 'pc44',
                                '--equations', '--no-names', arg, f)
    pin = json.loads(run('jedsim', '--equations', '--format=graph-json', f))['ports'][0]['pin']
    pins = Path('board.pins')
    pins.write_text(f'/Board:{pin}\n')
    for fmt in ('json', 'text', 'graph-json', 'verilog', 'vhdl', 'cupl'):
        assert 'Board' in run('jedsim', '--equations', '--format=' + fmt, '--pins', pins, f)
    pins.write_text(f'x:{pin} y:{pin}\n')
    out = Path('saved.v')
    out.write_text('old\n')
    run('jed2pld', '-s', '--format=verilog', '--pins', pins, '-o', out, f, expected=2)
    assert out.read_text() == 'old\n'
    run('jed2pld', '-s', '-u', 'missing.dl', '-o', '-', f, expected=2)
    run('jedsim', '--equations', '--json', '--format=verilog', f, expected=2)
    run('jedsim', '--equations', '--format=verilog', '--pins', pins, f, expected=2)


with tempfile.TemporaryDirectory() as tmp:
    cwd = os.getcwd()
    try:
        os.chdir(tmp)
        names()
        cli()
        boolean()
        layouts()
        signatures()
    finally:
        os.chdir(cwd)
