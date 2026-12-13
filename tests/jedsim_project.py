# SPDX-License-Identifier: BSD-2-Clause
"""Fit and compare native CUPL projects using the integrated fitter."""
from jedsim_equations import Runner
import json
from pathlib import Path
import sys
import tempfile


def fitted(runner):
    packages = {'1502': ['plcc44', 'tqfp44'],
                '1504': ['plcc44', 'plcc68', 'plcc84', 'qfp100', 'tqfp100', 'tqfp44'],
                '1508': ['plcc84', 'qfp100', 'pqfp160', 'tqfp100']}
    for family, variants in packages.items():
        for package in variants:
            part = 'f' + family + package
            jed = runner.compile(part, """
pin = a; pin = b; pin = c; pin = y; pin = z;
y = a $ b $ c;
z = (a # b) & (b # c) & (a # c);
""", part)
            assert jed, part
            yield family, package, jed


def main(bindir, root):
    r = Runner(bindir, bindir.parent / 'share/lincupl/lincupl.dl', root)
    for family, package, jed in fitted(r):
        dest = root / ('read back ' + family + package)
        args = ['--equations', '--pld', '--no-names', '--project', dest, jed]
        assert not r.run('jedsim', args, root).stdout
        manifest = json.loads((dest / 'project.json').read_text())
        assert manifest['device'] == 'f' + family + package
        source = dest / manifest['source']
        assert source.read_text() == r.run('jedsim', args[:3] + [jed], root).stdout.replace(
            'Name     d;', 'Name     recovered;')
        assert not r.run('jedsim', args, root, code=2).stdout
        r.run('cupl', ['-jxm1', '-u', r.library, source.name], dest)
        r.run('jedcompare', ['-u', r.library, jed, source.with_suffix('.jed')], dest)
    dest = root / 'blocked'
    dest.mkdir()
    args = ['--equations', '--pld', '--project', dest, jed]
    r.run('jedsim', args, root, code=2)
    assert not list(dest.iterdir())
    dest.rmdir()
    r.run('jedsim', [*args, '--profile=portable'], root, code=2)
    r.run('jedsim', [*args, '--pins', 'missing.pins'], root, code=2)
    assert not dest.exists() and not list(root.glob('*.tmp.*'))


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(sys.argv[1]).resolve(), Path(tmp))
