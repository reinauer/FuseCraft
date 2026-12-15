# SPDX-License-Identifier: BSD-2-Clause
"""Fit and compare native CUPL projects using the integrated fitter."""
from jedsim_equations import Runner
import gzip
import json
from pathlib import Path
import re
import sys
import tempfile

TESTS = Path(__file__).resolve().parent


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
    ise(r, root, jed)


def ise(r, root, atf):
    """Xilinx ISE projects for XC9500 maps. The fit itself needs ISE."""
    cases = [('xc9500', 'fbk-xc95108pc84-localfbk', 'XC95108-15-PC84', '', 'P'),
             ('xc95xl', 'oe-xc95144xltq100', 'XC95144XL-10-TQ100', ' -terminate keeper', 'P'),
             ('xc95xl', 'oe-xc95144xltq100-float', 'XC95144XL-10-TQ100', ' -terminate float', 'P'),
             ('xc95xl', 'oe-xc95144xlcs144', 'XC95144XL-10-CS144', ' -terminate keeper', 'ball')]
    for family, name, part, terminate, loc in cases:
        jed = root / (name + '.jed')
        data = gzip.decompress((TESTS / family / (name + '.jed.gz')).read_bytes())
        jed.write_bytes(data)
        # The fixtures name the part with its speed grade in N DEVICE.
        assert ('N DEVICE ' + part).encode() in data, name
        ise_part = '-'.join(part.lower().split('-')[:2] + [part.split('-')[2]])
        for language, source in (('vhdl', 'recovered.vhd'), ('verilog', 'recovered.v')):
            dest = root / f'{name} {language}'
            args = ['--equations', f'--format={language}', '--profile=native', '--project', dest, jed]
            assert not r.run('jedsim', args, root).stdout
            manifest = json.loads((dest / 'project.json').read_text())
            assert manifest['part'] == ise_part and manifest['source'] == source, manifest
            model = r.run('jedsim', args[:3] + [jed], root).stdout
            assert (dest / source).read_text() == model
            assert (dest / 'recovered.prj').read_text() == f'{language} work "{source}"\n'
            assert f'-p {ise_part}\n' in (dest / 'recovered.xst').read_text()
            build = (dest / 'build.sh').read_text()
            assert f'cpldfit -p {ise_part} -keepio{terminate} recovered.ngd' in build, build
            ports = re.findall(r'^\s+(\w+) :' if language == 'vhdl' else
                               r'^\s+(?:input|output|inout) wire (\w+)', model, re.M)
            locks = re.findall(r'^NET "(\w+)" LOC = "(\w+)";$', (dest / 'recovered.ucf').read_text(), re.M)
            assert sorted(n for n, _ in locks) == sorted(ports), (locks, ports)
            for net, pin in locks:
                assert (pin == net) if loc == 'P' else re.fullmatch(r'[A-Z]+\d+', pin), (net, pin)
            r.run('jedsim', args, root, code=2)
    # The speed grade from -d replaces the one in the map.
    dest = root / 'speed'
    r.run('jedsim', ['-d', 'XC95144XL-5-TQ100', '--equations', '--format=vhdl', '--profile=native',
                     '--project', dest, jed.with_name('oe-xc95144xltq100.jed')], root)
    assert json.loads((dest / 'project.json').read_text())['part'] == 'xc95144xl-5-TQ100'
    # Without a speed grade, another family or the portable profile: no project.
    bare = root / 'bare.jed'
    bare.write_bytes(re.sub(rb'N DEVICE [^*]*\*', b'', jed.with_name('oe-xc95144xltq100.jed').read_bytes()))
    for target, extra in ((bare, []), (atf, []), (bare, ['--profile=portable'])):
        dest = root / 'refused'
        profile = [] if extra else ['--profile=native']
        out = r.run('jedsim', ['--equations', '--format=vhdl', *profile, *extra, '--project', dest,
                               target], root, code=2)
        assert not dest.exists() and not list(root.glob('*.tmp.*')), out


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(sys.argv[1]).resolve(), Path(tmp))
