#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, FuseCraft team
"""Fuse edits and canonical rewriting with jededit, checked with jedinspect."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
suffix = '.exe' if os.name == 'nt' else ''
library = bindir.parent / 'share/fusecraft/fusecraft.dl'
env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent), SOURCE_DATE_EPOCH='1700000000')


def fuse_checksum(fuses):
    total = 0
    for i in range(0, len(fuses), 8):
        total += sum(1 << j for j, bit in enumerate(fuses[i:i + 8]) if bit == '1')
    return total & 0xffff


def transmission(data):
    body = data[data.index(2):data.index(3) + 1]
    return sum(c & 127 for c in body) & 0xffff


with tempfile.TemporaryDirectory(prefix='jededit-') as tmp:
    root = Path(tmp)

    def run(tool, *args, code=0, error=None):
        p = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)], cwd=root, env=env,
                           capture_output=True, text=True, timeout=30, stdin=subprocess.DEVNULL)
        assert p.returncode == code, (tool, args, p.returncode, p.stdout, p.stderr)
        if error is not None:
            assert error in p.stderr, (tool, args, p.stderr)
        return p

    def inspect(path):
        return json.loads(run('jedinspect', '--json', path).stdout)

    def fuse_bits(path):
        count = inspect(path)['fuses']
        return json.loads(run('jedinspect', '--json', '--fuses', f'0:{count}', path).stdout)['range']['bits']

    def differences(new, old, limit=64):
        """jedinspect's comparison, 'left' from old and 'right' from new"""
        p = subprocess.run([str(bindir / ('jedinspect' + suffix)), '--json', '--diff', str(new),
                            '--limit', str(limit), str(old)], cwd=root, capture_output=True, text=True,
                           timeout=30)
        assert p.returncode in (0, 1), p.stderr
        return json.loads(p.stdout)['comparison']

    def equal(a, b):
        assert differences(a, b)['count'] == 0, (a, b)

    def edit(*args, code=0, error=None):
        return run('jededit', *args, code=code, error=error)

    # cupl output comes back unchanged
    (root / 'gate.pld').write_text(
        'Name gate;\nPartno P1;\nDate 1/1/26;\nRevision 01;\nDesigner me;\nCompany co;\n'
        'Assembly as;\nLocation lo;\nDevice g16v8;\nPin 2 = a;\nPin 3 = b;\nPin 4 = c;\n'
        'Pin 19 = y;\nPin 18 = z;\ny = a & b;\nz = a # !c;\n')
    (root / 'wide.pld').write_text(
        'Name wide;\nDevice g22v10;\nPin [2..9] = [i0..7];\nPin [14..17] = [q0..3];\n'
        'q0 = i0 & i1 # i2 & !i3;\nq1 = i4 $ i5;\nq2.d = i6 & q0;\nq2.ar = i7;\nq3 = !i0 & !i1;\n')
    for name in ('gate', 'wide'):
        run('cupl', '-ja', name + '.pld')
        jed = root / (name + '.jed')
        assert jed.read_bytes().count(b'\r\n') > 10
        out = edit('--normalize', '-o', name + '.n.jed', jed).stdout
        assert out.startswith('0 fuses changed (set 0, cleared 0)'), out
        normal = root / (name + '.n.jed')
        assert normal.read_bytes() == jed.read_bytes(), name
        equal(normal, jed)
        report = inspect(normal)
        assert report['checksum_present'] and report['transmission_checksum_status'] == 'verified'

    # test vectors written by csim stay where csim puts them
    (root / 'gate.si').write_text('ORDER: a, b, c, y, z;\nVECTORS:\n000 LH\n110 HH\n101 LH\n')
    gate = root / 'gate.jed'
    run('csim', '-j', 'gate')
    vectored = gate.read_bytes()
    assert b'*V0003' in vectored and b'*QV3' in vectored and b'*P ' in vectored
    edit('--normalize', '-o', 'vectors.jed', gate)
    assert (root / 'vectors.jed').read_bytes() == vectored

    # flips: exactly the fuses that change, applied in order
    report = inspect(gate)
    with_vectors = edit('--set', '0:4', '--clear', '1', '--toggle', '2000-2001', '-o', 'flip.jed', gate,
                        error='test vectors')
    comparison = differences(root / 'flip.jed', gate, limit=0)
    words = with_vectors.stdout.split()
    assert int(words[0]) == comparison['count'], (with_vectors.stdout, comparison)
    assert comparison['differences'] == [] and comparison['truncated'] == (comparison['count'] > 0)
    old = list(fuse_bits(gate))
    new = old[:]
    new[0:4] = '1111'
    new[1] = '0'
    new[2000:2002] = ['1' if c == '0' else '0' for c in new[2000:2002]]
    expected = [{'fuse': i, 'left': int(a), 'right': int(b)} for i, (a, b) in enumerate(zip(old, new)) if a != b]
    assert differences(root / 'flip.jed', gate)['differences'] == expected
    assert fuse_bits(root / 'flip.jed') == ''.join(new)
    flipped = inspect(root / 'flip.jed')
    assert flipped['transmission_checksum_status'] == 'verified'
    assert f"C {report['checksum']} -> {flipped['checksum']}" in with_vectors.stdout
    assert b'*V0001' in (root / 'flip.jed').read_bytes()
    p = edit('--toggle', '5,7,9:3', '--drop-vectors', '-o', 'toggle.jed', gate)
    assert p.stdout.startswith('5 fuses changed') and p.stderr == '', (p.stdout, p.stderr)
    assert differences(root / 'toggle.jed', gate, limit=0)['count'] == 5
    data = (root / 'toggle.jed').read_bytes()
    assert b'*V' not in data and b'*P' not in data and b'*QV' not in data
    assert b'Name            gate' in data

    # normalizing twice changes nothing; a flip and its undo restore the file
    edit('--normalize', '-o', 'again.jed', 'flip.jed')
    assert (root / 'again.jed').read_bytes() == (root / 'flip.jed').read_bytes()
    edit('--toggle', '5,7,9:3', '--drop-vectors', '-o', 'undo.jed', 'toggle.jed')
    edit('--drop-vectors', '-o', 'plain.jed', gate)
    assert (root / 'undo.jed').read_bytes() == (root / 'plain.jed').read_bytes()

    # odd input: lower case fields, no STX or ETX, F1, few L fields, notes,
    # security fuse and vectors in between
    fuses = ['1'] * 70
    for f in (3, 10, 11, 64):
        fuses[f] = '0'
    fuses = ''.join(fuses)
    odd = root / 'odd.jed'
    odd.write_bytes(('my design\r\nname  odd  \r\npartno 7\r\n*qp20*\r\nn first note*qf70*g1*f1*'
                     'l0 1110*l8 11001111*l64 0*qv1*n second\r\nline*p 1 2*v0001 01XX*'
                     f'c{fuse_checksum(fuses):04x}*').encode())
    out = root / 'odd.n.jed'
    edit('--normalize', '-o', out, odd)
    equal(out, odd)
    text = out.read_bytes()
    assert text.startswith(b'\x02my design\r\nname  odd  \r\npartno 7\r\n*QP20 \r\n*QF70 \r\n*QV1\r\n*G1 \r\n*F0 \r\n')
    assert b'*L00000 11101111110011111111111111111111\r\n' in text
    assert b'*L00064 011111\r\n' in text
    assert text.endswith(f'*C{fuse_checksum(fuses):04X}\r\n*N first note\r\n*N second\r\nline\r\n'
                         f'*P 1 2\r\n*V0001 01XX\r\n*\x03{transmission(text):04X}'.encode())
    assert inspect(out)['transmission_checksum_status'] == 'verified'
    edit('--normalize', '-o', 'odd.2.jed', out)
    assert (root / 'odd.2.jed').read_bytes() == text
    edit('--security', '0', '--drop-notes', '--standard-header', '-o', 'header.jed', odd)
    text = (root / 'header.jed').read_bytes()
    assert b'*G0 \r\n' in text and b'*G1' not in text and b'*N' not in text and b'*V0001' in text
    assert text.startswith(b'\x02my design\r\nName            odd\r\nPartno          7\r\n'
                           b'Revision        \r\nDate            \r\n'), text
    assert text.count(b'Location        \r\n*QP20') == 1
    equal(root / 'header.jed', odd)

    # --full, --width, --lf and wide fuse addresses
    edit('--full', '--width', '20', '--lf', '-o', 'full.jed', odd)
    text = (root / 'full.jed').read_bytes()
    assert b'\r' not in text and text.count(b'*L') == 4 and b'*L00060 1111011111\n' in text
    assert inspect(root / 'full.jed')['transmission_checksum_status'] == 'verified'
    equal(root / 'full.jed', odd)
    big = root / 'big.jed'
    big.write_bytes(b'\x02\r\n*QF100001*F0*L99999 1*\x03')
    edit('--normalize', '-o', 'big.n.jed', big)
    text = (root / 'big.n.jed').read_bytes()
    assert b'*L099968 ' + b'0' * 31 + b'1\r\n*C0080\r\n' in text, text
    assert text.count(b'*L') == 1

    # transmission checksums: 0000 is replaced unless kept; a wrong one warns
    disabled = root / 'disabled.jed'
    disabled.write_bytes(b'\x02d*QF8*F0*L0 10000000*C0001*\x030000')
    edit('--normalize', '-o', 'computed.jed', disabled)
    assert inspect(root / 'computed.jed')['transmission_checksum_status'] == 'verified'
    p = edit('--keep-disabled', '--normalize', '-o', 'kept.jed', disabled)
    assert (root / 'kept.jed').read_bytes().endswith(b'\x030000') and '(disabled)' in p.stdout
    wrong = root / 'wrong.jed'
    wrong.write_bytes(b'\x02d*QF8*F0*L0 10000000*C0001*\x031234')
    edit('--normalize', '-o', 'fixed.jed', wrong, error='warning')
    assert inspect(root / 'fixed.jed')['transmission_checksum_status'] == 'verified'

    # --in-place replaces the file; -o never overwrites the input
    copy = root / 'copy.jed'
    copy.write_bytes((root / 'plain.jed').read_bytes())
    edit('--set', '7', '-o', copy, copy, code=1, error='--in-place')
    assert copy.read_bytes() == (root / 'plain.jed').read_bytes()
    seven = fuse_bits(copy)[7]
    before = sorted(p.name for p in root.iterdir())
    edit('--toggle', '7', '--in-place', copy)
    assert sorted(p.name for p in root.iterdir()) == before
    assert differences(copy, root / 'plain.jed')['differences'] == [
        {'fuse': 7, 'left': int(seven), 'right': 1 - int(seven)}]
    edit('--set', '7', '--in-place', copy)
    assert fuse_bits(copy)[7] == '1'

    # errors: nothing is written
    edit('--set', '70', '-o', 'none.jed', odd, code=2, error='fuse 70')
    edit('--toggle', '60:11', '-o', 'none.jed', odd, code=2, error='fuse 70')
    edit('--normalize', '-o', 'none.jed', 'missing.jed', code=2)
    assert not (root / 'none.jed').exists()
    for args in (['-o', 'none.jed', odd], ['--set', '3-1', '-o', 'none.jed', odd],
                 ['--set', '1,', '-o', 'none.jed', odd], ['--security', '2', '-o', 'none.jed', odd],
                 ['--width', '0', '--normalize', '-o', 'none.jed', odd], ['--normalize', odd],
                 ['--normalize', '--in-place', '-o', 'none.jed', odd], ['--set', '1:0', '--in-place', odd]):
        edit(*args, code=1)
    assert not (root / 'none.jed').exists()
    assert 'nothing to do' in edit('-o', 'none.jed', odd, code=1).stderr
    assert 'Usage' in edit('--help').stdout
    assert edit('--version').stdout.split()[-1] == 'jededit'
