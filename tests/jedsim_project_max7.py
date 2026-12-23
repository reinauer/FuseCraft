#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""jedsim --project for MAX 7000 programming files: refit with max7fit.

Designs of tests/xc95fit are fitted by cupl -j and max7fit for S, AE and
B entries. jedsim --project --validate reads each POF back into a CUPL
project, which validate.py compiles with cupl -j (max7fit again) and
proves equivalent to the original, device options included: JTAG off,
slow slew, open-drain outputs, AE and B registers that power up high,
which the project writes as active-low nodes, and a slew rate and power
mode per pin (PROPERTY ALTERA output_fast and mc_power): designs that
set them are fitted for an EPM7032S, EPM7064S, EPM7128S and EPM7064AE,
jedsim reads the settings back and the project carries them, also into
a map whose slow slew bit of one pad is set by hand. A part without a
CUPL entry (EPM7512AE) gets a Quartus II project instead, and a CUPL
project of it is refused. A user code, 16 bits on S and 32 on AE and B,
goes into the project (PROPERTY ALTERA usercode).

Usage: jedsim_project_max7.py <bindir>
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
ENTRIES = ['epm7032splcc44', 'epm7064stqfp100', 'epm7128splcc84', 'epm7032aeplcc44',
           'epm7064btqfp100', 'epm7128aetqfp100']
DESIGNS = ['fit_count', 'fit_xc95']
SMALL = """Name small; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;
Device %s;
pin 4 = a; pin 5 = b; pin 6 = c; pin 43 = clk;
pin 24 = y; pin 25 = z; pin 26 = q;
y = a $ b $ c;
z = (a # b) & (b # c);
q.d = a & !q; q.ck = clk;
%s
"""

# Fast and slow outputs, low-power and turbo cells, a buried one among
# them (n), with the pins max7fit chooses
MIXED = """Name mixed; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;
Device %s;
PROPERTY ALTERA {output_fast = y w};
PROPERTY ALTERA {mc_power = z q n};
pin = [a, b, c, clk];
pin = [y, z, q, w];
pinnode = n;
n.d = a & b # !a & c; n.ck = clk;
y = a $ b $ c;
z = n & (b # c);
q.d = n $ q; q.ck = clk;
w = !n & a;
"""

checks = 0


class Tools:
    def __init__(self, bindir, root):
        self.bindir = bindir
        self.library = bindir.parent / 'share/fusecraft/fusecraft.dl'
        self.env = dict(os.environ, FUSECRAFT_SHARE=str(self.library.parent))
        self.env.pop('LIBCUPL', None)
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

    def fit(self, text, label):
        self.serial += 1
        work = self.root / f'{self.serial:03d}-{label}'
        work.mkdir()
        name = re.search(r'(?im)^\s*Name\s+(\w+)', text).group(1)
        (work / f'{name}.pld').write_text(text)
        self.run('cupl', ['-jxm1', '-u', self.library, f'{name}.pld'], work)
        return work / f'{name}.pof'

    def options(self, pof):
        out = self.run('jedsim', ['-u', self.library, '--options', pof], pof.parent).stdout
        return dict(line.rsplit(' ', 1) for line in out.splitlines())

    def project(self, pof, label, code=0):
        dest = self.root / f'project {label}'
        out = self.run('jedsim', ['-u', self.library, '--project', dest, '--validate', pof], self.root,
                       code=code)
        manifest = json.loads((dest / 'project.json').read_text())
        assert out.stdout.strip() == manifest['validation'], (out.stdout, manifest)
        return dest, manifest


def device(text, name):
    return re.sub(r'(?im)^\s*Device\s+[^;]*;', f'Device {name};', text)


