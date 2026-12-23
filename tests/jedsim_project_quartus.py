#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""jedsim --project for MAX 7000 parts without a CUPL entry: Quartus II.

max7fit -p fits a small design to EPM7192S, EPM7256S, AE and B, and
EPM7512AE and B parts, which have no CUPL entry, and to the EPM7160S,
which has one. jedsim --project writes a Quartus II 13.0 project for
each (for the EPM7160S with --format=vhdl; without it, a CUPL project):
the VHDL (or Verilog), a .qsf
with family, device, pin locations and device options, a .qpf, and a
project.json whose build step is quartus_sh --flow compile. The checks
read the files; Quartus is not needed. Device options are set by hand
in the bit stream or by max7fit: JTAG, slow slew, open drain, the turbo
bit of some or all cells, the user code and a register that powers up
high.

validate.py runs Quartus through FUSECRAFT_QUARTUS. Without it the result
is INCONCLUSIVE; a stand-in for quartus_sh that copies the original map
checks the rest of the flow.

Usage: jedsim_project_quartus.py <bindir>
"""
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

from jedsim_project_max7 import Tools, set_bit

DESIGN = """Name small; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;
Device %s;
pin = a; pin = b; pin = c; pin = clk;
pin = y; pin = z; pin = q;
y = a $ b $ c;
z = (a # b) & (b # c);
q.d = a & !q; q.ck = clk;
q.ar = c;
%s
"""
# part for max7fit -p, CUPL entry of the same family, Quartus family, DEVICE
# (the EPM7160S has a CUPL entry: Quartus II with --format=vhdl only)
PARTS = [
    ('EPM7160STC100-10', 'epm7160stqfp100', 'MAX7000S', 'EPM7160STC100-10'),
    ('EPM7192SQC160', 'epm7128stqfp100', 'MAX7000S', 'EPM7192SQC160-15'),
    ('EPM7256SRC208', 'epm7128stqfp100', 'MAX7000S', 'EPM7256SRC208-15'),
    ('EPM7256AETC144-7', 'epm7128aetqfp100', 'MAX7000AE', 'EPM7256AETC144-7'),
    ('EPM7512AETC144', 'epm7128aetqfp100', 'MAX7000AE', 'EPM7512AETC144-12'),
    ('EPM7512AEFC256-10', 'epm7128aetqfp100', 'MAX7000AE', 'EPM7512AEFC256-10'),
    ('EPM7256BTC144', 'epm7064btqfp100', 'MAX7000B', 'EPM7256BTC144-10'),
    ('EPM7512BUC169-7', 'epm7064btqfp100', 'MAX7000B', 'EPM7512BUC169-7'),
]
FILES = {'original.pof', 'project.json', 'recovered.qpf', 'recovered.qsf', 'recovered.vhd', 'validate.py'}
STEP = ['quartus_sh', '--flow', 'compile', 'recovered']
# A stand-in for quartus_sh, called directly or as a wrapper with the
# program name first: --flow compile "builds" recovered.pof as a copy
# of the original.
FAKE = """import shutil, sys
from pathlib import Path
args = sys.argv[1:]
assert args == %r or args == %r[1:], sys.argv
assert Path('recovered.qsf').is_file() and Path('recovered.qpf').is_file()
if Path('fail').exists():
    sys.exit(3)
shutil.copy('original.pof', 'recovered.pof')
""" % (STEP, STEP)

checks = 0


def check(ok, what):
    global checks
    assert ok, what
    checks += 1


def assignments(qsf):
    """global name -> value, and (name, value, target) of the others"""
    glob, inst = {}, set()
    for line in qsf.splitlines():
        if not line.strip() or line.startswith('#'):
            continue
        words = shlex.split(line)
        if words[0] == 'set_global_assignment' and words[1] == '-name':
            glob[words[2]] = ' '.join(words[3:])
        elif words[0] == 'set_instance_assignment' and words[1] == '-name' and words[4] == '-to':
            inst.add((words[2], words[3], words[5]))
        elif words[0] == 'set_location_assignment' and words[2] == '-to':
            inst.add(('LOCATION', words[1], words[3]))
        else:
            raise AssertionError(line)
    return glob, inst


def ball(pins, pin):
    """the ball of package position pin (row order from A1), as jedsim names it"""
    width = {49: 7, 100: 10, 169: 13, 400: 20}.get(pins, 16)
    return 'ABCDEFGHJKLMNPRTUVWY'[(pin - 1) // width] + str(1 + (pin - 1) % width)


def ports(hdl):
    """port name -> direction of the recovered entity or module"""
    found = dict((n, d) for n, d in re.findall(r'(?m)^\s+(P\w+) : (in|out|inout) std_logic', hdl))
    found.update((n, d) for d, n in re.findall(r'(?m)^\s+(input|output|inout) wire (P\w+)', hdl))
    return found


def stream_bits(data):
    offset = 12
    while offset + 6 <= len(data):
        tag = int.from_bytes(data[offset:offset + 2], 'little')
        count = int.from_bytes(data[offset + 2:offset + 6], 'little')
        if tag == 17:
            n = int.from_bytes(data[offset + 12:offset + 16], 'little')
            return [(data[offset + 18 + i // 8] >> (i % 8)) & 1 for i in range(n)]
        offset += 6 + count


class Quartus(Tools):
    def fit(self, part, entry, extra='', label=None):
        """a POF of the design for part, fitted by max7fit -p"""
        pof = super().fit(DESIGN % (entry, extra), label or part)
        self.run('max7fit', [pof.with_suffix('.pla').name, '-p', part, '-o', 'big.pof'], pof.parent)
        return pof.with_name('big.pof')

    def project(self, pof, label, args=(), code=0):
        dest = self.root / f'project {label}'
        p = self.run('jedsim', ['-u', self.library, *args, '--project', dest, pof], self.root, code=code)
        return dest, p

    def files(self, dest, source='recovered.vhd'):
        manifest = json.loads((dest / 'project.json').read_text())
        qsf = (dest / 'recovered.qsf').read_text()
        hdl = (dest / source).read_text()
        return manifest, qsf, hdl

    def validate(self, dest, quartus=None, code=0):
        # PATH without Quartus
        path = [d for d in os.environ.get('PATH', '').split(os.pathsep)
                if d and not any((Path(d) / n).exists() for n in ('quartus_sh', 'quartus_sh.exe'))]
        env = dict(self.env, PATH=os.pathsep.join(path))
        env.pop('FUSECRAFT_QUARTUS', None)
        if quartus:
            env['FUSECRAFT_QUARTUS'] = quartus
        p = subprocess.run([sys.executable, str(dest / 'validate.py')], cwd=str(self.root), env=env,
                           capture_output=True, text=True, timeout=600)
        check(p.returncode == code, (p.returncode, p.stdout, p.stderr))
        return p.stdout.strip()


def project_files(t, pof, part, family, device, label, args=()):
    dest, _ = t.project(pof, label, args)
    manifest, qsf, hdl = t.files(dest)
    check({p.name for p in dest.iterdir()} == FILES, sorted(p.name for p in dest.iterdir()))
    check(manifest['toolchain'] == 'quartus' and manifest['target'] == 'quartus-vhdl', manifest)
    check(manifest['steps'] == [STEP] and manifest['output'] == 'recovered.pof', manifest)
    check(manifest['part'] == device and manifest['original'] == 'original.pof', manifest)
    check(manifest['not carried'] == [], manifest)
    named = '-' in part
    check(any('names no speed grade' in w for w in manifest['warnings']) != named, manifest['warnings'])
    check((dest / 'original.pof').read_bytes() == pof.read_bytes(), 'original')
    check((dest / 'recovered.qpf').read_text() == 'QUARTUS_VERSION = "13.0"\nPROJECT_REVISION = "recovered"\n',
          'qpf')
    glob, inst = assignments(qsf)
    expected = {
        'FAMILY': family, 'DEVICE': device, 'TOP_LEVEL_ENTITY': 'recovered', 'VHDL_FILE': 'recovered.vhd',
        'RESERVE_ALL_UNUSED_PINS': 'AS INPUT TRI-STATED', 'ALLOW_POWER_UP_DONT_CARE': 'OFF',
        'REMOVE_DUPLICATE_REGISTERS': 'OFF', 'AUTO_OPEN_DRAIN_PINS': 'OFF', 'SLOW_SLEW_RATE': 'OFF',
        'MAX7000_OPTIMIZATION_TECHNIQUE': 'AREA',
        'AUTO_TURBO_BIT': 'ON', 'SECURITY_BIT': 'OFF', 'MAX7000_ENABLE_JTAG_BST_SUPPORT': 'ON',
    }
    if family == 'MAX7000S':
        expected['MAX7000S_JTAG_USER_CODE'] = 'FFFF'
    else:
        expected['MAX7000_JTAG_USER_CODE'] = 'FFFFFFFF'
    check(glob == expected, (glob, expected))
    # One location per port: PIN_n, or the ball of a grid array.
    found = ports(hdl)
    check(len(found) == 7 and 'entity recovered is' in hdl, hdl)
    check('synthesizable model for Quartus II' in hdl.splitlines()[0], hdl.splitlines()[0])
    pins = int(re.search(r'C(\d+)', device[7:]).group(1))
    grid = 'FC' in device or 'UC' in device or 'BC' in device
    places = {}
    for name in found:
        pin = int(re.match(r'P(\d+)', name).group(1))
        places[name] = 'PIN_' + (ball(400 if 'BC' in device else pins, pin) if grid else str(pin))
    check({(n, p) for _, p, n in (a for a in inst if a[0] == 'LOCATION')} == set(places.items()),
          (inst, places))
    check(all(a[0] == 'LOCATION' for a in inst), inst)
    return dest


def main(bindir, root):
    t = Quartus(bindir, root)
    for part, entry, family, device in PARTS:
        pof = t.fit(part, entry)
        has_entry = part.startswith('EPM7160S')
        project_files(t, pof, part, family, device, part, ['--format=vhdl'] if has_entry else [])
        if has_entry:
            # without --format: a CUPL project, fitted by max7fit
            dest, _ = t.project(pof, part + ' cupl')
            check((dest / 'recovered.pld').is_file() and not (dest / 'recovered.qsf').exists(), part)
            check(re.search(r'(?im)^device\s+epm7160stqfp100\s*;', (dest / 'recovered.pld').read_text()), part)

    pof = t.fit('EPM7512AETC144-10', 'epm7128aetqfp100', label='ae')
    data = pof.read_bytes()
    bits = stream_bits(data)
    cells = [i for i in range(512) if 0 in bits[i * 440:(i + 1) * 440]]
    check(len(cells) == 3, cells)
    pins = sorted(int(line.split()[1]) for line in t.run('jedsim', ['--options', pof], root).stdout.splitlines()
                  if line.endswith(' slew fast'))
    check(len(pins) == 3, pins)

    # -d names the speed grade; Quartus II 13.0 has no -5 or no EPM7512BQC208.
    dest, _ = t.project(pof, 'speed', ['-d', 'EPM7512AETC144-7'])
    check(t.files(dest)[0]['part'] == 'EPM7512AETC144-7', 'speed')
    dest, p = t.project(pof, 'bad speed', ['-d', 'EPM7512AETC144-5'], code=2)
    check('no EPM7512AETC144-5; its speed grades are 7,10,12' in p.stderr and not dest.exists(), p.stderr)
    other = t.fit('EPM7512BQC208', 'epm7064btqfp100')
    dest, p = t.project(other, 'no part', code=2)
    check('Quartus II 13.0 has no EPM7512BQC208' in p.stderr and not dest.exists(), p.stderr)
    dest, p = t.project(pof, 'cupl', ['--format=cupl'], code=2)
    check('has no CUPL device entry' in p.stderr and '--format=vhdl' in p.stderr, p.stderr)
    dest, p = t.project(pof, 'palasm', ['--format=palasm'], code=2)
    check('a Quartus II project with --format=vhdl' in p.stderr, p.stderr)

    # Verilog.
    dest, _ = t.project(pof, 'verilog', ['--format=verilog'])
    manifest, qsf, hdl = t.files(dest, 'recovered.v')
    check(manifest['target'] == 'quartus-verilog' and manifest['source'] == 'recovered.v', manifest)
    check(assignments(qsf)[0]['VERILOG_FILE'] == 'recovered.v' and 'module recovered (' in hdl, qsf)
    check(len(ports(hdl)) == 7, hdl)

    # JTAG off from max7fit; by hand a user code (the last 32 bits on AE)
    # and the turbo bit off in one cell or in all three. (jedsim refuses a
    # secured POF.)
    variant = t.fit('EPM7512AETC144-10', 'epm7128aetqfp100', 'PROPERTY ALTERA {jtag = off};',
                    label='jtag').read_bytes()
    used = [i for i in range(512) if 0 in stream_bits(variant)[i * 440:(i + 1) * 440]]
    check(len(used) == 3, used)
    for k in range(32):
        variant = set_bit(variant, len(bits) - 32 + k, (0x1234ABCD >> k) & 1)
    variant = set_bit(variant, 512 * 440 + 14 * used[0] + 11)
    path = root / 'options.pof'
    path.write_bytes(variant)
    opts = dict(line.rsplit(' ', 1) for line in t.run('jedsim', ['--options', path], root).stdout.splitlines())
    check(opts['jtag'] == 'off' and opts['user-code'] == '0x1234ABCD' and opts['security'] == 'off', opts)
    low = [k.split()[1] for k, v in opts.items() if k.endswith(' power') and v == 'low']
    check(len(low) == 1, opts)
    dest, _ = t.project(path, 'options')
    manifest, qsf, hdl = t.files(dest)
    glob, inst = assignments(qsf)
    check(glob['MAX7000_ENABLE_JTAG_BST_SUPPORT'] == 'OFF' and glob['MAX7000_JTAG_USER_CODE'] == '1234ABCD', glob)
    check(glob['SECURITY_BIT'] == 'OFF' and glob['AUTO_TURBO_BIT'] == 'ON', glob)
    check(glob['MAX7000_IGNORE_LCELL_BUFFERS'] == 'OFF' and manifest['not carried'] == [], (glob, manifest))
    # The cell is named by its register or by a kept node.
    turbo = [a for a in inst if a[0] == 'MAX7000_INDIVIDUAL_TURBO_BIT']
    check(len(turbo) == 1 and turbo[0][1] == 'OFF', inst)
    node = turbo[0][2]
    kept = re.search(r'attribute keep of %s : signal is true;' % node, hdl)
    register = re.search(r'(?m)^\s+%s <= ' % node, hdl) and re.search(r'signal %s : std_logic := ' % node, hdl)
    check(bool(kept) != bool(register), (node, hdl))
    # A pin that repeats the register of another pin's cell (w = q, read
    # from the cell: q has an output enable) has a cell of its own; at
    # low power that cell, the kept net that drives w, is named, not q's
    # register.
    rep = t.fit('EPM7512AETC144-10', 'epm7128aetqfp100', 'pin = w; pin = e; w = q; q.oe = e;', label='repeat')
    check(re.search(r'(?m)^P\d+  =>\n    LC\d+$', t.run('jedsim', ['--equations', rep], root).stdout), rep)
    report = rep.with_suffix('.fit').read_text()
    cell = {m.group(1): int(m.group(2)) - 1 for m in re.finditer(r'(?m)^(\w+)\s+\d+\s+LC(\d+)', report)}
    check({'q', 'w'} <= set(cell) and cell['q'] != cell['w'], report)
    path = root / 'repeat.pof'
    path.write_bytes(set_bit(rep.read_bytes(), 512 * 440 + 14 * cell['w'] + 11))
    dest, _ = t.project(path, 'repeat')
    manifest, qsf, hdl = t.files(dest)
    glob, inst = assignments(qsf)
    turbo = [a for a in inst if a[0] == 'MAX7000_INDIVIDUAL_TURBO_BIT']
    check(glob['AUTO_TURBO_BIT'] == 'ON' and len(turbo) == 1 and turbo[0][1] == 'OFF', (glob, inst))
    node = turbo[0][2]
    check(re.search(r'attribute keep of %s : signal is true;' % node, hdl) and
          not re.search(r'signal %s : std_logic := ' % node, hdl), (node, hdl))
    check(manifest['not carried'] == [], manifest)
    # Two of three cells low: AUTO_TURBO_BIT ON, and the two cells off.
    variant = data
    for cell in cells[1:]:
        variant = set_bit(variant, 512 * 440 + 14 * cell + 11)
    path = root / 'most.pof'
    path.write_bytes(variant)
    dest, _ = t.project(path, 'most')
    manifest, qsf, _ = t.files(dest)
    glob, inst = assignments(qsf)
    check(glob['AUTO_TURBO_BIT'] == 'ON' and glob['MAX7000_IGNORE_LCELL_BUFFERS'] == 'OFF', glob)
    turbo = [a for a in inst if a[0] == 'MAX7000_INDIVIDUAL_TURBO_BIT']
    check(len(turbo) == 2 and {a[1] for a in turbo} == {'OFF'} and manifest['not carried'] == [], (inst, manifest))
    # All cells low: AUTO_TURBO_BIT OFF and no cell of its own.
    variant = data
    for cell in cells:
        variant = set_bit(variant, 512 * 440 + 14 * cell + 11)
    path = root / 'low.pof'
    path.write_bytes(variant)
    dest, _ = t.project(path, 'low')
    glob, inst = assignments(t.files(dest)[1])
    check(glob['AUTO_TURBO_BIT'] == 'OFF' and 'MAX7000_IGNORE_LCELL_BUFFERS' not in glob, glob)
    check(not [a for a in inst if a[0] != 'LOCATION'], inst)
    # Slew and open drain from max7fit; open drain becomes an OPNDRN.
    pof2 = t.fit('EPM7512AETC144-10', 'epm7128aetqfp100', 'PROPERTY ALTERA {slew = slow};\n'
                 'PROPERTY ALTERA {open_drain = y};', label='slew')
    dest, _ = t.project(pof2, 'slew')
    manifest, qsf, hdl = t.files(dest)
    glob, inst = assignments(qsf)
    slow = {a[2] for a in inst if a[:2] == ('SLOW_SLEW_RATE', 'ON')}
    check(len(slow) == 3 and slow <= set(ports(hdl)), (slow, inst))
    drains = re.findall(r'(?m)^\s+od_(P\w+): opndrn port map \(a_in => n\d+, a_out => (P\w+)\);', hdl)
    check(len(drains) == 1 and drains[0][0] == drains[0][1], hdl)
    check('library altera;\nuse altera.altera_primitives_components.all;' in hdl, hdl)
    check(manifest['not carried'] == [], manifest)
    dest, _ = t.project(pof2, 'slew verilog', ['--format=verilog'])
    hdl = t.files(dest, 'recovered.v')[2]
    check(re.search(r'(?m)^\s+opndrn od_P\d+ \(\.in\(n\d+\), \.out\(P\d+\)\);', hdl), hdl)
    # A register that powers up high (bit 13 of its AE cell cleared).
    for cell in cells:
        path = root / 'high.pof'
        path.write_bytes(set_bit(data, 512 * 440 + 14 * cell + 13, 0))
        out = t.run('jedsim', ['--equations', '--json', path], root, code=None)
        # a combinational cell has no power-up level
        if not out.returncode and any(s.get('initial') == 1 for s in json.loads(out.stdout)['signals']):
            break
    dest, _ = t.project(path, 'high')
    hdl = t.files(dest)[2]
    check(len(re.findall(r"signal n\d+ : std_logic := '1';", hdl)) == 1, hdl)

    # A part with a CUPL entry stays a CUPL project unless --format asks
    # for HDL.
    small = t.fit('EPM7128AETC144', 'epm7128aetqfp144', label='entry')
    small = small.with_name('small.pof')
    dest, _ = t.project(small, 'entry cupl')
    check((dest / 'recovered.pld').is_file() and not (dest / 'recovered.qsf').exists(), 'cupl')
    dest, _ = t.project(small, 'entry quartus', ['--format=vhdl'])
    check(t.files(dest)[0]['part'] == 'EPM7128AETC144-10', 'entry quartus')

    # validate.py: no Quartus, a stand-in, a failing stand-in.
    dest, _ = t.project(pof, 'validate')
    out = t.validate(dest, code=2)
    check(out.startswith('INCONCLUSIVE: Quartus not available: quartus_sh not found'), out)
    fake = root / 'fake_quartus.py'
    fake.write_text(FAKE)
    if os.name == 'nt':
        command = f'{sys.executable} {fake}'
    else:
        command = f'{shlex.quote(sys.executable)} {shlex.quote(str(fake))}'
    out = t.validate(dest, command)
    check(out.startswith('PASS: recovered.pof is equivalent to original.pof'), out)
    check(json.loads((dest / 'project.json').read_text())['validation'] == out, out)
    (dest / 'fail').write_text('')
    out = t.validate(dest, command, code=1)
    check(out == 'FAIL: quartus_sh failed with exit status 3, see validate.log', out)
    (dest / 'fail').unlink()
    if os.name != 'nt':
        # FUSECRAFT_QUARTUS names the Quartus bin directory.
        bin_dir = root / 'quartus bin'
        bin_dir.mkdir()
        (bin_dir / 'quartus_sh').write_text(f'#!{sys.executable}\n' + FAKE)
        (bin_dir / 'quartus_sh').chmod(0o755)
        out = t.validate(dest, str(bin_dir))
        check(out.startswith('PASS'), out)
    print(f'{checks} checks passed')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    bindir = Path(sys.argv[1]).resolve()
    if not (bindir / ('max7fit' + ('.exe' if os.name == 'nt' else ''))).exists():
        print('max7fit not built')
        sys.exit(77)
    with tempfile.TemporaryDirectory() as tmp:
        main(bindir, Path(tmp))
