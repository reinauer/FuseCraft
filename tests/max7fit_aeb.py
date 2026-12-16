#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""cupl -j fits designs for the MAX 7000AE and B entries with max7fit.

Each entry (epm7032aeplcc44 ... epm7128bubga49) names the part and the
package as the MAX 7000 reader does. Two designs of tests/xc95fit (a
T flip-flop counter with enable and reset; preset, both clock edges, a
reset pin and output enables in both polarities) are compiled for every
entry with cupl -j: the POF names the AE or B part, and the same design
with the pins max7fit chose, fitted for the ATF150x in the same package
(which has the same pins), is proven equivalent from power-up with
jedcompare --registers. Every I/O pin of an entry is an I/O pin of the
part: a design that drives each of them from the dedicated inputs fits.
A register on a pin declared active low powers up as the design says
on AE and B (high at the pin, with no warning), where an S part warns.

The FineLine BGA, Ultra FineLine BGA, 48-pin TQFP and 144-pin TQFP
entries have no ATF150x package. The same two designs fitted for such an
entry are read as the part of the same die in another package (the
POF's order code replaced; the programming data is the die's), and
proven equivalent from power-up to the design fitted for that entry with
its pins moved to the pins of the same cells. A design that drives every
I/O pin of each of the two entries gives their pins and cells.

