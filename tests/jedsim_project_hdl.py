#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""jedsim --project --format=verilog or vhdl for GAL and PAL fuse maps.

Designs compiled by cupl -j for GAL16V8, GAL20V8, GAL22V10 and a small
combinational PAL are read back by jedsim --project --format=verilog
and --format=vhdl into FuseCraft HDL projects: recovered.v or
recovered.vhd, recovered.pins and test vectors. validate.py compiles
them with cupl --top, checks the new map against the vectors with
csim -f and proves it equivalent with jedcompare. Maps that cupl --top
cannot take (a PAL16L8, a latch of gates) are refused with the reason,
and a GAL map without --format is still a CUPL project.

The rebuilt GAL22V10 and GAL16V8 maps keep a complemented register in
the macrocell of its pin: cupl --top writes PIN n = !q instead of a
buried register and a second macrocell for the inverter.

Usage: jedsim_project_hdl.py <bindir> [--yosys YOSYS] [--icarus-prefix DIR] [--ghdl GHDL]
Exit status 77 (skipped) when neither Yosys nor GHDL is available.
"""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

HEADER = 'Name {name}; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\n' \
         'Device {device};\n'
DESIGNS = [
    ('g22v10', 'comb', 'pin 2 = a; pin 3 = b; pin 4 = c; pin 23 = y; pin 22 = !z; pin 21 = w;\n'
                       'y = a & b # !c; z = a $ b; w = c & !b; w.oe = a;\n'),
    ('g22v10', 'reg', 'pin 1 = clk; pin 2 = a; pin 3 = b; pin 4 = r; pin 23 = q0; pin 22 = !q1; pin 21 = y;\n'
                      'q0.d = a $ q0; q1.d = q0 & b; q0.ar = r; q1.ar = r; q0.sp = \'b\'0; q1.sp = \'b\'0;\n'
                      'y = q0 # q1; y.oe = a;\n'),
    ('g22v10', 'preset', 'pin 1 = clk; pin 2 = a; pin 3 = b; pin 23 = q0; pin 22 = !q1;\n'
                         'q0.d = a $ q0; q1.d = q0 & !b; q0.ar = \'b\'0; q1.ar = \'b\'0;\n'
                         'q0.sp = a & b; q1.sp = a & b;\n'),
    # Output enables of one product term that read other outputs: an
    # always-enabled one (y), an active-low one (z) and one that can be
    # disabled (t). They fit only if the source reads the pins.
    ('g22v10', 'feedback', 'pin 2 = a; pin 3 = b; pin 4 = c; pin 5 = d; pin 6 = e; pin 7 = f;\n'
                           'pin 23 = y; pin 22 = !z; pin 21 = w; pin 20 = v; pin 19 = t;\n'
                           'y = a & b # c & d # e & f; z = a & c # b & d # e & !f;\n'
                           't = a & !b # c & !d; t.oe = e;\n'
                           'w = c $ d; w.oe = y & a; v = a # f; v.oe = z & b & t;\n'),
    # An always-enabled copy of an input that another output reads.
    ('g22v10', 'pincopy', 'pin 2 = a; pin 3 = b; pin 4 = c; pin 20 = x; pin 21 = y;\n'
                          'x = a; y = x & b # !x & c;\n'),
    # Outputs that copy a register: the complement, always enabled, and
    # the register itself with an enable of its own. The register stays
    # on its pin with the shared output enable.
    ('g16v8', 'copy', 'pin 1 = clk; pin 2 = a; pin 3 = b; pin 11 = !oe; pin 14 = !q0; pin 18 = y; pin 17 = z;\n'
                      'q0.d = a # !b & q0; y = !q0; z = q0; z.oe = b;\n'),
    ('g16v8', 'comb', 'pin 2 = a; pin 3 = b; pin 4 = c; pin 19 = y; pin 18 = !z;\n'
                      'y = a & b # !c; z = a $ b;\n'),
    ('g16v8', 'reg', 'pin 1 = clk; pin 2 = a; pin 3 = b; pin 11 = !oe; pin 19 = !q0; pin 18 = q1; pin 17 = y;\n'
                     'q0.d = a & !q0; q1.d = q0 $ q1 # b; y = q0 & q1;\n'),
    # Registered outputs without a named output enable pin: the model
    # enables them by pin 13, as the device does.
    ('g20v8', 'reg', 'pin 1 = clk; pin 2 = a; pin 3 = b; pin 22 = q0; pin 21 = q1;\n'
                     'q0.d = a $ q1; q1.d = q0 & b;\n'),
    ('g20v8', 'comb', 'pin 2 = a; pin 3 = b; pin 4 = c; pin 5 = d; pin 22 = y; pin 21 = z;\n'
                      'y = a & b & c & d # !a & !b; z = (a # c) & (b # d);\n'),
    ('p10l8', 'comb', 'pin 2 = a; pin 3 = b; pin 4 = c; pin 19 = !y; pin 18 = !z;\n'
                      'y = a & b; z = b # c;\n'),
]

checks = 0


class Tools:
    def __init__(self, bindir, root, env):
        self.bindir = bindir
        self.library = bindir.parent / 'share/fusecraft/fusecraft.dl'
        self.env = dict(os.environ, LIBCUPL=str(self.library), **env)
        self.env.pop('FUSECRAFT_SHARE', None)
        self.root = root

    def run(self, tool, args, cwd, code=0):
        global checks
        suffix = '.exe' if os.name == 'nt' else ''
        p = subprocess.run([str(self.bindir / (tool + suffix)), *map(str, args)], cwd=cwd, env=self.env,
                           capture_output=True, text=True, timeout=600)
        if code is not None:
            assert p.returncode == code, (tool, args, p.returncode, (p.stdout + p.stderr)[-3000:])
        checks += 1
        return p

    def compile(self, device, label, body):
        work = self.root / f'{device}-{label}'
        work.mkdir()
        (work / 'd.pld').write_text(HEADER.format(name='d', device=device) + body)
        self.run('cupl', ['-jxm1', 'd.pld'], work)
        return work / 'd.jed'

    def project(self, jed, label, fmt, code=0):
        dest = self.root / f'project {label} {fmt}'
        out = self.run('jedsim', ['--project', dest, f'--format={fmt}', '--validate', jed], self.root, code=code)
        manifest = json.loads((dest / 'project.json').read_text())
        assert out.stdout.strip() == manifest['validation'], (out.stdout, out.stderr, manifest)
        return dest, manifest


def check_project(dest, manifest, device, fmt):
    global checks
    source = 'recovered.vhd' if fmt == 'vhdl' else 'recovered.v'
    # The mode of a GAL16V8 or GAL20V8 is part of the name (g16v8s, g16v8ms).
    assert manifest['family'] == 'pld' and manifest['device'].startswith(device), manifest
    device = manifest['device']
    assert manifest['target'] == fmt and manifest['source'] == source, manifest
    assert manifest['constraints'] == 'recovered.pins', manifest
    assert manifest['steps'][0] == ['cupl', '{library}', '-j', '--top', 'recovered', '--pins',
                                    'recovered.pins', device, source], manifest
    assert manifest['steps'][1][0] == 'csim' and manifest['steps'][1][-2:] == ['-f', 'recovered'], manifest
    assert manifest['validation'].startswith('PASS: recovered.jed is equivalent'), manifest
    text = (dest / source).read_text()
    # No net may be called n<N>, a name GHDL runtimes built before
    # packaging/ghdl/names.patch use for their own nets.
    assert not re.search(r'\bn\d+\b', text), text
    pins = (dest / 'recovered.pins').read_text().splitlines()
    ports = [line.split(' : ') for line in pins if not line.startswith('#')]
    assert ports and all(re.fullmatch(rf'P{pin}(_\w+)?', name) for name, pin in ports), pins
    for name, _ in ports:
        assert name in text, (name, text)
    # cupl --top writes no PartNo: the signature of the GAL maps (PartNo x)
    # is named as not carried.
    signature = any(w.startswith('Not carried over: the signature') for w in manifest['warnings'])
    assert signature == (device[0] == 'g'), manifest
    vectors = (dest / 'recovered.si').read_text()
    order = re.search(r'ORDER: ([^;]*);', vectors).group(1).split(', ')
    assert all(re.fullmatch(r'P\d+', name) for name in order), order
    checks += 1


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('bindir', type=Path)
    parser.add_argument('--yosys', default=os.environ.get('FUSECRAFT_YOSYS') or shutil.which('yosys'))
    parser.add_argument('--icarus-prefix', type=Path)
    parser.add_argument('--ghdl', default=os.environ.get('FUSECRAFT_GHDL'))
    args = parser.parse_args()
    suffix = '.exe' if os.name == 'nt' else ''
    iverilog = None
    if args.icarus_prefix and (args.icarus_prefix / 'bin' / ('iverilog' + suffix)).is_file():
        iverilog = str(args.icarus_prefix / 'bin' / ('iverilog' + suffix))
    iverilog = iverilog or os.environ.get('FUSECRAFT_IVERILOG') or shutil.which('iverilog')
    formats = []
    env = {}
    if args.yosys:
        env['FUSECRAFT_YOSYS'] = args.yosys
        if iverilog:
            env['FUSECRAFT_IVERILOG'] = iverilog
            formats.append('verilog')
        if args.ghdl:
            env['FUSECRAFT_GHDL'] = args.ghdl
            formats.append('vhdl')
    if not formats:
        print('jedsim HDL projects need Yosys with Icarus Verilog or the FuseCraft GHDL runtime')
        return 77
    with tempfile.TemporaryDirectory(prefix='jedsim project hdl ') as directory:
        root = Path(directory)
        t = Tools(args.bindir.resolve(), root, env)
        maps = {}
        for device, label, body in DESIGNS:
            maps[device, label] = jed = t.compile(device, label, body)
            for fmt in formats:
                dest, manifest = t.project(jed, f'{device} {label}', fmt)
                check_project(dest, manifest, device, fmt)
        # A complemented register keeps the macrocell of its pin.
        for fmt in formats:
            for device, label, pin in (('g22v10', 'reg', 22), ('g16v8', 'reg', 19)):
                synth = (root / f'project {device} {label} {fmt}' / 'recovered.synth').read_text()
                assert re.search(rf'(?m)^PIN {pin} = !\w+;$', synth), synth
                assert len(re.findall(r'(?m)^PIN \d+ =', synth)) == len(
                    (root / f'project {device} {label} {fmt}' / 'recovered.pins').read_text().splitlines()) - 1, synth
        # Without --format a GAL is a CUPL project; --format=cupl is the same.
        jed = maps['g22v10', 'reg']
        for extra, name in (([], 'default'), (['--format=cupl'], 'cupl')):
            dest = root / f'project cupl {name}'
            t.run('jedsim', ['--project', dest, *extra, jed], root)
            manifest = json.loads((dest / 'project.json').read_text())
            assert manifest['target'] == 'cupl' and (dest / 'recovered.pld').exists(), manifest
        # Refusals name the reason and leave no directory.
        latch = 'pin 2 = s; pin 3 = r; pin 17 = q; pin 16 = qn;\n!q = r # qn; !qn = s # q;\n'
        refusals = [
            (t.compile('p16l8', 'comb', 'pin 2 = a; pin 3 = b; pin 19 = !y;\ny = a & b;\n'), 'verilog',
             'p16l8 has no FuseCraft Verilog or VHDL mapping'),
            (t.compile('g16v8', 'latch', latch), 'vhdl',
             '(a latch of gates), and FuseCraft Verilog and VHDL reject combinational cycles'),
            (t.compile('g16v8', 'constant', 'pin 1 = clk; pin 2 = a; pin 11 = !oe; pin 19 = q0; pin 18 = q1;\n'
                                            'q0.d = a; q1.d = \'b\'0;\n'), 'verilog',
             'the register of P18_q1 has constant data'),
            (jed, 'abel', 'a g22v10 project is a CUPL project, or for a GAL or PAL that cupl --top maps a '
                          'Verilog or VHDL project'),
        ]
        for n, (path, fmt, reason) in enumerate(refusals):
            dest = root / f'refused {n}'
            out = t.run('jedsim', ['--project', dest, f'--format={fmt}', path], root, code=2)
            assert reason in out.stderr and not dest.exists(), (reason, out.stderr)
        # A portable HDL profile is no project.
        out = t.run('jedsim', ['--project', root / 'portable', '--format=verilog', '--profile=portable', jed],
                    root, code=2)
        assert 'a project uses the native profile' in out.stderr, out.stderr
    print(f'{checks} checks passed ({", ".join(formats)})')
    return 0


if __name__ == '__main__':
    sys.exit(main())
