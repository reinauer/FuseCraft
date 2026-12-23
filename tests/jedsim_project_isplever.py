#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""jedsim --project for ispLSI 1000 and 2000: an ispLEVER Classic ABEL project.

The maps are the register images of jedsim_isplsi.py and jedsim_isplsi2000.py. jedsim --project
writes recovered.abl (ABEL with unnumbered pins), recovered.xpn (the pin
locks), options.par (the device options) and a project.json whose steps
are the ispEXPERT compiler flow ending in dpm. The checks read the files;
ispLEVER is not needed. validate.py runs the steps through
FUSECRAFT_ISPLEVER; without it the result is INCONCLUSIVE, and a stand-in
whose dpm copies the original map checks the rest of the flow.

Usage: jedsim_project_isplever.py <bindir>
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import jedsim_isplsi  # noqa: E402
import jedsim_isplsi2000 as lsi2  # noqa: E402

FILES = {'original.jed', 'options.par', 'project.json', 'recovered.abl', 'recovered.xpn', 'validate.py'}
PROGRAMS = ['ahdl2blf', 'iblifopt', 'iblflink', 'iblifopt', 'idiofft', 'dpm', 'dpm']
# A stand-in for the steps, called through a wrapper with the program
# name first: the last dpm "fits" recovered.jed as a copy of the original.
FAKE = """import shutil, sys
from pathlib import Path
args = sys.argv[1:]
assert args[0] in %r, args
assert Path('recovered.abl').is_file() and Path('recovered.xpn').is_file()
if args[0] == 'dpm' and '-r' in args:
    assert args[args.index('-r') + 1] == 'options.par' and Path('options.par').is_file()
    shutil.copy('original.jed', 'recovered.jed')
""" % (sorted(set(PROGRAMS)),)

checks = 0


def check(ok, what):
    global checks
    assert ok, what
    checks += 1


def run(bindir, root, args, code=0):
    suffix = '.exe' if os.name == 'nt' else ''
    p = subprocess.run([str(bindir / ('jedsim' + suffix)), *map(str, args)], cwd=root,
                       capture_output=True, text=True, timeout=300)
    check(p.returncode == code, (args, p.returncode, p.stdout + p.stderr))
    return p