def main(bindir, root):
    t = Tools(bindir, root)
    for entry in ENTRIES:
        for design in DESIGNS:
            text = device((ROOT / 'tests/xc95fit' / f'{design}.pld').read_text(), entry)
            pof = t.fit(text, f'{entry}-{design}')
            dest, manifest = t.project(pof, f'{entry} {design}')
            assert manifest['family'] == 'max7000' and manifest['device'] == entry, manifest
            assert manifest['output'] == 'recovered.pof' and manifest['original'] == 'original.pof'
            assert manifest['validation'].startswith('PASS: recovered.pof is equivalent'), manifest
            assert (dest / 'original.pof').read_bytes() == pof.read_bytes()
    # Options max7fit sets: JTAG off, slow slew, open-drain outputs.
    variants = [('PROPERTY ALTERA {jtag = off};', 'jtag', 'off'),
                ('PROPERTY ALTERA {slew = slow};', 'pin 24 slew', 'slow'),
                ('PROPERTY ALTERA {open_drain = y z};', 'pin 25 open-drain', 'on')]
    for n, (extra, key, value) in enumerate(variants):
        for entry in ('epm7032splcc44', 'epm7032aeplcc44'):
            pof = t.fit(SMALL % (entry, extra), f'option{n}-{entry}')
            assert t.options(pof)[key] == value, (extra, t.options(pof))
            dest, manifest = t.project(pof, f'option{n} {entry}')
            assert manifest['validation'].startswith('PASS'), (extra, manifest['validation'])
            assert manifest['not carried'] == [], manifest
    # A slew rate and power mode per pin: output_fast and mc_power.
    for entry in ('epm7032splcc44', 'epm7064stqfp100', 'epm7128splcc84', 'epm7064aetqfp100'):
        pof = t.fit(MIXED % entry, f'mixed-{entry}')
        report = pof.with_suffix('.fit').read_text()
        pins = dict(re.findall(r'(?m)^([yzqw])\s+(\d+)\s+LC', report))
        assert re.search(r'(?m)^n\s+-\s+LC\d+.*, low power', report), report
        opts = t.options(pof)
        for name, slew, power in (('y', 'fast', 'standard'), ('w', 'fast', 'standard'), ('z', 'slow', 'low'),
                                  ('q', 'slow', 'low')):
            assert opts[f'pin {pins[name]} slew'] == slew, (entry, name, opts)
            assert opts[f'pin {pins[name]} power'] == power, (entry, name, opts)
        dest, manifest = t.project(pof, f'mixed {entry}')
        assert manifest['validation'].startswith('PASS'), (entry, manifest['validation'])
        assert manifest['not carried'] == [], manifest
        text = (dest / 'recovered.pld').read_text()
        assert re.search(r'(?m)^PROPERTY ALTERA \{output_fast = \w+ \w+\};', text), text
        assert re.search(r'(?m)^PROPERTY ALTERA \{mc_power = \w+ \w+\};', text), text
    # Every cell at low power and every output slow.
    pof = t.fit(SMALL % ('epm7032splcc44', 'PROPERTY ALTERA {mc_power = on; slew = slow};'), 'lowpower')
    opts = t.options(pof)
    assert all(opts[f'pin {p} {k}'] == v for p in (24, 25, 26) for k, v in (('slew', 'slow'), ('power', 'low'))), opts
    dest, manifest = t.project(pof, 'lowpower')
    assert manifest['validation'].startswith('PASS') and manifest['not carried'] == [], manifest
    text = (dest / 'recovered.pld').read_text()
    assert 'PROPERTY ALTERA {mc_power = on};' in text and 'PROPERTY ALTERA {slew = slow};' in text, text
    # An AE register that powers up high: max7fit sets bit 13 of every
    # register cell (power up low); the bit of q's cell is cleared. The
    # project declares the node active low and writes its complement;
    # the node keeps the number of its cell (44 pins: node 44 + n).
    pof = t.fit(SMALL % ('epm7032aeplcc44', 'q.ar = c;'), 'high')
    high = pof.with_name('high.pof')
    high.write_bytes(power_up_high(t, pof, pof.read_bytes()))
    dest, manifest = t.project(high, 'high')
    assert manifest['validation'].startswith('PASS'), manifest['validation']
    text = (dest / 'recovered.pld').read_text()
    node = re.search(r'^Pinnode (\d+) = !LC(\d+);', text, re.M)
    assert node and int(node.group(1)) == 44 + int(node.group(2)), text
    assert re.search(r'^LC\d+\.ap = ', text, re.M), text
    # A slow slew rate on one pin, set by hand (bit 0 of its pad on AE):
    # the project lists the fast ones.
    pof = t.fit(SMALL % ('epm7032aeplcc44', ''), 'flipped')
    opts = t.options(pof)
    assert opts['pin 25 slew'] == 'fast' and opts['jtag'] == 'on', opts
    assert opts['user-code'] == '0xFFFFFFFF' and opts['pin 25 power'] == 'standard', opts
    mixed = pof.with_name('flipped-slew.pof')
    mixed.write_bytes(flip_pad_bit(t, pof, pof.read_bytes(), 25))
    assert t.options(mixed)['pin 25 slew'] == 'slow', t.options(mixed)
    dest, manifest = t.project(mixed, 'flipped slew')
    assert manifest['validation'].startswith('PASS') and manifest['not carried'] == [], manifest
    assert 'PROPERTY ALTERA {output_fast = P26 P24};' in (dest / 'recovered.pld').read_text()
    # A user code, set by hand: bit 31 of the AE code is the last bit of
    # the stream. The project carries it (PROPERTY ALTERA usercode).
    coded = pof.with_name('coded.pof')
    coded.write_bytes(set_bit(pof.read_bytes(), len(bit_stream(pof.read_bytes())) - 1, 0))
    assert t.options(coded)['user-code'] == '0x7FFFFFFF', t.options(coded)
    dest, manifest = t.project(coded, 'coded')
    assert manifest['validation'].startswith('PASS') and manifest['not carried'] == [], manifest
    assert 'PROPERTY ALTERA {usercode = 7FFFFFFF};' in (dest / 'recovered.pld').read_text()
    # The 16-bit S user code, as max7fit writes it.
    pof = t.fit(SMALL % ('epm7032splcc44', 'PROPERTY ALTERA {usercode = 1234};'), 'usercode')
    assert t.options(pof)['user-code'] == '0x1234', t.options(pof)
    dest, manifest = t.project(pof, 'usercode')
    assert manifest['validation'].startswith('PASS') and manifest['not carried'] == [], manifest
    assert 'PROPERTY ALTERA {usercode = 1234};' in (dest / 'recovered.pld').read_text()
    # No CUPL entry: max7fit -p fits a PLA of another entry for the
    # EPM7512AE, which a CUPL project cannot name. The project is a
    # Quartus II project (tests/jedsim_project_quartus.py), and a CUPL
    # project is refused.
    free = re.sub(r'pin \d+ =', 'pin =', SMALL)
    pof = t.fit(free % ('epm7128aetqfp144', ''), 'big')
    t.run('max7fit', [pof.with_suffix('.pla').name, '-p', 'EPM7512AETC144', '-o', 'big.pof'], pof.parent)
    dest = root / 'refused'
    big = pof.with_name('big.pof')
    out = t.run('jedsim', ['-u', t.library, '--format=cupl', '--project', dest, big], root, code=2)
    assert 'epm7512aetqfp144 has no CUPL device entry' in out.stderr, out.stderr
    assert not dest.exists() and not list(root.glob('*.tmp.*'))
    t.run('jedsim', ['-u', t.library, '--project', dest, big], root)
    assert json.loads((dest / 'project.json').read_text())['toolchain'] == 'quartus'
    print(f'{checks} checks passed')


