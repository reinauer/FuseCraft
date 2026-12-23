#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""jedsim --project for ispMACH 4000 fuse maps: refit with machfitr.

Designs fitted by cupl -j and machfitr for V, C and ZE entries are read
back by jedsim --project --validate into CUPL projects. validate.py
compiles each with cupl -j, fits the PLA again with machfitr and the
pad settings of recovered.lci, and proves the new map equivalent to
the original, device options included. The originals are also fitted
with a constraint file (termination, slow and fast slew, open drain,
both thresholds, per-pin termination on the ZE) and with the zero hold
time. A buried register edited to power up high is complemented in the
.pld, since machfitr starts registers low. A product of 30 long names
is wrapped in the .pld. A map of a part without a CUPL entry (the 56-ball LC4032ZC) is
refused.

Usage: jedsim_project_lc4k.py <bindir>
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SMALL = """Name small; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;
Device %s;
pin = a; pin = b; pin = c; pin = clk;
pin = y; pin = z; pin = q;
y = a $ b $ c;
z = (a # b) & (b # c);
q.d = a & !q; q.ck = clk;
"""
HEADER = """Name %s; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;
Device %s;
"""
NODE = """Name node; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;
Device lc4032v-tq44;
pin 2 = clk; pin 3 = a; pin 14 = y;
pinnode = n;
n.d = a; n.ck = clk;
y = n;
"""
ENTRIES = ['lc4032v-tq44', 'lc4064c-tq100', 'lc4128v-tq144', 'lc4064ze-tq48']

checks = 0


class Tools:
    def __init__(self, bindir, root):
        self.bindir = bindir
        self.library = bindir.parent / 'share/fusecraft/fusecraft.dl'
        self.env = dict(os.environ, LIBCUPL=str(self.library))
        for key in ('FUSECRAFT_SHARE', 'FUSECRAFT_FITTERS', 'FITTERDIR'):
            self.env.pop(key, None)
        self.root = root
        self.serial = 0

    def run(self, tool, args, cwd, code=0):
        global checks
        suffix = '.exe' if os.name == 'nt' else ''
        p = subprocess.run([str(self.bindir / (tool + suffix)), *map(str, args)], cwd=cwd, env=self.env,
                           capture_output=True, text=True, timeout=900)
        if code is not None:
            assert p.returncode == code, (tool, args, p.returncode, (p.stdout + p.stderr)[-3000:])
        checks += 1
        return p

    def fit(self, text, label, lci=None, extra=()):
        """The fuse map of a design: cupl -j, then machfitr again with
        the constraint file lci and the options extra if given."""
        self.serial += 1
        work = self.root / f'{self.serial:03d}-{label}'
        work.mkdir()
        name = re.search(r'(?im)^\s*Name\s+(\w+)', text).group(1)
        (work / f'{name}.pld').write_text(text)
        self.run('cupl', ['-jxm1', f'{name}.pld'], work)
        if lci is not None or extra:
            args = [f'{name}.pla', *extra]
            if lci is not None:
                (work / 'design.lci').write_text(lci)
                args += ['-lci', 'design.lci']
            self.run('machfitr', args, work)
        return work / f'{name}.jed'

    def options(self, jed):
        out = self.run('jedsim', ['--options', jed], jed.parent).stdout
        return dict(line.rsplit(' ', 1) for line in out.splitlines())

    def project(self, jed, label, code=0):
        dest = self.root / f'project {label}'
        out = self.run('jedsim', ['--project', dest, '--validate', jed], self.root, code=code)
        manifest = json.loads((dest / 'project.json').read_text())
        assert out.stdout.strip() == manifest['validation'], (out.stdout, manifest)
        return dest, manifest


def device(text, name):
    return re.sub(r'(?im)^\s*Device\s+[^;]*;', f'Device {name};', text)


def pin_of(opts, kind, value):
    return {int(k.split()[1]) for k, v in opts.items() if k.endswith(' ' + kind) and v == value}


