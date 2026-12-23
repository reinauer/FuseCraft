#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PLC V8 register feedback columns in emitted maps and archival readers."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog
from defects import fuses

PLC_REPAIRED = ('f16v8', 'f16v8d', 'f16v8s', 'f20v8', 'f20v8d', 'f20v8s')


def corrected_plc_records(original, name):
    rows = catalog.records(original)
    if name == 'f16v8d':
        nodes = [n for n in rows[7] if n[4] == 1]
        assert len(nodes) == 16 and all(n[6] == 1 for n in nodes)
        for n in nodes:
            n[6] = 0
    elif name != 'f16v8s':
        pins = [p for p in rows[6] if p[5] == 11]
        assert len(pins) == 8 and all(p[7] == p[8] + 1 for p in pins)
        for p in pins:
            p[7], p[8] = p[8], p[7]
    assert rows[3][0][47] == rows[3][0][49] == 0
    rows[3][0][47], rows[3][0][49] = 2, 1
    return binary.image(rows)


def check_plc_records(actual, original, name):
    assert actual == corrected_plc_records(original, name), (name, 'unexpected catalog change')


def feedback_output(bits, width, observer, column, level):
    value = 0
    for term in range(observer*9 + 1, observer*9 + 9):
        row = bits[term*width:(term + 1)*width]
        if any(row[c] == row[c+1] == 0 for c in range(0, width, 2)):
            continue
        product = 1
        for c in range(0, width, 2):
            if row[c] == row[c+1] == 1:
                continue
            assert c == column, ('unexpected input', c, column)
            product &= level if row[c] == 0 else 1-level
        value |= product
    return value ^ (1-bits[72*width + observer])


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='plc-feedback-') as temp:
        work = Path(temp)
        entries = []
        for family, suffix in itertools.product((16, 20), ('', 'd', 's')):
            name = f'f{family}v8{suffix}'
            entries.extend(catalog.entries(devcompile.compile_text((ROOT / f'devices/cupl/{name}.dev').read_text())))
        archive = work / 'archive.dl'
        archive.write_bytes(catalog.pack_library(entries))

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name in PLC_REPAIRED:
            loaded = []
            for source in (archive, library):
                image = work / (source.stem + '.image')
                run('devlib_read_test', [source, name, image])
                loaded.append(image.read_bytes())
            from devplcv8 import check_records
            original = next(e['image'] for e in entries if e['name'] == name)
            check_plc_records(loaded[0], original, name)
            check_records(loaded[1], original, name)
        for family, suffix, mc, low, inverse, source in itertools.product(
                (16, 20), ('', 'd'), range(8), (0, 1), (0, 1), (archive, library)):
            last, width, oe = (19, 36, 11) if family == 16 else (22, 44, 13)
            observer = (mc + 1) % 8
            name = f'f{family}v8{suffix}'
            text = (f'Name test;Device {name};pin 1=clk;pin 2=a;pin {oe}=disable;'
                    f'pin {last-mc}={"!" if low else ""}q;pin {last-observer}=obs;'
                    f'q.d=a;obs={"!" if inverse else ""}q;')
            (work / 'test.pld').write_text(text)
            run('cupl', ['-jaxm0', '-u', source, 'test.pld'])
            bits = fuses(work / 'test.jed')
            column = mc*4 + (2 if family == 16 else 6)
            for physical in (0, 1):
                actual = feedback_output(bits, width, observer, column, physical)
                assert actual == physical ^ low ^ inverse, (name, mc, low, inverse, physical, actual)
                checks += 1
            header = 'ORDER:clk,a,disable,q,obs;\nVECTORS:\n'
            vectors = []
            state = 0
            for clock, a, disable in [('C',0,0), ('0',1,0), ('C',1,0), ('0',0,1), ('C',0,1), ('0',1,0)]:
                if clock == 'C': state = a
                vectors.append(f'{clock}{a}{disable}' + ('Z' if disable else 'LH'[state]) + 'LH'[state ^ inverse])
            (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
            run('csim', ['-l', '-u', source, 'test'])
            vectors[-1] = vectors[-1][:-1] + 'LH'[1-state ^ inverse]
            (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
            assert 'user expected' in run('csim', ['-l', '-u', source, 'test'], 1)
    print(f'PASS: {checks} PLC V8 compiler feedback checks')


if __name__ == '__main__':
    main()
