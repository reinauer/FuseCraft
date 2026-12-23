# SPDX-License-Identifier: BSD-2-Clause
"""Check source recovery through both installed commands on the same images."""
import os
import re
from pathlib import Path
import subprocess
import sys
import tempfile

import jedsim_isplsi
import jedsim_xepld
import jedsim_cr2
import jedsim_flash370
import jedsim_ultra37k
import jedsim_max5000
import jedsim_max9000
import jedsim_max7000
import jedsim_max5lab


def run(tool, *args, expected=0):
    exe = binaries / (tool + ('.exe' if os.name == 'nt' else ''))
    p = subprocess.run([exe, *args], capture_output=True, timeout=45)
    assert p.returncode == expected, (args, p.stderr[-500:], p.stdout[-500:])
    return p.stdout


def check(part, image, pins, exhaustive, registered, refusal=None):
    """refusal: why the portable PLUSASM export refuses the image."""
    opts = ['--equations', '--labels']
    formats = run('jedsim', '--formats', image).decode().splitlines()
    supported = [line.split('\t')[0] for line in formats if '\tyes' in line]
    assert {'graph-json', 'verilog', 'vhdl', 'cupl --profile=portable'} <= set(supported), part
    if image.startswith('max.') or refusal:
        assert any(row.startswith('plusasm --profile=portable\tno\t') and
                   (refusal or 'tristate') in row for row in formats), formats
        run('jedsim', *opts, '--format=plusasm', '--profile=portable', image, expected=2)
    else:
        assert 'plusasm --profile=portable' in supported
    for entry in supported:
        if not exhaustive and entry not in ('graph-json', 'cupl --profile=portable', 'plusasm --profile=portable'):
            continue
        args = ['--format=' + entry.split()[0], *entry.split()[1:], image]
        source = run('jedsim', *opts, *args)
        assert source and source == run('jed2pld', '-s', '-o', '-', *args), (part, entry)
        if entry == 'plusasm --profile=portable':
            assert b'CHIP RECOVER XEPLD' in source
            if image in ('xe.jed', 'm7.pof', 'lab.pof') and not registered:
                assert b'OUTPUTPIN ' in source and b' := ' not in source
            else:
                assert b' := ' in source and b'.CLKF = ' in source
        if entry == 'cupl --profile=portable':
            pairs = re.findall(rb'^Pin (\d+) = [^;]+;(?:  /\* package P(\d+) \*/)?', source, re.M)
            assert {int(orig or pin) for pin, orig in pairs} == set(pins), (part, pairs)
            assert len({pin for pin, _ in pairs}) == len(pairs)
            assert all(1 <= int(pin) <= 200 and (not orig or int(orig) > 200)
                       for pin, orig in pairs)
            Path('result.pld').write_bytes(source)
            run('cupl', '-a', '-u', binaries.parent / 'share/fusecraft/fusecraft.dl', 'result.pld')
    if exhaustive and image == 'm7.pof':
        # A MAX 7000 part with a CUPL entry: max7fit fits the native .pld.
        source = run('jed2pld', '-s', '-o', '-', '--format=cupl', image)
        assert source == run('jedsim', '--equations', '--pld', image), part
        Path('native.pld').write_bytes(source)
        run('cupl', '-j', '-u', binaries.parent / 'share/fusecraft/fusecraft.dl', 'native.pld')
        run('jedcompare', '--sequential', image, 'native.pof')
    elif exhaustive:
        run('jed2pld', '-s', '-o', '-', '--format=cupl', image, expected=2)
        run('jed2pld', '-s', '-o', '-', '--format=galette', image, expected=2)


def matrix():
    for module, file in [(jedsim_max9000, 'm9.pof'), (jedsim_max7000, 'm7.pof'),
                         (jedsim_max5lab, 'lab.pof'), (jedsim_xepld, 'xe.jed'), (jedsim_isplsi, 'lsi.jed'),
                         (jedsim_flash370, 'flash.jed'), (jedsim_ultra37k, 'ultra.jed'), (jedsim_cr2, 'cr.jed'),
                         (jedsim_max5000, 'max.jed'), (jedsim_max5000, 'max.pof')]:
        for i, (name, meta) in enumerate(module.images()):
            check(name, file, meta['pins'].values(), i == 0, meta.get('registered'),
                  meta.get('refusal') or ('tristate' if 'Z' in ''.join(meta['expect']) else None))


if __name__ == '__main__':
    binaries = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as d:
        prev = os.getcwd()
        try:
            os.chdir(d)
            matrix()
        finally:
            os.chdir(prev)
