#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Exercise PALCE16V8HD fuse maps without compiler-generated logic."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


OUTPUTS = [23, 22, 20, 19, 16, 15, 14, 13]
PLCC = [2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
        16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]
COLUMNS = {
    'registered': [2, 23, 3, 22, 4, 20, 5, 19, 6, 16, 7, 15, 8, 14, 9, 13],
    'complex': [2, 1, 3, 22, 4, 20, 5, 19, 6, 16, 7, 15, 8, 14, 9, 10],
    'simple': [2, 1, 3, 23, 4, 22, 5, 20, 6, 15, 7, 14, 8, 13, 9, 10],
}


def blank(mode):
    bits = [0] * 2048 + [1] * (2226 - 2048)
    bits[2192:2194] = {'registered': [0, 1], 'complex': [1, 1],
                       'simple': [1, 0]}[mode]
    bits[2120:2128] = [int(mode != 'simple')] * 8
    return bits


def product(bits, row, mode, pin=None, inverted=False):
    bits[row * 32:(row + 1) * 32] = [1] * 32
    if pin is not None:
        bits[row * 32 + 2 * COLUMNS[mode].index(pin) + inverted] = 0


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = (Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else
               bindir.parent / 'share/fusecraft/fusecraft.dl')
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='csim-v8h-jed-') as tmp:
        root = Path(tmp)

        def run(tool, args, code=0):
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), '-u', str(library), *map(str, args)],
                               cwd=root, env=env, capture_output=True,
                               text=True, timeout=30)
            text = p.stdout + p.stderr
            assert p.returncode == code, (args, p.returncode, text)
            return text

        def write(bits, lcc, name='test'):
            path = root / (name + '.jed')
            path.write_text(f'\x02fuse map*QF2226*QP{28 if lcc else 24}*'
                            f'L0 {"".join(map(str, bits))}*\x030000')
            return path

        def simulate(bits, lcc, pins, vectors, wrong=True):
            nonlocal checks
            write(bits, lcc)
            order = 'ORDER:' + ','.join(f'P{PLCC[p - 1] if lcc else p}' for p in pins) + ';\nVECTORS:\n'
            si = root / 'test.si'
            si.write_text(order + '\n'.join(vectors) + '\n')
            run('csim', ['-fl', 'test'])
            if wrong:
                bad = vectors.copy()
                bad[-1] = bad[-1][:-1] + ('H' if bad[-1][-1] != 'H' else 'L')
                si.write_text(order + '\n'.join(bad) + '\n')
                run('csim', ['-fl', 'test'], 1)
            checks += 1

        for lcc in (False, True):
            for mode in COLUMNS:
                for mc, output in enumerate(OUTPUTS):
                    for inverted in (False, True):
                        bits = blank(mode)
                        bits[2048 + mc] = int(not inverted)
                        product(bits, mc * 8 + (mode != 'simple'), mode, 2)
                        if mode != 'simple':
                            product(bits, mc * 8, mode)
                        values = ['LH'[v ^ inverted] for v in (0, 1, 0)]
                        simulate(bits, lcc, [2, output],
                                 [str(v) + value for v, value in zip((0, 1, 0), values)])
                        bits[2210 + mc] = 0
                        simulate(bits, lcc, [2, output],
                                 [str(v) + ('Z' if value == 'H' else 'L')
                                  for v, value in zip((0, 1, 0), values)])

            for mc, output in enumerate(OUTPUTS):
                for toggle in (False, True):
                    for inverted in (False, True):
                        bits = blank('registered')
                        bits[2120 + mc] = 0
                        bits[2218 + mc] = int(not toggle)
                        bits[2048 + mc] = int(not inverted)
                        product(bits, mc * 8, 'registered', 2)
                        # Independently track the physical pad before OE.
                        state, previous = 1, 0
                        events = [(0, 0, 0), (1, 0, 0), (0, 1, 0),
                                  (1, 1, 0), (0, 0, 1), (1, 0, 1),
                                  (0, 1, 0), (1, 1, 0)]
                        vectors = []
                        for clk, data, disable in events:
                            if clk and not previous:
                                state = state ^ (1 ^ data ^ inverted) if toggle else data ^ inverted
                            vectors.append(f'{clk}{data}{disable}' + ('Z' if disable else 'LH'[state]))
                            previous = clk
                        simulate(bits, lcc, [1, 2, 10, output], vectors)
                        bits[2210 + mc] = 0
                        simulate(bits, lcc, [1, 2, 10, output],
                                 [v[:-1] + ('Z' if v[-1] == 'H' else v[-1]) for v in vectors])

            # A disabled row and a contradictory product must both be false;
            # an empty enabled row is true. Use the first data row in each mode.
            for mode in COLUMNS:
                bits = blank(mode)
                row = int(mode != 'simple')
                if row:
                    product(bits, 0, mode)
                product(bits, row, mode)
                simulate(bits, lcc, [23], ['H'])
                bits[2128 + row] = 0
                simulate(bits, lcc, [23], ['L'])
                bits[2128 + row] = 1
                bits[32 * row:32 * row + 2] = [0, 0]
                simulate(bits, lcc, [23], ['L'])

            # Compare independent maps; only the buffer fuse differs.
            bits = blank('complex')
            product(bits, 0, 'complex')
            product(bits, 1, 'complex', 2)
            left = write(bits, lcc, 'left')
            assert 'Equivalent:' in run('jedcompare', [left, left])
            bits[2210] = 0
            right = write(bits, lcc, 'right')
            assert 'Not equivalent:' in run('jedcompare', [left, right], 1)

            # Registered feedback precedes OE and the open-drain buffer.
            # SL3 latches that feedback, not the externally driven pad.
            for latched in (False, True):
                bits = blank('registered')
                bits[2120] = 0
                bits[2202] = int(not latched)
                product(bits, 0, 'registered', 2)
                product(bits, 8, 'registered')
                product(bits, 9, 'registered', 23)
                vectors = ['0010HH', '1010LL', '0100LL', '1100H' + ('L' if latched else 'H'),
                           '0111ZH', '1011ZL', '0010LL']
                simulate(bits, lcc, [1, 2, 4, 10, 23, 22], vectors)
                bits[2210] = 0
                simulate(bits, lcc, [1, 2, 4, 10, 23, 22],
                         [v[:4] + ('Z' if v[4] == 'H' else v[4]) + v[5] for v in vectors])

            # Transparent input latches must feed a register before its edge.
            bits = blank('registered')
            bits[2120] = bits[2194] = 0
            product(bits, 0, 'registered', 2)
            simulate(bits, lcc, [1, 2, 4, 10, 23],
                     ['0010H', '1110H', '0010H', '1010L', '0110L',
                      '1110H', '0000H', '1000H'])

            # Unknown LE merges capture and hold; it cannot silently hold
            # an old value when the new input differs.
            bits = blank('complex')
            bits[2194] = 0
            product(bits, 0, 'complex')
            product(bits, 1, 'complex', 2)
            simulate(bits, lcc, [2, 4, 23],
                     ['00X', '01L', '0XL', '1XX', '10X', '11H', '00H'])
            latch_map = write(bits, lcc, 'latch')
            assert 'input latches' in run('jedcompare', [latch_map, latch_map], 2)
            assert 'indeterminate' in run('jedcompare', ['--sequential', latch_map, latch_map], 2)

            # All input mux paths, including CLK/OE and LE's own input
            # latch. Odd column pairs pass through SL3, even ones SL2.
            for mode, inputs in COLUMNS.items():
                for index, pin in enumerate(inputs):
                    bits = blank(mode)
                    if mode == 'simple':
                        bits[2120:2128] = [1] * 8
                        out = 19
                    else:
                        out = 23 if pin != 23 else 22
                    mc = OUTPUTS.index(out)
                    if mode == 'simple':
                        bits[2120 + mc] = 0
                    else:
                        product(bits, mc * 8, mode)
                    product(bits, mc * 8 + (mode != 'simple'), mode, pin)
                    bits[(2202 if index % 2 else 2194) + index // 2] = 0
                    if pin == 4:
                        simulate(bits, lcc, [4, out], ['0X', '1H', '0H', '1H'])
                    else:
                        simulate(bits, lcc, [pin, 4, out], ['00X', '01L', '10L', '11H', '00H'])

            # A reverse-ordered chain needs repeated transparent-latch
            # settling, rather than a fixed number of clock phases.
            bits = blank('complex')
            chain = [2, 15, 16, 19, 20, 22, 23]
            for source, target in zip(chain, chain[1:]):
                mc = OUTPUTS.index(target)
                product(bits, mc * 8, 'complex')
                product(bits, mc * 8 + 1, 'complex', source)
                if source != 2:
                    bits[2202 + COLUMNS['complex'].index(source) // 2] = 0
            simulate(bits, lcc, [2, 4, 23], ['01L', '11H', '00H', '01L', '10L'])

            # An open-drain output releases a high level. Its pad feedback
            # sees the externally applied level, or X without a driver.
            for latched in (False, True):
                bits = blank('complex')
                product(bits, 0, 'complex')
                product(bits, 1, 'complex', 22)
                product(bits, 8, 'complex')
                product(bits, 9, 'complex', 2)
                bits[2211] = 0
                bits[2203] = int(not latched)
                simulate(bits, lcc, [2, 4, 22, 23],
                         ['01LL', '111H', '110L', '11ZX', '110L',
                          '101' + ('L' if latched else 'H'), '111H'])

            # D/T comparison uses the decoder in two independent saved
            # simulation contexts. Their first differing history needs
            # two rising edges when both start at Q=0.
            bits = blank('registered')
            bits[2120] = 0
            product(bits, 0, 'registered', 2)
            left = write(bits, lcc, 'd')
            assert 'Equivalent:' in run('jedcompare', ['--sequential', left, left])
            bits[2218] = 0
            right = write(bits, lcc, 't')
            assert 'Not equivalent:' in run('jedcompare', ['--sequential', left, right], 1)

            # The unused global mode is invalid, including for anonymous
            # maps. A mismatched package is rejected by strict comparison.
            bits[2192:2194] = [0, 0]
            invalid = write(bits, lcc, 'invalid')
            assert 'mode' in run('jedcompare', [invalid, invalid], 2)
            text = left.read_text().replace(f'QP{28 if lcc else 24}', 'QP20')
            invalid.write_text(text)
            assert 'QP20' in run('jedcompare', [invalid, invalid], 2)

            # Compiled ABS and decoded JEDEC use the same buffer and
            # latch behavior. Exercise source names and both package maps.
            pin = lambda p: PLCC[p - 1] if lcc else p
            (root / 'compiled.pld').write_text(
                f'Name compiled; Device g16v8hma{"lcc" if lcc else ""}; '
                f'pin {pin(2)}=a; pin {pin(4)}=le; '
                f'pin {pin(22)}=q; pin {pin(23)}=y; '
                "q=a; q.oe='b'1; q.tec='b'0; y=q.iol; y.oe='b'1;\n")
            run('cupl', ['-jam1', 'compiled.pld'])
            (root / 'compiled.si').write_text('ORDER:a,le,q,y;\nVECTORS:\n'
                '01LL\n111H\n110L\n11ZX\n110L\n101L\n111H\n')
            for flags in ('-l', '-fl'):
                run('csim', [flags, 'compiled'])

    print(f'PASS: {checks} independent HD fuse-map traces and equivalence controls')


if __name__ == '__main__':
    main()
