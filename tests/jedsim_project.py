# SPDX-License-Identifier: BSD-2-Clause
"""jedsim --project: editable projects that rebuild and validate.

ATF150x maps become CUPL projects, fitted by the integrated fitter and
proved equal to the original by validate.py (jedsim --validate), device
options included. XC9500 maps become Xilinx ISE projects; their fit
needs ISE (LinCUPL-private tests/jedsim/ise_roundtrip.py), so here only
the sources and the refusal of validate.py without ISE are checked.
A CoolRunner-II map, which is decoded only, is refused.
"""
from jedsim_equations import Runner
import jedsim_cr2
import gzip
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

TESTS = Path(__file__).resolve().parent
OPTIONS_BLOCK = '\n/* Device options read from the fuse map */\n'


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
    r = Runner(bindir, bindir.parent / 'share/fusecraft/fusecraft.dl', root)
    for family, package, jed in fitted(r):
        dest = root / ('read back ' + family + package)
        args = ['--equations', '--pld', '--no-names', '--project', dest, jed]
        assert not r.run('jedsim', args, root).stdout
        manifest = json.loads((dest / 'project.json').read_text())
        assert manifest['device'] == 'f' + family + package
        assert manifest['family'] == 'atf150x' and manifest['not carried'] == [], manifest
        source = dest / manifest['source']
        text = source.read_text()
        assert text[:text.index(OPTIONS_BLOCK)] == r.run('jedsim', args[:3] + [jed], root).stdout.replace(
            'Name     d;', 'Name     recovered;')
        assert (dest / 'original.jed').read_bytes() == jed.read_bytes()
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
    options(r, root)
    refusals(r, root)
    ise(r, root, jed)


DESIGN = """
pin 4 = a; pin 5 = b; pin 6 = c; pin 24 = y; pin 25 = z; pin 43 = clk; pin 26 = q;
y = a $ b $ c;
z = (a # b) & (b # c);
q.d = a & !q; q.ck = clk;
"""


def same_file(a, b):
    return os.path.normcase(os.path.realpath(a)) == os.path.normcase(os.path.realpath(b))


def validated(r, root, jed, label, code=0):
    """jedsim --project --validate; the manifest it leaves."""
    dest = root / ('validated ' + label)
    out = r.run('jedsim', ['-u', r.library, '--project', dest, '--validate', jed], root, code=code)
    manifest = json.loads((dest / 'project.json').read_text())
    assert out.stdout.strip() == manifest['validation'], (out.stdout, manifest['validation'])
    return dest, manifest


def options(r, root):
    """Device options decode, carry over into the .pld and validate."""
    jed = r.compile('f1502plcc44', DESIGN, 'plain')
    listing = r.run('jedsim', ['-u', r.library, '--options', jed], root).stdout.splitlines()
    # The tests fit in the extended mode: no pin keeper, fast outputs.
    assert listing[:7] == ['security off', 'jtag off', 'pin-keep off', 'power-reset off',
                           'input-transition-detection gck0,gck1,gck2', 'power-down off',
                           'user-code 0xFFFF'], listing
    assert {line.split()[1] for line in listing[7:]} == {'24', '25', '26'}, listing
    dest, manifest = validated(r, root, jed, 'plain')
    assert manifest['validation'].startswith('PASS: recovered.jed is equivalent to original.jed'), manifest
    assert manifest['steps'] == [['cupl', '{library}', '-jxm1', 'recovered.pld']]
    # The library as an absolute path (on Windows with forward slashes and
    # perhaps another spelling of the same file): validate.py runs in dest.
    assert os.path.isabs(manifest['library']) and same_file(manifest['library'], r.library), manifest
    assert (dest / 'validate.py').exists()
    # A library named relative to the directory jedsim runs in, too.
    out = root / 'relative library'
    r.run('jedsim', ['-u', 'fusecraft/fusecraft.dl', '--project', out, jed], r.library.parent.parent)
    library = json.loads((out / 'project.json').read_text())['library']
    assert os.path.isabs(library) and same_file(library, r.library), library
    # Run again by hand: the script rebuilds and records the same result.
    p = subprocess.run([sys.executable, dest / 'validate.py', '--tools', r.bindir], env=r.env,
                       capture_output=True, text=True)
    assert p.returncode == 0 and p.stdout.startswith('PASS'), p.stdout + p.stderr
    variants = [
        ('f1502plcc44', 'PROPERTY ATMEL {security = on};', 'security on'),
        ('f1502plcc44', 'PROPERTY ATMEL {power_reset = on};', 'power-reset on'),
        ('f1502plcc44', 'PROPERTY ATMEL {output_fast = off};', 'pin 24 slew slow'),
        ('f1502plcc44', 'PROPERTY ATMEL {mc_power = y, q};', 'pin 26 power low'),
        ('f1502plcc44', 'PROPERTY ATMEL {open_collector = z, q};\nz.oe = c;', 'pin 25 open-drain on'),
        # The extended mode reads no GCK_ITD property: fit in the legacy mode.
        ('f1502plcc44', 'PROPERTY ATMEL {GCK_ITD = GCK1};', 'input-transition-detection gck1'),
        ('f1502ispplcc44', 'PROPERTY ATMEL {TDI_pullup = on};\nPROPERTY ATMEL {TMS_pullup = on};',
         'tms-pullup on'),
    ]
    for n, (device, extra, expect) in enumerate(variants):
        r.env['FUSECRAFT_FIT150X_MODE'] = 'legacy' if 'GCK_ITD' in extra else 'extended'
        jed = r.compile(device, DESIGN + extra + '\n', f'option{n}')
        r.env['FUSECRAFT_FIT150X_MODE'] = 'extended'
        assert expect in r.run('jedsim', ['--options', jed], root).stdout.splitlines(), (extra, expect)
        dest, manifest = validated(r, root, jed, f'option{n}')
        assert manifest['validation'].startswith('PASS'), (extra, manifest['validation'])
        assert manifest['not carried'] == [], manifest
    assert json.loads((dest / 'project.json').read_text())['device'] == 'f1502ispplcc44'
    # A legacy-mode fit (pin keeper on, slow outputs) refits as such: the
    # project runs the fitter in the legacy mode whatever the caller set.
    r.env['FUSECRAFT_FIT150X_MODE'] = 'legacy'
    jed = r.compile('f1502plcc44', DESIGN, 'legacy')
    r.env['FUSECRAFT_FIT150X_MODE'] = 'extended'
    listing = r.run('jedsim', ['--options', jed], root).stdout.splitlines()
    assert 'pin-keep on' in listing and 'pin 24 slew slow' in listing, listing
    dest, manifest = validated(r, root, jed, 'legacy')
    assert manifest['environment'] == {'FUSECRAFT_FIT150X_MODE': 'legacy'}, manifest
    assert manifest['validation'].startswith('PASS'), manifest['validation']
    # A user code that cupl cannot set: the project says so and the check fails.
    jed = r.compile('f1502plcc44', DESIGN, 'ues')
    ues = re.search(r'NOTE\s+UES bits\*\s*L(\d+)', jed.read_text()).group(1)
    r.run('jededit', ['--clear', ues, '--in-place', jed], root)
    dest, manifest = validated(r, root, jed, 'ues', code=1)
    assert manifest['not carried'] == ['user-code'], manifest
    assert manifest['validation'].startswith('FAIL: recovered.jed is equivalent'), manifest
    assert 'user-code 0x7FFF became 0xFFFF (the project cannot set it)' in manifest['validation']


