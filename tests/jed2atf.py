#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, FuseCraft team
"""Convert MAX 7000 images into ATF150x fuse maps and prove them equivalent."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import jedsim_max7000 as m


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    if not library.is_file():
        print('SKIP: device library is required')
        return 77
    checks = 0
    with tempfile.TemporaryDirectory(prefix='jed2atf ') as temp:
        root = Path(temp)
        env = dict(os.environ, LIBCUPL=str(library), FUSECRAFT_SHARE=str(library.parent))
        env.pop('FUSECRAFT_FITTERS', None)

        def run(tool, *args, code=0):
            nonlocal checks
            result = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)], cwd=root,
                                    env=env, capture_output=True, text=True, timeout=120)
            text = result.stdout + result.stderr
            assert result.returncode == code, (tool, args, result.returncode, text)
            checks += 1
            return text

        def image(name, die, pkg, bits):
            path = root / f'{name}.pof'
            path.write_bytes(m.pof(die, pkg, bits))
            return path

        def convert(pof, *args, jtag=None, ignore=()):
            out = pof.with_suffix('.atf.jed')
            text = run('jed2atf', *args, pof)
            assert out.is_file() and 'equivalent from power-up' in text, text
            if jtag is not None:
                assert f'JTAG {jtag}' in text, text
            if '-o' in args:
                out = Path(args[args.index('-o') + 1])
            assert 'Equivalent from power-up' in run('jedcompare', '--registers', *ignore, pof, out)
            return out, text

        # Products, sums and inversion in every package of the S and AE parts
        for die, pkg, target in [('7032S', 'LC44', 'f1502plcc44'), ('7032S', 'TC44', 'f1502tqfp44'),
                                 ('7032AE', 'LC44', 'f1502plcc44'),
                                 ('7064S', 'LC44', 'f1504plcc44'), ('7064S', 'LC84', 'f1504plcc84'),
                                 ('7064S', 'TC100', 'f1504tqfp100'),
                                 ('7064AE', 'TC44', 'f1504tqfp44'),
                                 ('7128S', 'LC84', 'f1508plcc84'),
                                 ('7128S', 'QC100', 'f1508qfp100'),
                                 ('7128S', 'QC160', 'f1508pqfp160'),
                                 ('7128AE', 'TC100', 'f1508tqfp100')]:
            for kind, bits in (('array', m.design(die, pkg)), ('lab', m.last_lab(die, pkg)[0]),
                               ('direct', m.single_product(die, pkg)[0])):
                pof = image(f'{die}{pkg}{kind}', die, pkg, bits)
                out, text = convert(pof)
                version = 'ASV' if die.endswith('AE') else 'AS'
                assert f'({target[:5].replace("f", "ATF")}{version})' in text, text
                device = text.split(' -> ')[1].split()[0]
                assert device.replace('isp', '') == target, (device, target)

        # A register, and the JTAG port kept
        bits, _ = m.registered()
        pof = image('registered', '7032S', 'LC44', bits)
        out, text = convert(pof, '--keep', root / 'kept', jtag='on')
        design = (root / 'kept/design.pld').read_text()
        assert 'Device   f1502ispplcc44;' in design, design
        assert 'P41.d = ' in design and 'P41.ck = P43;' in design, design
        assert 'macrocells as in the input' in text, text
        out, text = convert(pof, '--place', 'free', '--keep', root / 'free')
        assert 'chosen by the fitter' in text, text
        for mode, bits, _ in m.modes():
            convert(image(f'mode{mode:x}', '7032S', 'LC44', bits))

        # The options reach the fitter.
        run('jed2atf', '--keep', root / 'options', '--keeper', 'off', '--slew', 'slow',
            '--power-reset', 'off', '--security', 'on', '--cascade', 'off', '-o',
            root / 'options.jed', pof)
        design = (root / 'options/design.pld').read_text()
        for option in ('pin_keep = off', 'output_fast = off', 'power_reset = off', 'security = on',
                       'cascade_logic = off', 'tdi_pullup = on'):
            assert option in design, (option, design)
        report = (root / 'options/design.fit').read_text()
        assert 'Security_mode = ON' in report and 'Pin_keep_mode = OFF' in report, report

        # This design reads pins 71 and 77; 71 is TDO of the PLCC84.
        pof = image('jtagpins', '7128S', 'LC84', m.design('7128S', 'LC84'))
        convert(pof, jtag='off')
        text = run('jed2atf', '--jtag', 'on', '-o', root / 'jtag.jed', pof, code=1)
        assert 'JTAG port' in text and not (root / 'jtag.jed').exists(), text

        # A pin the image drives low only because it is unused
        bits = m.design('7032S', 'LC44')
        pos = len(bits) - 33 - 6 * (32 - 1 - 10)
        bits[pos:pos + 6] = '111111'
        pof = image('tied', '7032S', 'LC44', bits)
        out, text = convert(pof, ignore=('-i', '16'))
        assert 'left undriven (driven low by the input only as unused pins): 16' in text, text
        text = run('jedcompare', '--registers', pof, out, code=1)
        assert 'Not equivalent: P16 differs' in text, text
        out, text = convert(pof, '--unused', 'ground', '-o', root / 'ground.jed')

        # Refused: other dies, the 2.5 V parts, unknown cell modes
        for die, pkg, message in [('7256S', 'QC208', 'no ATF150x counterpart'),
                                  ('7160S', 'LC84', 'no ATF150x counterpart'),
                                  ('7064B', 'TC100', '2.5 V'),
                                  ('7128AE', 'TC144', 'no package')]:
            pof = image(f'refused{die}{pkg}', die, pkg, m.design(die, pkg))
            text = run('jed2atf', pof, code=1)
            assert message in text and not pof.with_suffix('.atf.jed').exists(), text
        bits = m.design('7032S', 'LC44')
        cfg = 440 * 32
        bits[cfg:cfg + 13] = f'{0x14bf ^ 0x80:013b}'[::-1]
        pof = image('badmode', '7032S', 'LC44', bits)
        text = run('jed2atf', pof, code=1)
        assert 'mode' in text and not pof.with_suffix('.atf.jed').exists(), text
        pof = image('b', '7064B', 'TC100', m.design('7064B', 'TC100'))
        out, text = convert(pof, '--tech', 'ATF1504ASV')
        assert '(ATF1504ASV)' in text, text
        run('jed2atf', '--tech', 'ATF1508AS', pof, code=1)
        run('jed2atf', '--place', 'nowhere', pof, code=2)
        run('jed2atf', code=2)

    print(f'PASS: {checks} jed2atf checks')
    return 0


if __name__ == '__main__':
    sys.exit(main())
