#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""jedsim --project for GAL and PAL fuse maps: recompile with cupl.

Designs compiled by cupl -j for GAL and PAL devices are read back by
jedsim --project --validate into CUPL projects. Each project holds
recovered.si, test vectors whose expected levels jedsim takes from the
original map; validate.py compiles recovered.pld with cupl -j, checks
the new map against the vectors with csim -f and proves it equivalent
with jedcompare. A changed equation in recovered.pld fails csim, and a
secured original fails the option check (cupl does not set the G
field). A latch of two gates passes the vectors and jedcompare
--registers proves it; a loop that oscillates gets no vectors. A PAL map without a device name in its header validates
with the -d name that project.json records.

Usage: jedsim_project_pld.py <bindir>
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HEADER = 'Name {name}; Partno {partno}; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\n' \
         'Device {device};\n'
DESIGNS = [
    ('g16v8', 'comb', 'pin 2 = a; pin 3 = b; pin 4 = c; pin 19 = y; pin 18 = !z;\n'
                      'y = a & b # !c; z = a $ b;\n'),
    ('g16v8', 'reg', 'pin 1 = clk; pin 2 = a; pin 3 = b; pin 11 = !oe; pin 19 = q0; pin 18 = q1; pin 17 = y;\n'
                     'q0.d = a & !q0; q1.d = q0 $ q1 # b; y = q0 & q1;\n'),
    ('g22v10', 'reg', 'pin 1 = clk; pin 2 = a; pin 3 = b; pin 4 = r; pin 23 = q0; pin 22 = !q1; pin 21 = y;\n'
                      'q0.d = a $ q0; q1.d = q0 & b; q0.ar = r; q1.ar = r; q0.sp = \'b\'0; q1.sp = \'b\'0;\n'
                      'y = q0 # q1; y.oe = a;\n'),
    ('g20v8', 'comb', 'pin 2 = a; pin 3 = b; pin 4 = c; pin 5 = d; pin 22 = y; pin 21 = z;\n'
                      'y = a & b & c & d # !a & !b; z = (a # c) & (b # d);\n'),
    ('p16l8', 'comb', 'pin 2 = a; pin 3 = b; pin 4 = c; pin 19 = !y; pin 18 = !z;\n'
                      'y = a & b; z = b # c;\n'),
]

checks = 0


class Tools:
    def __init__(self, bindir, root):
        self.bindir = bindir
        self.library = bindir.parent / 'share/fusecraft/fusecraft.dl'
        self.env = dict(os.environ, LIBCUPL=str(self.library))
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

    def compile(self, device, label, body, partno='x'):
        work = self.root / f'{device}-{label}'
        work.mkdir()
        (work / 'd.pld').write_text(HEADER.format(name='d', partno=partno, device=device) + body)
        self.run('cupl', ['-jxm1', 'd.pld'], work)
        return work / 'd.jed'

    def project(self, jed, label, code=0):
        dest = self.root / f'project {label}'
        out = self.run('jedsim', ['--project', dest, '--validate', jed], self.root, code=code)
        manifest = json.loads((dest / 'project.json').read_text())
        assert out.stdout.strip() == manifest['validation'], (out.stdout, manifest)
        return dest, manifest


def validate(dest, bindir, code):
    p = subprocess.run([sys.executable, 'validate.py', '--tools', str(bindir)], cwd=dest,
                       capture_output=True, text=True, timeout=600)
    assert p.returncode == code, (p.returncode, p.stdout, p.stderr)
    return p.stdout.strip()


def main(bindir, root):
    global checks
    t = Tools(bindir, root)
    for device, label, body in DESIGNS:
        jed = t.compile(device, label, body)
        dest, manifest = t.project(jed, f'{device} {label}')
        assert manifest['family'] == 'pld' and manifest['device'].startswith(device), manifest
        assert 'environment' not in manifest or not manifest['environment'], manifest
        assert manifest['validation'].startswith('PASS: recovered.jed is equivalent'), manifest
        assert len(manifest["steps"]) == 2, manifest
        assert manifest["steps"][1][0] == "csim" and manifest['steps'][1][-2:] == ['-f', 'recovered']
        vectors = (dest / 'recovered.si').read_text()
        order = re.search(r'ORDER: ([^;]*);', vectors).group(1).split(', ')
        rows = vectors.split('VECTORS:\n')[1].split()
        assert len(rows) % len(order) == 0 and len(rows) // len(order) >= 8, vectors
        assert any(c in 'HL' for c in rows), vectors
    # A PAL map whose header does not name the device: -d gives it, and
    # project.json passes it on to jedcompare and jedsim --options.
    named = root / 'p16l8-comb' / 'd.jed'
    bare = root / 'bare.jed'
    bare.write_text(''.join(l for l in named.read_text().splitlines(True) if not l.startswith('Device')))
    dest = root / 'project bare'
    out = t.run('jedsim', ['-d', 'p16l8', '--project', dest, '--validate', bare], root)
    manifest = json.loads((dest / 'project.json').read_text())
    assert manifest['decoder'] == 'p16l8', manifest
    assert manifest['validation'].startswith('PASS: recovered.jed is equivalent'), manifest
    checks += 1
    # A changed equation: csim finds the vectors that differ.
    dest = root / f'project g16v8 comb'
    text = (dest / 'recovered.pld').read_text()
    changed = re.sub(r'(?m)^(P19|y) = ', r'\1 = !', text, count=1)
    assert changed != text, text
    (dest / 'recovered.pld').write_text(changed)
    result = validate(dest, bindir, 1)
    assert result.startswith('FAIL: ') and 'csim' in result, result
    checks += 1
    # A latch of two gates holds an unknown level from power-up: csim
    # settles at it, the vectors pass, and jedcompare --registers proves
    # the maps equal for every level the two latches share.
    latch = 'pin 2 = s; pin 3 = r; pin 17 = q; pin 16 = qn;\n!q = r # qn; !qn = s # q;\n'
    jed = t.compile('g16v8', 'latch', latch)
    dest, manifest = t.project(jed, 'latch')
    assert (dest / 'recovered.si').exists() and len(manifest['steps']) == 2, manifest
    assert manifest['validation'].startswith('PASS: recovered.jed is equivalent to original.jed '
                                             '(jedcompare --registers)'), manifest
    # A loop that oscillates does not settle: csim would stop at it, so
    # the project has no vectors.
    jed = t.compile('g16v8', 'ring', latch + 'pin 15 = o;\no = !o & !s;\n')
    dest, manifest = t.project(jed, 'ring', code=2)
    assert not (dest / 'recovered.si').exists() and len(manifest['steps']) == 1, manifest
    assert any(w.startswith('No test vectors: ') and 'does not settle' in w for w in manifest['warnings'])
    # The signature of the map is carried by PartNo.
    jed = t.compile('g16v8', 'sig', DESIGNS[0][2], partno='SIG42')
    dest, manifest = t.project(jed, 'sig')
    assert re.search(r'(?m)^PartNo\s+SIG42;', (dest / 'recovered.pld').read_text())
    assert manifest['validation'].startswith('PASS'), manifest
    # A secured original: cupl leaves the G field clear.
    jed = t.compile('g22v10', 'secure', DESIGNS[2][2])
    t.run('jededit', ['--security', '1', '--in-place', jed], jed.parent)
    dest, manifest = t.project(jed, 'secure', code=1)
    assert manifest['not carried'] == ['security'], manifest
    assert 'security on became off (the project cannot set it)' in manifest['validation'], manifest
    print(f'{checks} checks passed')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(sys.argv[1]).resolve(), Path(tmp))