Usage: max7fit_aeb.py <bindir>
"""
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
# entry, ATF150x entry of the same package
ENTRIES = [('epm7032aeplcc44', 'f1502plcc44'), ('epm7032aetqfp44', 'f1502tqfp44'),
           ('epm7032btqfp44', 'f1502tqfp44'), ('epm7064aeplcc44', 'f1504plcc44'),
           ('epm7064aetqfp100', 'f1504tqfp100'), ('epm7064aetqfp44', 'f1504tqfp44'),
           ('epm7064btqfp100', 'f1504tqfp100'), ('epm7064btqfp44', 'f1504tqfp44'),
           ('epm7128aetqfp100', 'f1508tqfp100'), ('epm7128btqfp100', 'f1508tqfp100')]
# entry, entry of the same die that bonds every cell of the first, and
# its order code
PACKAGES = [('epm7064aefbga100', 'epm7064aetqfp100', 'EPM7064AETC100'),
            ('epm7064aeubga49', 'epm7064aetqfp100', 'EPM7064AETC100'),
            ('epm7064bfbga100', 'epm7064btqfp100', 'EPM7064BTC100'),
            ('epm7064btqfp48', 'epm7064btqfp100', 'EPM7064BTC100'),
            ('epm7064bubga49', 'epm7064btqfp100', 'EPM7064BTC100'),
            ('epm7128aetqfp100', 'epm7128aetqfp144', 'EPM7128AETC144'),
            ('epm7128aefbga100', 'epm7128aetqfp144', 'EPM7128AETC144'),
            ('epm7128aeubga169', 'epm7128aetqfp144', 'EPM7128AETC144'),
            ('epm7128btqfp100', 'epm7128btqfp144', 'EPM7128BTC144'),
            ('epm7128bfbga100', 'epm7128btqfp144', 'EPM7128BTC144'),
            ('epm7128bubga169', 'epm7128btqfp144', 'EPM7128BTC144'),
            ('epm7128bubga49', 'epm7128btqfp144', 'EPM7128BTC144')]
DESIGNS = ['fit_count', 'fit_xc95']

checks = 0


def run(bindir, args, cwd, code=0):
    p = subprocess.run([str(bindir / args[0]), *map(str, args[1:])], cwd=cwd,
                       capture_output=True, text=True, timeout=600)
    out = p.stdout + p.stderr
    if code is not None:
        assert p.returncode == code, (args, p.returncode, out)
    return out


def device(text, name):
    return re.sub(r'(?im)^\s*Device\s+[^;]*;', f'Device {name};', text)


def names(body):
    out = []
    for n in re.sub(r'[\[\]]', '', body).split(','):
        n = n.strip()
        r = re.fullmatch(r'(!?)([A-Za-z_]+)(\d+)\.\.(\d+)', n)
        if r:
            out += [f'{r.group(1)}{r.group(2)}{k}' for k in range(int(r.group(3)), int(r.group(4)) + 1)]
        elif n:
            out.append(n)
    return out


def report_pins(fit):
    pins = {}
    for line in fit.splitlines():
        m = re.match(r'(\S+)\s+(\d+)\s+(LC\d+|input)', line)
        if m:
            pins[m.group(1)] = int(m.group(2))
    return pins


def lock(text, pins):
    def one(m):
        out = []
        for n in names(m.group(1)):
            bare = n.lstrip('!')
            out.append(f'pin {pins[bare]} = {n};' if bare in pins else f'pin = {n};')
        return ' '.join(out)
    return re.sub(r'(?im)^\s*pin\s*=\s*([^;]*);', one, text)


def report_cells(fit):
    """pin -> macrocell of every pin with a cell in a max7fit report"""
    return {int(m.group(1)): int(m.group(2))
            for m in re.finditer(r'(?m)^\S+\s+(\d+)\s+LC(\d+)\b', fit)}


def crc(data):
    c = 0xffff
    for byte in data:
        x = (byte ^ c) & 255
        x ^= (x << 4) & 255
        c = (c >> 8) ^ (x << 8) ^ (x << 3) ^ (x >> 4)
    return c ^ 0xffff


def rename(data, order):
    """a POF with another order code in its device packet"""
    out, offset = bytearray(data[:12]), 12
    while offset < len(data):
        tag, count = struct.unpack_from('<HI', data, offset)
        body = data[offset + 6:offset + 6 + count]
        if tag == 2:
            body = order.encode() + b'\0'
        if tag == 8:
            out += struct.pack('<HI', 8, 2)
            out += struct.pack('<H', crc(out))
            break
        out += struct.pack('<HI', tag, len(body)) + body
        offset += 6 + count
    return bytes(out)


def pof_part(path):
    """the order code a POF names (packet 2)"""
    data = path.read_bytes()
    m = re.search(rb'EPM7\d{3}[A-Z0-9]+', data)
    return m.group(0).decode() if m else ''


def portmap(entry):
    """pin roles of an entry from its fitter family source"""
    for path in (ROOT / 'devices/fitters').glob('epm7*.dev'):
        text = path.read_text()
        m = re.search(rf'(?ms)^device {entry} : (\w+) \{{\n(.*?)^\}}', text)
        if not m:
            continue
        family = re.search(r'(?ms)^family \w+ \{\n(.*?)^\}', text).group(1)
        body = m.group(2) if 'portmap' in m.group(2) else family
        roles = {}
        for g in re.finditer(r'ports group\d+ : (\w+) \{ pins = \[([^\]]*)\] \}', body):
            for part in g.group(2).split(','):
                a, _, b = part.strip().partition('..')
                for p in range(int(a), int(b or a) + 1):
                    roles[p] = g.group(1)
        return roles
    raise AssertionError(f'{entry}: no fitter family')


def prove(bindir, work, name, text, epm, atf):
    global checks
    mw, aw = work / f'{name}-{epm}', work / f'{name}-{epm}-{atf}'
    mw.mkdir()
    aw.mkdir()
    (mw / f'{name}.pld').write_text(device(text, epm))
    run(bindir, ['cupl', '-jx', f'{name}.pld'], mw)
    fit = (mw / f'{name}.fit').read_text()
    pof = mw / f'{name}.pof'
    assert pof.exists(), fit
    order = pof_part(pof)
    assert order.startswith(epm[:9].upper()) and ('AE' in order) == ('ae' in epm), (epm, order)
    (aw / f'{name}.pld').write_text(device(lock(text, report_pins(fit)), atf))
    run(bindir, ['cupl', '-jx', f'{name}.pld'], aw)
    out = run(bindir, ['jedcompare', '--registers', pof, aw / f'{name}.jed'], work)
    assert 'Equivalent from power-up' in out, (name, epm, out)
    checks += 1


def moved(bindir, work, name, text, epm, twin, order, cells):
    """the design fitted for epm, read as the twin package, is the design
    fitted for the twin on the pins of the same cells"""
    global checks
    mw, tw = work / f'moved-{name}-{epm}', work / f'moved-{name}-{epm}-{twin}'
    mw.mkdir()
    tw.mkdir()
    (mw / f'{name}.pld').write_text(device(text, epm))
    run(bindir, ['cupl', '-jx', f'{name}.pld'], mw)
    fit = (mw / f'{name}.fit').read_text()
    assert pof_part(mw / f'{name}.pof').startswith(re.sub(r'(..)\d+$', '', order)), (epm, fit)
    to_pin = {c: p for p, c in cells[twin].items()}
    pins = {n: to_pin[cells[epm][p]] for n, p in report_pins(fit).items() if p in cells[epm]}
    (tw / f'{name}.pld').write_text(device(lock(text, pins), twin))
    run(bindir, ['cupl', '-jx', f'{name}.pld'], tw)
    (tw / 'moved.pof').write_bytes(rename((mw / f'{name}.pof').read_bytes(), order))
    out = run(bindir, ['jedcompare', '--registers', 'moved.pof', f'{name}.pof'], tw)
    assert 'Equivalent from power-up' in out, (name, epm, twin, out)
    checks += 1


def every_pin(bindir, work, epm):
    """every I/O pin of the entry is driven from the dedicated inputs;
    returns the cell of each"""
    global checks
    roles = portmap(epm)
    ios = [p for p, r in sorted(roles.items()) if r == 'io']
    ins = [p for p, r in sorted(roles.items()) if r in ('input', 'clock')]
    assert len(ins) == 4, (epm, ins)
    rows = [f'Name pins; Device {epm};', 'Property ALTERA { jtag = off; };']
    rows += [f'pin {p} = i{k};' for k, p in enumerate(ins)]
    rows += [f'pin {p} = y{p};' for p in ios]
    for n, p in enumerate(ios):
        a, b = n % 4, (n // 4) % 4
        rows.append(f'y{p} = i{a} & !i{b};' if a != b else f'y{p} = !i{a};')
    w = work / f'pins-{epm}'
    w.mkdir()
    (w / 'pins.pld').write_text('\n'.join(rows) + '\n')
    run(bindir, ['cupl', '-jx', 'pins.pld'], w)
    # all inputs high: y = !i_a only where a == b
    cmd = 'set ' + ' '.join(f'P{p}=1' for p in ins) + ';step'
    out = run(bindir, ['jedsim', '-e', cmd, 'pins.pof'], w)
    levels = dict(re.findall(r'P(\d+)=([HL])', out.splitlines()[-1] if out else ''))
    for n, p in enumerate(ios):
        assert levels.get(str(p)) == 'L', (epm, p, out)
    cells = report_cells((w / 'pins.fit').read_text())
    assert sorted(cells) == ios and len(set(cells.values())) == len(ios), (epm, cells)
    checks += 1
    return cells


def main():
    global checks
    bindir = Path(sys.argv[1]).resolve()
    for tool in ('cupl', 'max7fit', 'jedcompare', 'jedsim', 'fit1502', 'fit1504', 'fit1508'):
        if not (bindir / tool).exists() and not (bindir / (tool + '.exe')).exists():
            print(f'SKIP: {tool} is not built')
            return 77
    with tempfile.TemporaryDirectory(prefix='max7fit-aeb-') as temp:
        work = Path(temp)
        cells = {}
        for epm, atf in ENTRIES:
            for name in DESIGNS:
                text = (ROOT / 'tests/xc95fit' / f'{name}.pld').read_text()
                prove(bindir, work, name, text, epm, atf)
            cells[epm] = every_pin(bindir, work, epm)
        for epm, twin, order in PACKAGES:
            for entry in (epm, twin):
                if entry not in cells:
                    cells[entry] = every_pin(bindir, work, entry)
            for name in DESIGNS:
                text = (ROOT / 'tests/xc95fit' / f'{name}.pld').read_text()
                moved(bindir, work, name, text, epm, twin, order, cells)
        # a register on an active-low pin: S warns, AE and B power up as designed
        for epm, warn in (('epm7032splcc44', True), ('epm7032aeplcc44', False),
                          ('epm7032btqfp44', False)):
            w = work / f'low-{epm}'
            w.mkdir()
            clk, a, q = (43, 4, 5) if 'plcc' in epm else (37, 42, 43)
            (w / 'low.pld').write_text(f'Name low; Device {epm};\npin {clk} = clk; pin {a} = a;\n'
                                       f'pin {q} = !q;\nq.d = a;\nq.ck = clk;\n')
            out = run(bindir, ['cupl', '-jx', 'low.pld'], w)
            assert ('powers up at 1' in out) == warn, (epm, out)
            if not warn:
                out = run(bindir, ['jedsim', '-e', f'set P{clk}=0 P{a}=0;step', 'low.pof'], w)
                assert re.search(rf'#1 .*out: .*P{q}=H', out), (epm, out)
            checks += 1
    count = len({e for e, _ in ENTRIES} | {e for p in PACKAGES for e in p[:2]})
    print(f'PASS: {count} MAX 7000AE and B entries, {checks} checks')
    return 0


if __name__ == '__main__':
    sys.exit(main())
