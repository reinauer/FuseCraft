#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""jedsim --project for MAX+PLUS II: MAX 5000, MAX 9000, classic, MAX 7000.

The maps are the synthetic images of jedsim_max5000.py, jedsim_max9000.py
and jedsim_classic.py, and a MAX 7000 design fitted by cupl and max7fit.
jedsim --project writes recovered.tdf (AHDL), recovered.acf (the device,
pin locks and device options) and a project.json whose build step is
maxplus2 -c -i recovered. The checks read the files; MAX+PLUS II is not
needed. validate.py runs MAX+PLUS II through FUSECRAFT_MAXPLUS; without it
the result is INCONCLUSIVE, and a stand-in for maxplus2 that copies the
original map checks the rest of the flow.

Usage: jedsim_project_maxplus.py <bindir>
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import jedsim_classic  # noqa: E402
import jedsim_max5000  # noqa: E402
import jedsim_max9000  # noqa: E402

FILES = {'original.pof', 'project.json', 'recovered.acf', 'recovered.tdf', 'validate.py'}
STEP = ['maxplus2', '-c', '-i', 'recovered']
# A stand-in for maxplus2, called directly or as a wrapper with the
# program name first: the compile "builds" recovered.pof as a copy of
# the original.
FAKE = """import shutil, sys
from pathlib import Path
args = sys.argv[1:]
assert args == %r or args == %r[1:], sys.argv
assert Path('recovered.tdf').is_file() and Path('recovered.acf').is_file()
shutil.copy('original.pof', 'recovered.pof')
""" % (STEP, STEP)

checks = 0


def check(ok, what):
    global checks
    assert ok, what
    checks += 1


class Tools:
    def __init__(self, bindir, root):
        self.bindir = bindir
        self.library = bindir.parent / 'share/fusecraft/fusecraft.dl'
        self.env = dict(os.environ, FUSECRAFT_SHARE=str(self.library.parent))
        self.env.pop('LIBCUPL', None)
        self.env.pop('FUSECRAFT_MAXPLUS', None)
        self.root = root
        self.serial = 0

    def run(self, tool, args, cwd=None, code=0):
        suffix = '.exe' if os.name == 'nt' else ''
        p = subprocess.run([str(self.bindir / (tool + suffix)), *map(str, args)], cwd=cwd or self.root,
                           env=self.env, capture_output=True, text=True, timeout=900)
        check(p.returncode == code, (tool, args, p.returncode, (p.stdout + p.stderr)[-3000:]))
        return p

    def project(self, data, suffix='.pof', args=(), code=0):
        self.serial += 1
        path = self.root / f'map{self.serial}{suffix}'
        if isinstance(data, Path):
            path = data
        else:
            path.write_bytes(data)
        dest = self.root / f'project {self.serial}'
        p = self.run('jedsim', [*args, '--project', dest, path], code=code)
        return dest, path, p

    def files(self, dest):
        manifest = json.loads((dest / 'project.json').read_text())
        return manifest, (dest / 'recovered.acf').read_text(), (dest / 'recovered.tdf').read_text()

    def validate(self, dest, maxplus=None, code=0):
        # PATH without MAX+PLUS II
        path = [d for d in os.environ.get('PATH', '').split(os.pathsep)
                if d and not any((Path(d) / n).exists() for n in ('maxplus2', 'maxplus2.exe'))]
        env = dict(self.env, PATH=os.pathsep.join(path), FUSECRAFT_BIN=str(self.bindir))
        if maxplus:
            env['FUSECRAFT_MAXPLUS'] = maxplus
        p = subprocess.run([sys.executable, str(dest / 'validate.py')], cwd=str(self.root), env=env,
                           capture_output=True, text=True, timeout=600)
        check(p.returncode == code, (p.returncode, p.stdout, p.stderr))
        return p.stdout.strip()


def acf_pins(acf):
    """name -> (kind, location) of the CHIP section"""
    return {n: (k, v) for n, k, v in re.findall(r'(?m)^  \|(\w+) : (INPUT|OUTPUT)_PIN = (\w+);$', acf)}


def tdf_ports(tdf):
    return dict(re.findall(r'(?m)^  (P\w+) : (INPUT|OUTPUT);$', tdf))