def main(bindir, root):
    serial = 0

    def project(data, args=(), code=0):
        nonlocal serial
        serial += 1
        path = root / f'map{serial}.jed'
        path.write_bytes(data)
        dest = root / f'project {serial}'
        return dest, run(bindir, root, [*args, '--project', dest, path], code)

    for part, (d, clock, reset, q) in jedsim_isplsi.CASES.items():
        data = jedsim_isplsi.image(part, jedsim_isplsi.register(part))
        dest, _ = project(data)
        check(set(p.name for p in dest.iterdir()) == FILES, sorted(p.name for p in dest.iterdir()))
        manifest = json.loads((dest / 'project.json').read_text())
        abl = (dest / 'recovered.abl').read_text()
        xpn = (dest / 'recovered.xpn').read_text()
        par = (dest / 'options.par').read_text()
        name = 'ispLSI' + part
        check(manifest['part'] == name and manifest['toolchain'] == 'isplever', manifest)
        check([s[0] for s in manifest['steps']] == PROGRAMS, manifest['steps'])
        check(manifest['output'] == 'recovered.jed' and manifest['source'] == 'recovered.abl', manifest)
        check(not any('speed grade' in w for w in manifest['warnings']), manifest)
        check(f'// PART: \t{name}\n' in xpn and f'PART\t\t\t{name}\n' in par, (xpn, par))
        # ABEL pins carry no numbers; the .xpn locks them.
        pins = re.findall(r'(?m)^  (\w+) pin;$', abl)
        check(pins and not re.search(r'(?m)^  \w+ pin \d', abl), abl)
        locks = dict((n, (k, v)) for n, k, v in re.findall(r'(?m)^(\w+)\t\t(IN|OUT)\t(\w+)$', xpn))
        check(sorted(locks) == sorted(pins), (locks, pins))
        # The pins keep their places: numbers, or balls on the grid arrays.
        balls = 'LG' in part
        for pin, kind in ((d, 'IN'), (clock, 'IN'), (q, 'OUT')):
            k, v = locks.get(f'P{pin}', (None, None))
            check(k == kind and (re.fullmatch(r'[A-Z]+\d+', v) if balls else v == str(pin)), (part, pin, xpn))
        check('Y1_AS_RESET' in par and 'SECURITY\t\tOFF' in par, par)
        # The register maps leave the 1016 Y2 pin (the ISP clock) unused.
        check('ISP_EXCEPT_Y2\tOFF' in par, par)
        check(('y2-input' in manifest['options']) == part.startswith('1016'), manifest['options'])
        check('security' not in manifest['not carried'], manifest)

    # Without a speed grade in the map: the slowest, with a note; -d
    # names one.
    part = '1032E-70LT100'
    bits = jedsim_isplsi.register(part)
    bare = b'\x02*QF%d*G0*L0 ' % len(bits) + bits + b'*\x030000'
    dest, _ = project(bare, ['-d', 'isplsi1032elt100'])
    manifest = json.loads((dest / 'project.json').read_text())
    check(manifest['part'] == 'ispLSI1032E-70LT100', manifest)
    check(any('names no speed grade' in w for w in manifest['warnings']), manifest)
    dest, _ = project(bare, ['-d', 'ispLSI1032E-125LT100'])
    manifest = json.loads((dest / 'project.json').read_text())
    check(manifest['part'] == 'ispLSI1032E-125LT100', manifest)
    check(not any('speed grade' in w for w in manifest['warnings']), manifest)
    # A grade ispLEVER does not list falls back to the slowest.
    data = jedsim_isplsi.image('1032E-99LT100', bits)
    dest, _ = project(data)
    check(json.loads((dest / 'project.json').read_text())['part'] == 'ispLSI1032E-70LT100', dest)

    # An I/O cell latch of a pad: ABEL keeps it as a latch (:= and .LH)
    # of REGTYPE IOC, without the global reset, which Y1_AS_RESET gives
    # it; a register of the same cell keeps its .AR.
    for kind in ('latch', 'reg'):
        dest, _ = project(jedsim_isplsi.image('1016-60LJ44', jedsim_isplsi.stored('1016-60LJ44', kind)))
        abl = (dest / 'recovered.abl').read_text()
        if kind == 'reg':
            check('.lh = ' not in abl and 'REGTYPE' not in abl, abl)
            continue
        latch = re.search(r"(?m)^  PLSI property 'REGTYPE (n\d+) IOC';$", abl)
        check(latch, abl)
        q = latch[1]
        check(re.search(rf'(?m)^  {q} := n\d+;\n  {q}\.lh = n\d+;$', abl), abl)
        check(f'  {q}.ar = ' not in abl and f'  {q}.d = ' not in abl, abl)

    # ispLSI 2000: the part of each die, Y1 as a clock, and open drain,
    # which the fitter sets for the whole device.
    for pkg in lsi2.first_packages():
        m, pins, _ = lsi2.register(pkg)
        dest, _ = project(lsi2.image(pkg['part'], m.bits))
        check(set(os.listdir(dest)) == FILES, dest)
        par = (dest / 'options.par').read_text()
        check(f"PART\t\t\t{pkg['part']}\n" in par, par)
        xpn = (dest / 'recovered.xpn').read_text()
        check(all(re.search(rf"\t{pkg['ball'].get(v, v)}$", xpn, re.M) for v in pins.values()), xpn)
    pkg = next(lsi2.packages())
    lay = lsi2.Layout(pkg['die'])
    m, pins, _ = lsi2.register(pkg)
    m.gfield(0, 'clock', lay.clocks[('y1', 0)])
    m.set(*lay.y1reset, 0)
    dest, _ = project(lsi2.image(pkg['part'], m.bits))
    check('Y1_AS_RESET\t\tOFF\n' in (dest / 'options.par').read_text(), dest)
    check('y1-reset' not in json.loads((dest / 'project.json').read_text())['not carried'], dest)
    pkg = [p for p in lsi2.packages() if p['drain']][0]
    lay = lsi2.Layout(pkg['die'])
    m, pins, (d, y) = lsi2.register(pkg)
    m.ifield(y, 'drain', '0')
    dest, _ = project(lsi2.image(pkg['part'], m.bits))
    abl, par = (dest / 'recovered.abl').read_text(), (dest / 'options.par').read_text()
    manifest = json.loads((dest / 'project.json').read_text())
    # One open-drain pad: an enable that drives low only, not carried.
    check('OPENDRAIN\t\tOFF\n' in par and 'OPENDRAIN' not in abl and '.oe' in abl, (par, abl))
    check(f"pin {pins['y']} open-drain" in manifest['not carried'], manifest)
    for io in range(len(lay.ios)):
        m.ifield(io, 'drain', '0')
    dest, _ = project(lsi2.image(pkg['part'], m.bits))
    abl, par = (dest / 'recovered.abl').read_text(), (dest / 'options.par').read_text()
    manifest = json.loads((dest / 'project.json').read_text())
    check('OPENDRAIN\t\tON\n' in par and "PLSI PROPERTY 'OPENDRAIN ON';" in abl and '.oe' not in abl,
          (par, abl))
    check(not any('open-drain' in k for k in manifest['not carried']), manifest)

    # Another format is refused.
    data = jedsim_isplsi.image('1016-60LJ44', jedsim_isplsi.register('1016-60LJ44'))
    _, p = project(data, ['--format=vhdl'], code=2)
    check('ispLEVER Classic ABEL project' in p.stderr, p.stderr)

    # validate.py: INCONCLUSIVE without ispLEVER, PASS with a stand-in.
    dest, _ = project(data)
    path = [d for d in os.environ.get('PATH', '').split(os.pathsep)
            if d and not any((Path(d) / n).exists() for n in ('ahdl2blf', 'ahdl2blf.exe'))]
    env = dict(os.environ, PATH=os.pathsep.join(path), FUSECRAFT_BIN=str(bindir))
    env.pop('FUSECRAFT_ISPLEVER', None)

    def validate(code):
        p = subprocess.run([sys.executable, str(dest / 'validate.py')], cwd=str(root), env=env,
                           capture_output=True, text=True, timeout=600)
        check(p.returncode == code, (p.returncode, p.stdout, p.stderr))
        return p.stdout.strip()

    out = validate(2)
    check(out.startswith('INCONCLUSIVE: ispLEVER Classic not available: ahdl2blf not found; '
                         'set FUSECRAFT_ISPLEVER'), out)
    fake = root / 'fake_isplever.py'
    fake.write_text(FAKE)
    # Unquoted: validate.py splits the setting with shlex, in non-POSIX
    # mode on Windows, which keeps quotes.
    env['FUSECRAFT_ISPLEVER'] = f'{sys.executable} {fake}'
    out = validate(0)
    check(out.startswith('PASS: recovered.jed is equivalent'), out)
    print(f'{checks} checks')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(sys.argv[1]).resolve(), Path(tmp))
