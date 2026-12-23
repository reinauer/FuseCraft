#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The XC9500XL and XC9500 fuse maps xc95fit writes.

1. Hand-made configurations (tests/xc95fit/*.cfg: combinational logic and
   the XOR term, D and T registers, global and product term clocks, clock
   enable, set and reset, export chains up, down and around the block,
   output enables) are written as JEDEC files. Each file must have valid
   checksums, and jedsim must give the outputs the "#! step" lines of the
   configuration expect. The configuration read back from the file must
   write the same fuses again.
2. The fuse maps of tests/xc95xl, made by the Xilinx fitter, are read into
   configurations and written again; the result must have the same fuses
   and decode to the same equations. The same for tests/xc9500.
3. cupl starts xc95fit for an XC9500XL device, which writes the fuse map
   of the design; jedsim steps it as the design says.
4. Configuration errors are reported with file and line.

Usage: xc95fit_jedec.py <bindir>
"""
import gzip
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent
CONFIGS = ROOT / 'xc95fit'
FIXTURES = ROOT / 'xc95xl'
FIXTURES5 = ROOT / 'xc9500'


def parse_fuses(text):
    count = int(re.search(r'QF(\d+)', text).group(1))
    fuses = [None] * count
    for m in re.finditer(r'L(\d+)\s+([01\s]+)\*', text):
        position = int(m.group(1))
        for ch in m.group(2):
            if ch in '01':
                fuses[position] = int(ch)
                position += 1
    assert None not in fuses, 'fuses without a state'
    return fuses


def steps_of(config):
    """'#! step P11=1 P12=0 => P24=1 P25=Z' lines: (inputs, expected)."""
    steps = []
    for line in config.read_text().splitlines():
        m = re.match(r'#!\s*step\s+(.*?)\s*=>\s*(.*)$', line)
        if m:
            steps.append((m.group(1).split(), dict(i.split('=') for i in m.group(2).split())))
    return steps


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    env = dict(os.environ, LIBCUPL=str(bindir.parent / 'share/fusecraft/fusecraft.dl'))
    checks = 0

    def run(tool, args, cwd, stdin=None, expected=0):
        nonlocal checks
        checks += 1
        p = subprocess.run([str(bindir / (tool + suffix)), *args], cwd=cwd, env=env,
                           input=stdin, capture_output=True, text=True, timeout=300)
        text = p.stdout + p.stderr
        assert expected is None or p.returncode == expected, (tool, args, p.returncode, text[-3000:])
        return text

    def fuses(path):
        return parse_fuses(path.read_bytes().decode('latin-1'))

    with tempfile.TemporaryDirectory(prefix='xc95fit ') as temp:
        root = Path(temp)

        configs = sorted(CONFIGS.glob('*.cfg'))
        assert len(configs) >= 4, configs
        for config in configs:
            name = config.stem
            jed = root / f'{name}.jed'
            run('xc95fit', ['-config', str(config), '-o', jed.name], root)
            text = jed.read_bytes().decode('latin-1')
            part = re.search(r'^device (\S+)', config.read_text(), re.M).group(1)
            count = {'xc95144xl-10-tq100': 93312, 'xc9572-15-pc84': 41472}[part]
            assert text.startswith('xc95fit ') and f'\x02QF{count}*' in text, text[:200]
            assert f'N DEVICE {part.upper()}*' in text, text[:300]
            info = run('jedinspect', [jed.name], root)
            assert 'Fuse checksum' in info and info.count('(verified)') == 2, info
            script, expect = [], []
            for inputs, outputs in steps_of(config):
                script += ['set ' + ' '.join(inputs), 'step']
                expect.append(outputs)
            assert expect, name
            out = run('jedsim', ['--no-names', jed.name], root, '\n'.join(script) + '\n')
            lines = [dict(item.split('=', 1) for item in m.group(1).split() if '=' in item)
                     for m in re.finditer(r'^#\d+\s+in:.*\| out:(.*)$', out, re.M)]
            assert len(lines) == len(expect), (name, out[-2000:])
            for i, (want, got) in enumerate(zip(expect, lines)):
                for pin, level in want.items():
                    level = {'0': 'L', '1': 'H'}.get(level, level)
                    assert got.get(pin) == level, (name, i + 1, pin, level, got.get(pin), got)
            dump = root / f'{name}.dump'
            run('xc95fit', ['-dump', jed.name, '-o', dump.name], root)
            again = root / f'{name}.again.jed'
            run('xc95fit', ['-config', dump.name, '-o', again.name], root)
            assert fuses(again) == fuses(jed), name
            print(f'{name}: {len(expect)} steps', flush=True)

        fixtures = sorted(FIXTURES.glob('*.jed.gz'))
        assert len(fixtures) >= 25, fixtures
        fixtures5 = sorted(FIXTURES5.glob('*.jed.gz'))
        assert len(fixtures5) >= 30, fixtures5
        fixtures += fixtures5
        for path in fixtures:
            name = path.name[:-len('.jed.gz')]
            original = root / f'{name}.jed'
            original.write_bytes(gzip.decompress(path.read_bytes()))
            config = root / f'{name}.cfg'
            run('xc95fit', ['-dump', original.name, '-o', config.name], root)
            written = root / f'{name}.xc95fit.jed'
            run('xc95fit', ['-config', config.name, '-o', written.name], root)
            a, b = fuses(original), fuses(written)
            assert len(a) == len(b), name
            changed = [i for i in range(len(a)) if a[i] != b[i]]
            assert not changed, (name, changed[:20])
            left = run('jedsim', ['--equations', '--no-names', original.name], root)
            right = run('jedsim', ['--equations', '--no-names', written.name], root)
            assert left == right, name
            print(f'{name}: written again fuse by fuse', flush=True)

        # cupl starts xc95fit, which fits the design
        work = root / 'cupl'
        work.mkdir()
        (work / 'test.pld').write_text(
            'Name test; Device xc95144xltq100;\n'
            'pin 22 = clk; pin 24 = q; pin [11, 12] = [a, b];\n'
            'q.d = a $ b; q.ck = clk;\n')
        out = run('cupl', ['-jbam1', 'test.pld'], work, expected=None)
        assert 'test.jed written' in out, out[-2000:]
        out = run('jedsim', ['-e', 'set a=1 b=0 clk=0; step; clock clk; set b=1; clock clk', 'test.jed'],
                  work)
        levels = re.findall(r'\| out: q=([HL])', out)
        assert levels == ['L', 'H', 'L'], out

        # errors in a configuration
        bad = root / 'bad.cfg'
        for text, message in [
                ('fb 1 enable\n', "bad.cfg:1: 'device' must come first"),
                ('device xc95144xl-10-tq100\npt FB1_1 0 pad:FB9_1\n', 'bad.cfg:2: bad literal'),
                ('device xc95144xl-10-tq100\nmc FB1_1 clk=foe0\n', "bad.cfg:2: 'clk' cannot be 'foe0'"),
                ('device xc95144xl-10-tq100\ninput 1 0 pad FB1_1\n', 'bad.cfg:2: block input 0 cannot select'),
                ('device xc9500\n', "unknown device 'xc9500'"),
                ('device xc9572-15-pc84\nglobal fclk1=gclk0\n', "bad.cfg:2: 'fclk1' cannot be 'gclk0'"),
                ('device xc9536-5-pc44\npt FB1_1 0 fbk:FB1_2\n', 'no free input that can select fbk FB1_2'),
                ('device xc9572-15-pc84\nuim 2 0 FB9_1\n', 'bad.cfg:2:')]:
            bad.write_text(text)
            out = run('xc95fit', ['-config', bad.name, '-o', 'bad.jed'], root, expected=2)
            assert message in out, (text, out)
    print(f'xc95fit_jedec: {checks} checks passed')


if __name__ == '__main__':
    main()
