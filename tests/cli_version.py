# SPDX-License-Identifier: BSD-2-Clause
"""--version, --help, bare invocation and SOURCE_DATE_EPOCH."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
suffix = '.exe' if os.name == 'nt' else ''
library = bindir.parent / 'share/fusecraft/fusecraft.dl'
env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
env.pop('SOURCE_DATE_EPOCH', None)


def run(tool, *args, cwd=None, extra=None):
    e = dict(env, **(extra or {}))
    return subprocess.run([str(bindir / (tool + suffix)), *map(str, args)],
                          cwd=cwd, env=e, capture_output=True, text=True,
                          timeout=30, stdin=subprocess.DEVNULL)


tools = ['cupl', 'csim', 'cbld', 'backpin', 'jedinspect', 'jededit', 'jedcompare',
         'jedsim', 'jed2atf', 'jed2svf', 'fit1502', 'fit1504', 'fit1508', 'xc95fit', 'max7fit']
for tool in tools:
    for flag in ('--version', '-V'):
        result = run(tool, flag)
        assert result.returncode == 0, (tool, flag, result.stdout + result.stderr)
        words = result.stdout.split()
        assert words[:1] == ['FuseCraft'] and words[-1:] == [tool], (tool, flag, result.stdout)

for tool in ('cupl', 'csim', 'cbld', 'backpin', 'jedinspect', 'jededit', 'jedcompare',
             'jedsim', 'jed2atf', 'jed2svf'):
    result = run(tool, '--help')
    assert result.returncode == 0, (tool, result.stdout + result.stderr)
    assert 'sage' in result.stdout, (tool, result.stdout)
    # nothing to do is a usage error
    assert run(tool).returncode != 0, tool

with tempfile.TemporaryDirectory(prefix='cli-sde-') as tmp:
    root = Path(tmp)
    (root / 'rnd.pld').write_text(
        'Name rnd;\nDevice g16v8;\nPin 2 = a;\nPin 3 = b;\nPin 19 = y;\ny = a & b;\n')
    (root / 'rnd.si').write_text('ORDER: a, b, y;\nVECTORS:\n00 L\n11 H\n')
    outputs = {}
    for zone in ('UTC', 'Asia/Tokyo'):
        result = run('cupl', '-jlxas', 'rnd.pld', cwd=root,
                     extra={'SOURCE_DATE_EPOCH': '1700000000', 'TZ': zone})
        assert result.returncode == 0, result.stdout + result.stderr
        outputs[zone] = {ext: (root / ('rnd' + ext)).read_bytes()
                         for ext in ('.jed', '.lst', '.doc', '.so')}
    assert outputs['UTC'] == outputs['Asia/Tokyo']
    for ext, data in outputs['UTC'].items():
        assert b'Nov 14 22:13:20 2023' in data, ext
    result = run('cupl', '-j', 'rnd.pld', cwd=root, extra={'SOURCE_DATE_EPOCH': '12x'})
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'SOURCE_DATE_EPOCH' in result.stderr, result.stderr
    assert b'2023' not in (root / 'rnd.jed').read_bytes()
