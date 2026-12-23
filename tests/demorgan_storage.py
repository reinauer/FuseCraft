#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""-kb and -kd keep the function of registered outputs and of feedback.

An output built from its complement has its polarity inverted again.  On a
22V10, GAL18V10 or ATV750 the polarity is selected after the register, so
the register would hold the complement and come out of power-up, reset and
preset in the opposite state.  There the registered outputs keep their
polarity; combinational outputs, and registered outputs of devices that
select the polarity before the register (GAL16V8, GAL20V8, ATF1504), are
still built from the smaller form.  On the ATF1504 the fitter input has to
read an output that is built from its complement, pin or node, in the other
equations.  Every compile is proved equivalent to the plain one by
jedcompare, power-up and reset included.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

# device: (clock, inputs A B C, reset, set, Q0, Q1, N, W, clock and reset
# extensions, set and reset terms, polarity before the register)
DEVICES = {
    'g22v10': ('1', '2', '3', '4', '5', '6', '23', '22', '21', '20', False, True, False),
    'p22v10': ('1', '2', '3', '4', '5', '6', '23', '22', '21', '20', False, True, False),
    'g18v10': ('1', '2', '3', '4', '5', '6', '19', '18', '17', '16', False, True, False),
    'v750c': ('1', '2', '3', '4', '5', '6', '23', '22', '21', '20', True, True, False),
    'g16v8': ('1', '2', '3', '4', None, None, '19', '18', '17', '16', False, False, True),
    'g20v8': ('1', '2', '3', '4', None, None, '22', '21', '20', '19', False, False, True),
    'f1504plcc44': ('43', '4', '5', '6', '8', '9', '24', '25', '26', '27', True, True, True),
}


def design(device, clk, a, b, c, rst, set_, q0, q1, n, w, own_clock, controls, _):
    pins = [f'PIN {clk} = CLK;', f'PIN {a} = A;', f'PIN {b} = B;', f'PIN {c} = C;',
            f'PIN {q0} = Q0;', f'PIN {q1} = !Q1;', f'PIN {n} = N;', f'PIN {w} = W;']
    # Q1's complement and W's complement have fewer product terms; N reads
    # both registers back.
    body = ['Q0.d = A & B;', 'Q1.d = A # B # C;', 'N = !(Q0 $ Q1);', 'W = !A # !B # !C;']
    if controls:
        pins += [f'PIN {rst} = RST;', f'PIN {set_} = SET;']
        preset = 'ap' if device.startswith('f15') else 'sp'
        body += ['Q0.ar = RST;', 'Q1.ar = RST;', f'Q0.{preset} = SET & !RST;',
                 f'Q1.{preset} = SET & !RST;']
    if own_clock:
        body += ['Q0.ck = CLK;', 'Q1.ck = CLK;']
    if device.startswith('f15'):
        # the node E is built from its complement and read back
        pins += ['PIN 28 = Y;', 'PINNODE 620 = E;']
        body += ['E = !A # !B # !RST;', 'Y = W & SET # E & !C;']
    return (f'Name storage; PartNo 0; Date 1/1/26; Revision 1; Designer T; Company C;\n'
            f'Assembly A; Location L; Device {device};\n' + '\n'.join(pins + body) + '\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)

    def run(tool, args, cwd, status=0):
        result = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)], cwd=cwd, env=env,
                                capture_output=True, text=True, timeout=120)
        assert result.returncode == status, (tool, args, result.stdout, result.stderr)
        return result.stdout + result.stderr

    checks = 0
    with tempfile.TemporaryDirectory(prefix='demorgan-storage-') as tmp:
        for device, spec in DEVICES.items():
            text = design(device, *spec)
            before = spec[-1]
            maps = {}
            for flag in ('', '-kb', '-kd'):
                work = Path(tmp) / f'{device}{flag}'
                work.mkdir()
                (work / 'storage.pld').write_text(text)
                run('cupl', ['-jax', *([flag] if flag else []), '-u', library, 'storage.pld'], work)
                maps[flag] = work / 'storage.jed'
                if flag:
                    log = run('jedcompare', ['--sequential', '-u', library, maps[''], maps[flag]], work)
                    assert 'Equivalent:' in log, (device, flag, log)
                    checks += 1
                if flag == '-kb':
                    # a combinational output is built from its complement
                    # everywhere, Q1 only where the polarity precedes the
                    # register
                    doc = (work / 'storage.doc').read_text(errors='replace')
                    assert ('!E =>' if device.startswith('f15') else '!W =>') in doc, (device, doc)
                    assert ('!Q1.d  =>' in doc) == before, (device, doc)
    print(f'{checks} DeMorgan compiles equivalent to the plain ones')


if __name__ == '__main__':
    main()