def set_bit(data, index, value=1):
    """data, a POF, with bit index of its programming stream set to value and the CRC renewed."""
    data = bytearray(data)
    offset, crc_at = 12, None
    while offset + 6 <= len(data):
        tag = int.from_bytes(data[offset:offset + 2], 'little')
        count = int.from_bytes(data[offset + 2:offset + 6], 'little')
        payload = offset + 6
        if tag == 17:
            data[payload + 12 + index // 8] &= ~(1 << (index % 8)) & 0xff
            data[payload + 12 + index // 8] |= value << (index % 8)
        if tag == 8:
            crc_at = payload
        offset = payload + count
    crc = 0xffff
    for byte in data[:crc_at]:
        for k in range(8):
            feedback = (crc & 1) ^ ((byte >> k) & 1)
            crc >>= 1
            if feedback:
                crc ^= 0x8408
    data[crc_at:crc_at + 2] = (crc ^ 0xffff).to_bytes(2, 'little')
    return bytes(data)


def power_up_high(t, pof, data):
    """data with the power-up bit (bit 13 of the 14 settings bits of an
    AE cell, after 32 cells of 440 term bits) of the register cleared."""
    probe = pof.with_name('probe.pof')
    for cell in range(32):
        probe.write_bytes(set_bit(data, 32 * 440 + 14 * cell + 13, 0))
        out = t.run('jedsim', ['-u', t.library, '--equations', '--json', probe], pof.parent).stdout
        if any(s.get('initial') == 1 for s in json.loads(out)['signals']):
            return probe.read_bytes()
    raise AssertionError('no register cell found')


def flip_pad_bit(t, pof, data, pin):
    """The EPM7032AE map with the slow slew bit (bit 0) of pin's pad set.

    The pads of 7 bits come before the 36 device bits at the end of the
    stream; the pad of pin is found by trying each in turn."""
    total = len(bit_stream(data))
    probe = pof.with_name('probe.pof')
    for slot in range(1, 64):
        probe.write_bytes(set_bit(data, total - 36 - 7 * slot))
        if t.options(probe).get(f'pin {pin} slew') == 'slow':
            return probe.read_bytes()
    raise AssertionError('no pad found for pin %d' % pin)


def bit_stream(data):
    offset = 12
    while offset + 6 <= len(data):
        tag = int.from_bytes(data[offset:offset + 2], 'little')
        count = int.from_bytes(data[offset + 2:offset + 6], 'little')
        if tag == 17:
            return range(int.from_bytes(data[offset + 12:offset + 16], 'little'))
        offset += 6 + count
    raise AssertionError('no programming stream')


if __name__ == '__main__':
    if not (Path(sys.argv[1]) / ('max7fit' + ('.exe' if os.name == 'nt' else ''))).is_file():
        print('max7fit was not built')
        sys.exit(77)
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(sys.argv[1]).resolve(), Path(tmp))
