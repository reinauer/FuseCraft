#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""jedsim --project for XC7300: an XACT 6.0.1 PLUSASM project.

The maps are the synthetic XOR images of jedsim_xepld.py. jedsim --project
writes RECOVER.PLD (PLUSASM with the pins locked in the source),
RECOVER.VMF (the same locks for XACT 5.0 FITEQN -f), RECOVER.CTL (the
XEMAKE6 options) and a project.json whose step is XEMAKE6, rebuilding
RECOVER.PRG. The checks read the files; XACT is not needed. validate.py
runs XEMAKE6 through FUSECRAFT_XEPLD; without it the result is
INCONCLUSIVE, and a stand-in that copies the original map checks the
rest of the flow.

Usage: jedsim_project_xepld.py <bindir>
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import jedsim_xepld  # noqa: E402

FILES = {'original.jed', 'project.json', 'RECOVER.CTL', 'RECOVER.PLD', 'RECOVER.VMF', 'validate.py'}
# A stand-in for XEMAKE6, called through a wrapper with the program name
# first: it "fits" RECOVER.PRG as a copy of the original.
FAKE = """import shutil, sys
from pathlib import Path
args = sys.argv[1:]
assert args[0] == 'xemake6' and args[1:3] == ['-r', '-p'] and args[4:] == ['RECOVER.PLD', 'RECOVER.PRG'], args
assert 'DEVICE_OPTIONS: ' + args[3] + '\\r\\n' in Path('RECOVER.CTL').read_bytes().decode()
assert Path('RECOVER.PLD').is_file()
shutil.copy('original.jed', 'RECOVER.PRG')
"""
# XACT 6.0.1 parts: die, package, the grade used without one in the map.
PARTS = {'xc7318pc44': ('7318', 'PC44', '5'), 'xc7336pc44': ('7336', 'PC44', '5'),
         'xc7354pc44': ('7354', 'PC44', '12'), 'xc7354pc68': ('7354', 'PC68', '12'),
         'xc7372pc68': ('7372', 'PC68', '12'), 'xc7372pc84': ('7372', 'PC84', '12'),
         'xc73108pc84': ('73108', 'PC84', '12'), 'xc73108pq160': ('73108', 'PQ160', '12'),
         'xc73108pg144': ('73108', 'PG144', '12'), 'xc73108bg225': ('73108', 'BG225', '12')}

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

    for part, (n, _, a, b, y) in jedsim_xepld.CASES.items():
        data = jedsim_xepld.image(part, jedsim_xepld.design(part))
        if part not in PARTS:
            # No XACT 6.0.1 part: refused with the XACT 5.0 route.
            dest, p = project(data, code=2)
            check('XACT 6.0.1 has no part for ' + part in p.stderr and '--format=plusasm' in p.stderr, p.stderr)
            check(not dest.exists(), dest)
            continue
        dest, _ = project(data)
        check(set(p.name for p in dest.iterdir()) == FILES, sorted(p.name for p in dest.iterdir()))
        die, package, default = PARTS[part]
        # The synthetic maps name grade 5, which only the 44-pin dies have.
        speed = '5' if die in ('7318', '7336') else default
        name = f'XC{die}-{speed}{package}'
        manifest = json.loads((dest / 'project.json').read_text())
        check(manifest['part'] == name and manifest['toolchain'] == 'xepld', manifest)
        check(manifest['steps'] == [['xemake6', '-r', '-p', name, 'RECOVER.PLD', 'RECOVER.PRG']], manifest)
        check(manifest['output'] == 'RECOVER.PRG' and manifest['source'] == 'RECOVER.PLD', manifest)
        check(manifest['decoder'] == part and manifest['constraints'] == 'RECOVER.VMF', manifest)
        check(any('speed grade XACT does not list' in w for w in manifest['warnings']) == (speed != '5'),
              manifest['warnings'])
        check(any(w.startswith('Power-up levels are not preserved') for w in manifest['warnings']),
              manifest['warnings'])
        pld = (dest / 'RECOVER.PLD').read_text()
        vmf = (dest / 'RECOVER.VMF').read_bytes().decode()
        ctl = (dest / 'RECOVER.CTL').read_bytes().decode()
        check(pld.startswith('TITLE RECOVER\nCHIP RECOVER XEPLD\n') and '\nEQUATIONS\n' in pld, pld)
        check(ctl.startswith(f'DEVICE: SINGLE\r\nDEVICE_OPTIONS: {name}\r\n'), ctl)
        check(vmf.startswith(f'1 {name}\r\n') and vmf.endswith('\r\n'), vmf)
        locks = {n: w for _, n, w in re.findall(r'(?m)^(INPUTPIN|OUTPUTPIN) (\w+) PIN (\w+)$', pld)}
        vlocks = dict(re.findall(r'(?m)^(\w+) PIN(\w+)\r$', vmf))
        check(len(locks) == 3 and sorted(locks) == sorted(vlocks), (pld, vmf))
        # The pins keep their places: numbers, or balls on the grid arrays.
        balls = package in ('PG144', 'BG225')
        for pin, kind in ((a, 'INPUTPIN'), (b, 'INPUTPIN'), (y, 'OUTPUTPIN')):
            where = locks.get(f'P{pin}')
            check(re.search(rf'(?m)^{kind} P{pin} PIN ', pld), (part, pin, pld))
            if balls:
                check(re.fullmatch(r'[A-R]\d+', where or '') and
                      vlocks[f'P{pin}'] == f'{where[0]}{int(where[1:]):02d}', (part, pin, pld, vmf))
            else:
                check(where == str(pin) and vlocks[f'P{pin}'] == str(pin), (part, pin, pld, vmf))

    # Another format is refused.
    data = jedsim_xepld.image('xc7336pc44', jedsim_xepld.design('xc7336pc44'))
    _, p = project(data, ['--format=vhdl'], code=2)
    check('XACT 6.0.1 PLUSASM project' in p.stderr, p.stderr)

    # validate.py: INCONCLUSIVE without XACT, PASS with a stand-in.
    dest, _ = project(data)
    path = [d for d in os.environ.get('PATH', '').split(os.pathsep)
            if d and not any((Path(d) / n).exists() for n in ('xemake6', 'xemake6.exe'))]
    env = dict(os.environ, PATH=os.pathsep.join(path), FUSECRAFT_BIN=str(bindir))
    env.pop('FUSECRAFT_XEPLD', None)

    def validate(code):
        p = subprocess.run([sys.executable, str(dest / 'validate.py')], cwd=str(root), env=env,
                           capture_output=True, text=True, timeout=600)
        check(p.returncode == code, (p.returncode, p.stdout, p.stderr))
        return p.stdout.strip()

    out = validate(2)
    check(out.startswith('INCONCLUSIVE: XACT 6.0.1 not available: xemake6 not found; set FUSECRAFT_XEPLD'), out)
    fake = root / 'fake_xact.py'
    fake.write_text(FAKE)
    # Unquoted: validate.py splits the setting with shlex, in non-POSIX
    # mode on Windows, which keeps quotes.
    env['FUSECRAFT_XEPLD'] = f'{sys.executable} {fake}'
    out = validate(0)
    check(out.startswith('PASS: RECOVER.PRG is equivalent'), out)
    print(f'{checks} checks')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(sys.argv[1]).resolve(), Path(tmp))
