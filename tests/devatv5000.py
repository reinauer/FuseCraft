#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check complete ATV5000 buried-cell records and emitted physical controls."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from devlang import binary, catalog
from defects import fuses


def complete_atv5000_records(original):
    """Allow reviewed internal-node additions; preserve all existing bytes."""
    sections = catalog.records(original)
    template = [r for r in sections[7] if 469 <= struct.unpack_from('<H', r)[0] <= 472]
    assert len(template) == 11
    assert len(sections[7]) == 1499
    for index in range(13, 24):
        q, j = divmod(index, 6)
        pin = 69 + q * 6 + (j if q % 2 else 5 - j)
        for source in template:
            row = bytearray(source)
            array = struct.unpack_from('<H', row)[0] + index * 4
            if array <= 521:
                continue
            struct.pack_into('<H', row, 0, array)
            if row[4] != 14:
                struct.pack_into('<H', row, 2, pin)
            first = struct.unpack_from('<I', row, 10)[0]
            if row[4] == 14:
                first += index * 736
            elif row[4] in (0, 1, 27, 15, 31):
                first += index * 3
            struct.pack_into('<I', row, 10, first)
            sections[7].append(row)
    assert len(sections[7]) == 1616
    for mc in range(52):
        q, j = divmod(mc, 13)
        pin = 145 + q * 13 + (j if q % 2 else 12 - j)
        for source in template:
            if source[4] == 0:
                continue
            row = bytearray(source)
            slot = struct.unpack_from('<H', row)[0] - 469
            struct.pack_into('<H', row, 0, 565 + mc * 4 + slot)
            if row[4] == 14:
                struct.pack_into('<I', row, 10, mc * 1840 + [552, 0, 368, 184][slot])
                if slot == 0:
                    struct.pack_into('<H', row, 31, 4)
            else:
                struct.pack_into('<H', row, 2, pin)
                if row[4] in (1, 27):
                    struct.pack_into('<I', row, 10, 162625 + mc * 9)
                elif row[4] in (15, 31):
                    struct.pack_into('<I', row, 10, 162626 + mc * 9)
            sections[7].append(row)
    assert len(sections[7]) == 2136
    for mc in range(52):
        q, j = divmod(mc, 13)
        pin = 197 + q * 13 + (j if q % 2 else 12 - j)
        for source in template:
            if struct.unpack_from('<H', source)[0] != 469 or source[4] not in (0, 14):
                continue
            row = bytearray(source)
            struct.pack_into('<H', row, 0, 773 + mc)
            if row[4] == 14:
                struct.pack_into('<I', row, 10, mc * 1840 + 736)
            else:
                struct.pack_into('<H', row, 2, pin)
                struct.pack_into('<H', row, 7, 0)
                struct.pack_into('<I', row, 10, 131072)
                row[26] = row[27] = 0
            sections[7].append(row)
    assert len(sections[7]) == 2240
    assert sorted(struct.unpack_from('<H', r)[0] for r in sections[7] if r[4] == 14) == list(range(1, 825))
    return binary.image(sections)


def check_atv5000_records(actual, original):
    assert actual == complete_atv5000_records(original), 'unexpected ATV5000 catalog change'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    clocks = [2, 32, 36, 66]
    columns = {1: 66, 2: 64, 32: 72, 34: 74, 35: 76, 36: 78, 66: 70, 68: 68}
    count = 0
    with tempfile.TemporaryDirectory(prefix='atv5000-buried-') as tmp:
        work = Path(tmp)
        def run(tool, args, code=0):
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            assert p.returncode == code, (pin, kind, p.stdout, p.stderr)
            return p.stdout
        for pin in range(69, 93):
            q, j = divmod(pin - 69, 6)
            bank = q * 6 + (j if q % 2 else 5 - j)
            a, r, p, e = [n for n in columns if n != clocks[q]][:4]
            output = [4, 18, 38, 52][q]
            for kind, explicit in [(k, e) for k in ('d', 't') for e in (False, True)]:
                (work / 'test.pld').write_text(
                    f'Name test;Device v5000;pin {clocks[q]}=clk;'
                    f'pin {a}=a;pin {r}=r;pin {p}=p;pin {e}=en;'
                    f'pinnode {pin}=q;pin {output}=y;'
                    f'q.{kind}=a;q.ar=r;q.ap=p;y=q;' + ('q.ce=en;' if explicit else ''))
                run('cupl', ['-jaxm1', '-u', library, 'test.pld'])
                bits = fuses(work / 'test.jed')
                assert bits[163092 + 3 * bank:163095 + 3 * bank] == [int(kind == 'd'), 1, 0]
                for offset, source in [(0, e), (184, r), (368, p)]:
                    first = 137280 + bank * 736 + offset
                    expected = [1] * 184
                    if offset != 0 or explicit:
                        expected[columns[source]] = 0
                    assert bits[first:first + 184] == expected, (pin, kind, offset)
                first = 154944 + bank * 320
                expected = [1] * 80
                expected[columns[a]] = 0
                assert bits[first:first + 80] == expected, (pin, kind, 'data')
                state = previous = 0
                vectors = []
                for ck, data, reset, preset, enable in [
                        (0,0,0,0,1),(1,1,0,0,1),(0,0,0,0,1),
                        (1,1,0,0,1),(0,0,1,0,1),(0,0,0,1,1),
                        (1,0,0,0,0),(0,0,0,0,1),(1,0,0,0,1)]:
                    if reset:
                        state = 0
                    elif preset:
                        state = 1
                    elif ck and not previous and (enable or not explicit):
                        state = state ^ data if kind == 't' else data
                    previous = ck
                    vectors.append(f'{ck}{data}{reset}{preset}{enable}' + 'LH'[state])
                si = work / 'test.si'
                si.write_text('ORDER:clk,a,r,p,en,y;\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                run('csim', ['-l', '-u', library, 'test'])
                vectors[-1] = vectors[-1][:-1] + 'LH'[state ^ 1]
                si.write_text('ORDER:clk,a,r,p,en,y;\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                assert 'user expected' in run('csim', ['-l', '-u', library, 'test'], 1)
                count += 1
    print(f'PASS: {count} buried-register maps, control traces and negative controls')


if __name__ == '__main__':
    main()