def check_common(t, dest, manifest, acf, tdf, part, family):
    check(set(p.name for p in dest.iterdir()) == FILES, sorted(p.name for p in dest.iterdir()))
    check(manifest['part'] == part and manifest['toolchain'] == 'maxplus', manifest)
    check(manifest['steps'] == [STEP] and manifest['output'] == 'recovered.pof', manifest)
    check(manifest['target'] == 'maxplus-ahdl' and manifest['source'] == 'recovered.tdf', manifest)
    check(f'  DEVICE = {part};' in acf, acf)
    check(f'  DEVICE_FAMILY = {family};' in acf and 'EXPLICIT_FAMILY = 1;' in acf, acf)
    check(tdf.startswith('SUBDESIGN recovered\n') and tdf.rstrip().endswith('END;'), tdf)
    # Every port of the AHDL is locked to its pin, as an input or output.
    pins, ports = acf_pins(acf), tdf_ports(tdf)
    check(pins and set(pins) == set(ports), (pins, ports))
    for name, (kind, location) in pins.items():
        check(kind == ports[name], (name, kind, ports[name]))


def main(bindir, root):
    t = Tools(bindir, root)
    os.chdir(root)

    # MAX 5000: a registered pad from an expander, with an enable. The
    # POF names the part without a speed grade: the slowest is used.
    for n, part, pkg in ((16, 'EPM5016DC', 'D'), (32, 'EPM5032LC', 'L')):
        bits = jedsim_max5000.design(n)
        data = jedsim_max5000.pof(n, part, bits)
        dest, _, _ = t.project(data)
        manifest, acf, tdf = t.files(dest)
        slowest = '25' if n == 32 else '20'
        check_common(t, dest, manifest, acf, tdf, f'{part}-{slowest}', 'MAX5000')
        check(any('names no speed grade' in w for w in manifest['warnings']), manifest['warnings'])
        check(re.search(r'(?m)^  t\d+ : TRI;$', tdf) and '.oe = ' in tdf, tdf)
        check('SECURITY_BIT = OFF;' in acf, acf)
        # The pins of the test: d c e in, y out.
        pins = ((4, 7, 5, 8) if n == 16 else (6, 9, 7, 10)) if pkg in 'LJ' else (19, 2, 20, 3)
        locks = acf_pins(acf)
        check(sorted(int(v) for _, v in locks.values()) == sorted(pins), (locks, pins))
        # The same image as JEDEC with no package letter in the name.
        if n == 16:
            text = jedsim_max5000.jedec(part, bits)
            jdest, _, _ = t.project(text, '.jed')
            check(json.loads((jdest / 'project.json').read_text())['original'] == 'original.jed', jdest)
            check((jdest / 'recovered.tdf').read_text() == tdf, 'JEDEC and POF give the same AHDL')

    # MAX 9000: the POF names the speed grade; ball names on the PGA
    # and BGA packages.
    for part in ('epm9320lc84', 'epm9320gc280', 'epm9320abc356'):
        data = jedsim_max9000.pof(part, jedsim_max9000.design(part))
        dest, _, _ = t.project(data)
        manifest, acf, tdf = t.files(dest)
        check_common(t, dest, manifest, acf, tdf, part.upper() + '-15', 'MAX9000')
        check(not any('speed grade' in w for w in manifest['warnings']), manifest['warnings'])
        locations = [v for _, v in acf_pins(acf).values()]
        if part.endswith('lc84'):
            check(all(v.isdigit() for v in locations), locations)
        else:
            check(all(re.fullmatch(r'[A-Z]+\d+', v) for v in locations), locations)
        check(re.search(r'(?m)^  n\d+ : DFF;$', tdf) and '.clk = ' in tdf, tdf)
    # A register whose clear and preset can be active together: the DFF
    # gets both clrn and prn, unknown when both are low, as the device and
    # the MAX+PLUS II simulator are. Only the three-valued comparison can
    # prove such a map equal, even to itself, and project.json asks
    # validate.py for it.
    peripheral = root / 'peripheral.pof'
    peripheral.write_bytes(jedsim_max9000.pof('epm9320lc84', jedsim_max9000.peripheral('epm9320lc84')[0]))
    dest, _, _ = t.project(peripheral)
    manifest, acf, tdf = t.files(dest)
    check_common(t, dest, manifest, acf, tdf, 'EPM9320LC84-15', 'MAX9000')
    both = [q for q in re.findall(r'(?m)^  (n\d+)\.clrn = ', tdf) if f'  {q}.prn = !n' in tdf]
    check(both, tdf)
    check('clear and preset' in manifest.get('unknown levels', ''), manifest)
    t.run('jedcompare', ['--sequential', peripheral, peripheral], code=2)
    t.run('jedcompare', ['--sequential', '--match-unknown', peripheral, peripheral])
    peripheral_project = dest
    # A speed grade MAX+PLUS II does not have.
    data = jedsim_max9000.pof('epm9320lc84', jedsim_max9000.design('epm9320lc84')).replace(
        b'EPM9320LC84-15', b'EPM9320LC84-99')
    # The device text is covered by the CRC: rewrite it.
    body = data[:-2]
    data = body + jedsim_classic.crc(body).to_bytes(2, 'little')
    dest, _, _ = t.project(data)
    check('EPM9320LC84-99' not in (dest / 'recovered.acf').read_text() and
          'EPM9320LC84-20' in (dest / 'recovered.acf').read_text(), 'an unknown grade is not used')

    # The classic EPLD: cupl fits it, so the default project is CUPL;
    # --format=ahdl writes the MAX+PLUS II project.
    image = jedsim_classic.image()
    dest, path, _ = t.project(image)
    check(json.loads((dest / 'project.json').read_text())['target'] == 'cupl', dest)
    dest, _, _ = t.project(path, args=['--format=ahdl'])
    manifest, acf, tdf = t.files(dest)
    check_common(t, dest, manifest, acf, tdf, 'EP610PC-35', 'CLASSIC')
    # The part and grade the map names.
    old = jedsim_classic.packet(2, b'EP610\0')
    new = jedsim_classic.packet(2, b'EP610IPC-15\0')
    body = image[:-2].replace(old, new)
    dest, _, _ = t.project(body + jedsim_classic.crc(body).to_bytes(2, 'little'), args=['--format=ahdl'])
    manifest, acf, tdf = t.files(dest)
    check_common(t, dest, manifest, acf, tdf, 'EP610IPC-15', 'CLASSIC')
    check(not any('speed grade' in w for w in manifest['warnings']), manifest['warnings'])

    # Wrong formats.
    m5 = jedsim_max5000.pof(16, 'EPM5016DC', jedsim_max5000.design(16))
    _, _, p = t.project(m5, args=['--format=vhdl'], code=2)
    check('MAX+PLUS II project' in p.stderr, p.stderr)
    gal = root / 'gal.jed'
    gal.write_text('\x02*QP24*QF5892*F0*L0000 0*\x030000')
    _, _, p = t.project(gal, args=['-d', 'g22v10', '--format=ahdl'], code=2)
    check('AHDL project' in p.stderr, p.stderr)

    # validate.py: INCONCLUSIVE without MAX+PLUS II, PASS with a
    # stand-in that copies the original, called directly or as a wrapper.
    dest, _, _ = t.project(m5)
    out = t.validate(dest, code=2)
    check(out.startswith('INCONCLUSIVE: MAX+PLUS II not available: maxplus2 not found; set FUSECRAFT_MAXPLUS'),
          out)
    fake = root / 'fake_maxplus.py'
    fake.write_text(FAKE)
    folder = root / 'maxplus'
    folder.mkdir()
    if os.name == 'nt':
        (folder / 'maxplus2.bat').write_text(f'@"{sys.executable}" "{fake}" %*\n')
        # validate.py splits the setting with shlex in non-POSIX mode,
        # which keeps quotes: the paths go unquoted, as in the Quartus test.
        out = t.validate(dest, maxplus=f'{sys.executable} {fake}', code=0)
    else:
        script = folder / 'maxplus2'
        script.write_text(f'#!/bin/sh\nexec "{sys.executable}" "{fake}" "$@"\n')
        script.chmod(0o755)
        out = t.validate(dest, maxplus=str(folder), code=0)
        check(out.startswith('PASS: recovered.pof is equivalent'), out)
        (dest / 'recovered.pof').unlink()
        out = t.validate(dest, maxplus=f'{sys.executable} {fake}', code=0)
    check(out.startswith('PASS: recovered.pof is equivalent'), out)
    check('unknown levels' not in json.loads((dest / 'project.json').read_text()), dest)
    out = t.validate(peripheral_project, maxplus=f'{sys.executable} {fake}', code=0)
    check(out.startswith('PASS: recovered.pof is equivalent to original.pof '
                         '(jedcompare --sequential --match-unknown)'), out)

    # MAX 7000 with --format=ahdl: security, JTAG, the user code and
    # per-pin slew and turbo reach the .acf.
    if not t.library.is_file():
        print(f'{checks} checks; MAX 7000 skipped: no library at {t.library}')
        return
    work = root / 'm7'
    work.mkdir()
    (work / 'small.pld').write_text(
        'Name small; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\n'
        'Device epm7032splcc44;\n'
        'pin 4 = a; pin 5 = b; pin 6 = c; pin 43 = clk;\npin 24 = y; pin 25 = z; pin 26 = q;\n'
        'y = a $ b $ c;\nz = (a # b) & (b # c);\nq.d = a & !b; q.ck = clk;\n'
        'PROPERTY ALTERA {jtag = off};\nPROPERTY ALTERA {slew = slow};\n')
    t.run('cupl', ['-jxm1', '-u', t.library, 'small.pld'], work)
    pof = work / 'small.pof'
    options = dict(line.rsplit(' ', 1) for line in t.run('jedsim', ['--options', pof]).stdout.splitlines())
    dest, _, _ = t.project(pof, args=['--format=ahdl'])
    manifest, acf, tdf = t.files(dest)
    check(manifest['part'].startswith('EPM7032SLC44-') and 'DEVICE_FAMILY = MAX7000S;' in acf, acf)
    check(f"  MAX7000S_ENABLE_JTAG = {options['jtag'].upper()};" in acf, acf)
    check(f"  MAX7000S_USER_CODE = {options['user-code'][2:]};" in acf, acf)
    check(options['jtag'] == 'off' and options['pin 24 slew'] == 'slow', options)
    for pin in (24, 25, 26):
        check(tdf_ports(tdf).get(f'P{pin}') == 'OUTPUT', tdf)
        check(f'  |P{pin} : SLOW_SLEW_RATE = ON;' in acf, (pin, acf))
    check('jtag' not in manifest['not carried'] and 'user-code' not in manifest['not carried'], manifest)
    # Without --format, MAX 7000 stays a CUPL project.
    dest, _, _ = t.project(pof)
    check(json.loads((dest / 'project.json').read_text())['target'] == 'cupl', dest)
    check('unknown levels' not in json.loads((dest / 'project.json').read_text()), dest)

    # Portable AHDL: a pad that logic reads back is a BIDIR port driven
    # through a TRI. A register with clear and preset stays unknown when
    # both are active where the device model has it so (ATF150x), and
    # where the device resets first (MAX 7000), the preset gives way.
    (work / 'back.pld').write_text(
        'Name back; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\n'
        'Device f1504plcc44;\n'
        'pin 43 = clk; pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = q; pin 9 = y; pin 11 = z;\n'
        'q.d = a; q.ck = clk; q.ar = b; q.ap = c;\nz = a; z.oe = b;\ny = z.io & c;\n')
    t.run('cupl', ['-jxm1', '-u', t.library, 'back.pld'], work)
    tdf = t.run('jedsim', ['--equations', '--format=ahdl', '--profile=portable', work / 'back.jed']).stdout
    port = re.search(r'(?m)^  (\w+) : BIDIR;$', tdf)
    check(port, tdf)
    tri = re.search(rf'(?m)^  {port[1]} = (t\d+);$', tdf)
    check(tri and f'  {tri[1]}.oe = ' in tdf and re.search(rf'(?m)^  n\d+ = {port[1]};$', tdf), tdf)
    check(re.search(r'(?m)^  (n\d+)\.clrn = !n\d+;\n  \1\.prn = !n\d+;$', tdf), tdf)
    (work / 'cp.pld').write_text(
        'Name cp; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\n'
        'Device epm7032splcc44;\n'
        'pin 43 = clk; pin 4 = a; pin 5 = b; pin 6 = c; pin 24 = q;\n'
        'q.d = a; q.ck = clk; q.ar = b; q.ap = c;\n')
    t.run('cupl', ['-jxm1', '-u', t.library, 'cp.pld'], work)
    dest, _, _ = t.project(work / 'cp.pof', args=['--format=ahdl'])
    manifest, acf, tdf = t.files(dest)
    check(re.search(r'(?m)^  (n\d+)\.clrn = !(n\d+);\n  \1\.prn = !\(n\d+ & !\2\);$', tdf), tdf)
    check('unknown levels' not in manifest, manifest)
    print(f'{checks} checks')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    start = os.getcwd()
    with tempfile.TemporaryDirectory() as tmp:
        try:
            main(Path(sys.argv[1]).resolve(), Path(tmp))
        finally:
            # main works in the temporary directory; Windows cannot remove
            # the current directory of a process.
            os.chdir(start)