def main(bindir, root):
    t = Tools(bindir, root)
    for entry in ENTRIES:
        for label, text in [('small', SMALL % entry),
                            ('count', device((ROOT / 'tests/xc95fit/fit_count.pld').read_text(), entry))]:
            jed = t.fit(text, f'{entry}-{label}')
            dest, manifest = t.project(jed, f'{entry} {label}')
            assert manifest['family'] == 'ispmach4000' and manifest['device'] == entry, manifest
            assert manifest['validation'].startswith('PASS: recovered.jed is equivalent'), manifest
            assert manifest['not carried'] == [], manifest
            assert manifest['steps'][1][:4] == ['machfitr', 'recovered.pla', '-lci', 'recovered.lci']
            assert (dest / 'original.jed').read_bytes() == jed.read_bytes()
            assert re.search(r'(?m)^Device\s+' + entry + ';', (dest / 'recovered.pld').read_text())
    # Pad settings from a constraint file, and the zero hold time.
    lci = """[PULLUP]
Default = DOWN;
[SLEWRATE]
SLOW = y, q;
FAST = z;
[IO TYPES]
q = LVCMOS33_OD;
a = LVCMOS33;
"""
    jed = t.fit(SMALL % 'lc4032v-tq44', 'pads', lci, ['-sh'])
    opts = t.options(jed)
    assert opts['termination'] == 'pull-down' and opts['zero-hold'] == 'on', opts
    assert len(pin_of(opts, 'slew', 'slow')) == 2 and len(pin_of(opts, 'open-drain', 'on')) == 1, opts
    assert len(pin_of(opts, 'threshold', 'high')) == 2, opts
    dest, manifest = t.project(jed, 'pads')
    assert manifest['validation'].startswith('PASS'), manifest['validation']
    assert manifest['steps'][1][-1] == '-sh' and manifest['not carried'] == [], manifest
    text = (dest / 'recovered.lci').read_text()
    assert 'Default = DOWN;' in text and '_OD;' in text and 'LVCMOS33;' in text, text
    # The ZE terminates each pin on its own.
    lci = """[PULLUP]
a = UP;
b = HOLD;
c = OFF;
y = DOWN;
"""
    jed = t.fit(SMALL % 'lc4064ze-tq48', 'ze', lci)
    opts = t.options(jed)
    assert {'pull-up', 'keeper', 'float', 'pull-down'} <= set(
        v for k, v in opts.items() if k.endswith(' termination')), opts
    dest, manifest = t.project(jed, 'ze')
    assert manifest['validation'].startswith('PASS'), manifest['validation']
    # A buried register that powers up high (as ispLEVER sets it for a
    # preset): machfitr starts registers low, so the node is complemented.
    jed = t.fit(NODE, 'node')
    config = t.run('jedinspect', ['--config', jed], jed.parent).stdout
    config, n = re.subn(r'(?m)^(mc \S+ .*clock=shared .*)init=reset', r'\1init=set', config)
    assert n == 1, config
    (jed.parent / 'high.cfg').write_text(config)
    high = jed.parent / 'high.jed'
    t.run('jededit', ['--config', 'high.cfg', '-o', high.name], jed.parent)
    assert '=1' in t.run('jedcompare', ['--list-state', high.name], jed.parent).stdout
    dest, manifest = t.project(high, 'node')
    assert manifest['validation'].startswith('PASS'), manifest['validation']
    assert re.search(r'(?m)^Pinnode = !\w+;', (dest / 'recovered.pld').read_text())
    # A product of 30 long names: the .pld wraps it, since cupl reads
    # lines of at most 256 characters.
    names = [f'input_signal_{i:02d}' for i in range(30)]
    wide = (HEADER % ('wide', 'lc4128v-tq144') + ''.join(f'pin = {n};\n' for n in names) +
            'pin = output_signal;\noutput_signal = ' +
            ' & '.join(n + ('\n' if i % 5 == 4 else '') for i, n in enumerate(names)) + ';\n')
    jed = t.fit(wide, 'wide')
    dest, manifest = t.project(jed, 'wide')
    assert manifest['validation'].startswith('PASS'), manifest['validation']
    assert max(len(l) for l in (dest / 'recovered.pld').read_text().splitlines()) < 256
    # A part without a CUPL entry: the LC4032ZC in the 56-ball csBGA.
    jed = t.fit(SMALL % 'lc4032zc-tq48', 'bga', extra=['-dev', 'LC4032ZC-M56'])
    dest = root / 'refused'
    out = t.run('jedsim', ['--project', dest, jed], root, code=2)
    assert 'lc4032zc-cs56 has no CUPL device entry' in out.stderr, out.stderr
    assert not dest.exists()
    print(f'{checks} checks passed')


if __name__ == '__main__':
    if not (Path(sys.argv[1]) / ('machfitr' + ('.exe' if os.name == 'nt' else ''))).is_file():
        print('machfitr was not built')
        sys.exit(77)
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(sys.argv[1]).resolve(), Path(tmp))