def refusals(r, root):
    """No project for a family without a target (a CoolRunner-II map,
    decoded only); nothing is left behind."""
    previous = os.getcwd()
    os.chdir(root)
    try:
        name, _ = next(jedsim_cr2.images())
    finally:
        os.chdir(previous)
    dest = root / 'no target'
    out = r.run('jedsim', ['-u', r.library, '--project', dest, root / 'cr.jed'], root, code=2)
    assert 'no project target for xc2c' in out.stderr and 'profile=portable' in out.stderr, out.stderr
    assert not dest.exists() and not list(root.glob('*.tmp.*'))
    jed = r.compile('g22v10', 'pin 1 = clk; pin 2 = a; pin 23 = q;\nq.d = a;\n', 'gal')
    r.run('jedsim', ['-u', r.library, '--validate', jed], root, code=2)
    r.run('jedsim', ['-u', r.library, '--options', '--equations', jed], root, code=2)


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
    # Without --equations or --format: VHDL. Slew rate, power mode and
    # the user code go into the UCF and the hprep6 command.
    xl = jed.with_name('oe-xc95144xltq100.jed')
    dest = root / 'auto ise'
    r.run('jedsim', ['--project', dest, xl], root)
    manifest = json.loads((dest / 'project.json').read_text())
    assert manifest['target'] == 'ise-vhdl' and manifest['family'] == 'xc9500xl', manifest
    assert manifest['options']['user-code'] == '0x74202020', manifest
    assert manifest['not carried'] == [], manifest
    assert manifest['steps'][-1] == ['hprep6', '-i', 'recovered.vm6', '-n', 't   '], manifest
    assert 'hprep6 -i recovered.vm6 -n "t   "\n' in (dest / 'build.sh').read_text()
    ucf = (dest / 'recovered.ucf').read_text()
    for key, value in manifest['options'].items():
        pin = re.fullmatch(r'pin (\d+) (slew|power)', key)
        if pin:
            word = {'slew': 'SLEW', 'power': 'PWR_MODE'}[pin.group(2)]
            level = {'fast': 'FAST', 'slow': 'SLOW', 'standard': 'STD', 'low': 'LOW'}[value]
            assert f'NET "P{pin.group(1)}" {word} = {level};' in ucf, (key, ucf)
    # validate.py without ISE: not run, and project.json says why.
    env = dict(r.env, PATH='')
    p = subprocess.run([sys.executable, dest / 'validate.py'], env=env, capture_output=True, text=True)
    assert p.returncode == 3 and p.stdout.startswith('NOT RUN: xst not found (Xilinx ISE)'), p.stdout
    assert json.loads((dest / 'project.json').read_text())['validation'] == p.stdout.strip()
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
