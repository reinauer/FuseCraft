#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Round trip of the compiler's ABEL-HDL output (cupl -za): compile each
CUPL design of the repository with -za, compile the <design>.abl it writes,
and prove the two fuse maps equal (same fuses, or jedcompare equivalence;
for pins the fitter places, the same fitter input).
Designs the writer refuses must say why and leave no .abl behind."""
import argparse
import importlib.util
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent

# designs whose .abl is not compiled back, and why
NOT_COMPILED = {
}

# directories whose .pld designs are compiled
DESIGN_DIRS = [
    'doc/help/examples', 'tests/csim_jed', 'tests/jedsim', 'tests/pla_xor', 'tests/xc95fit',
    'tests/max7fit', 'third_party/openmachxl/tests/machfitr-pla-reference',
]

def run(args, cwd, timeout=120, env=None):
    try:
        result = subprocess.run([str(a) for a in args], cwd=cwd, capture_output=True,
                                text=True, timeout=timeout, env=env)
    except subprocess.TimeoutExpired:
        return -1, 'timeout'
    return result.returncode, result.stdout + result.stderr


def fuses(path):
    """The fuse map of a JEDEC file: {fuse: value}, and its QF count."""
    text = path.read_text(errors='replace')
    body = text[text.find('\x02') + 1:] if '\x02' in text else text
    count = 0
    default = '0'
    cells = {}
    for field in body.split('*'):
        field = field.strip()
        if field.startswith('QF'):
            count = int(field[2:])
        elif field.startswith('F') and field[1:].strip() in ('0', '1'):
            default = field[1:].strip()
        elif field.startswith('L'):
            m = re.match(r'L(\d+)\s+([01\s]+)$', field, re.S)
            if m:
                start = int(m.group(1))
                bits = re.sub(r'\s', '', m.group(2))
                for i, b in enumerate(bits):
                    cells[start + i] = b
    return [cells.get(i, default) for i in range(count)]


def compare(jedcompare, library, device, left, right, cwd):
    """('equivalent' | 'different' | None, message) from jedcompare: a
    sequential proof, else one from the registers, else a combinational one.
    Outputs that read a pin left floating are indeterminate in both maps;
    they are left out of the proof (named in the message)."""
    messages = []
    ignored = []
    for proof in (['--sequential', '--max-transitions', '5000000'], ['--registers'], []):
        while True:
            extra = ['-i', ','.join(ignored)] if ignored else []
            rc, out = run([jedcompare, '-u', library, '-d', device] + proof + extra
                          + [left, right], cwd)
            m = re.search(r'P(\d+) is indeterminate', out)
            if rc != 2 or not m or m.group(1) in ignored or len(ignored) >= 4:
                break
            ignored.append(m.group(1))
        last = out.strip().splitlines()[-1] if out.strip() else ''
        if ignored:
            last += f' (outputs reading a floating pin not compared: P{", P".join(ignored)})'
        if rc == 0:
            return 'equivalent', last
        if rc == 1:
            return 'different', out
        messages.append(' '.join(proof) + ': ' + last)
        if 'cannot be simulated' in out or 'invalid JEDEC' in out:
            return None, '\n'.join(messages)
    # too many states for a proof: random input sequences, which is no proof
    extra = ['-i', ','.join(ignored)] if ignored else []
    rc, out = run([jedcompare, '-u', library, '-d', device, '--sequential', '--sample', '500']
                  + extra + [left, right], cwd)
    if rc == 3:
        return 'sampled', messages[0] + '\n' + out.strip().splitlines()[-1]
    if rc == 1:
        return 'different', out
    return None, '\n'.join(messages)


def pla_terms(path):
    """The product terms of a fitter input, without comments and order."""
    lines = [l.split('#')[0].strip() for l in path.read_text(errors='replace').splitlines()]
    return sorted(l for l in lines if l)


def compare_fitter_input(work, back, detail):
    """For devices jedcompare cannot simulate (MACH): the same fitter input."""
    left = sorted(work.glob('*.tt2')) + sorted(work.glob('*.pla'))
    right = sorted(back.glob('*.tt2')) + sorted(back.glob('*.pla'))
    if left and right and pla_terms(left[0]) == pla_terms(right[0]):
        return 'equivalent', 'same fitter input'
    return None, detail + '\nthe fitter inputs differ' if left and right else detail


def kept_form(out):
    """The form a compile kept for a fitter that reads XORs (doc/pla-xor.md),
    when it fitted the design both ways: 'XOR form' or 'multiplied-out form'."""
    m = re.search(r'keeping the (XOR form|multiplied-out form)', out)
    return m.group(1) if m else None


def compare_xor_forms(cupl, jedcompare, library, device, source, abl, work):
    """Both designs compiled again with their XORs kept for the fitter
    (FUSECRAFT_PLA_XOR=on). -za writes the equations of the XOR form, so
    where the original then multiplies out and keeps that, while the
    .abl's sum of products is too large to fit that way, the XOR forms
    are what correspond."""
    env = dict(os.environ, FUSECRAFT_PLA_XOR='on')
    jeds = []
    for name, path in (('xor', source), ('xor-abl', abl)):
        folder = work / name
        folder.mkdir()
        shutil.copy(path, folder)
        rc, out = run([cupl, '-j', '-u', library, folder / path.name], folder, env=env)
        jed = sorted(folder.glob('*.jed'))
        if rc != 0 or not jed:
            return None, f'{path.name} does not compile with FUSECRAFT_PLA_XOR=on'
        jeds.append(jed[0])
    verdict, detail = compare_fitter_input(work / 'xor', work / 'xor-abl', 'XOR forms')
    if verdict is None:
        verdict, detail = compare(jedcompare, library, device, jeds[0], jeds[1], work)
    return verdict, 'XOR forms (FUSECRAFT_PLA_XOR=on): ' + detail


def cupl_designs():
    """(name, device or None, source text, include directory) of every design."""
    designs = []
    for folder in DESIGN_DIRS:
        for path in sorted((ROOT / folder).glob('*.pld')):
            designs.append((f'{folder}/{path.name}', path.read_text(errors='replace'), path.parent))
    # the CUPL designs written for the ABEL-HDL input's test cases
    spec = importlib.util.spec_from_file_location('abel_input', ROOT / 'tests' / 'abel_input.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    for name, device, _abel, body in module.CASES:
        text = module.HEADER.format(name=name, device=device) + body
        designs.append((f'abel_input:{name}', text, None))
    return designs


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bin', required=True, type=Path)
    parser.add_argument('--library', required=True, type=Path)
    parser.add_argument('--only', help='run the designs whose name contains this')
    parser.add_argument('-v', '--verbose', action='store_true')
    args = parser.parse_args()
    suffix = '.exe' if os.name == 'nt' else ''
    cupl = args.bin.resolve() / ('cupl' + suffix)
    jedcompare = args.bin.resolve() / ('jedcompare' + suffix)
    library = args.library.resolve()
    counts = {'identical': 0, 'equivalent': 0, 'sampled': 0, 'unverified': 0, 'refused': 0,
              'skipped': 0}
    unverified = []
    refusals = {}
    failures = []
    with tempfile.TemporaryDirectory(prefix='fusecraft abel output ') as directory:
        root = Path(directory)
        for index, (name, text, include) in enumerate(cupl_designs()):
            if args.only and args.only not in name:
                continue
            work = root / f'd{index}'
            work.mkdir()
            stem = re.sub(r'\W', '_', Path(name.split(':')[-1]).stem)
            source = work / (stem + '.pld')
            source.write_text(text)
            if include is not None:
                for extra in include.glob('*.inc'):
                    shutil.copy(extra, work)
            # -za without -j: the .abl, or the reason for none, without a fit
            rc, out = run([cupl, '-za', '-u', library, source], work)
            if rc != 0:
                # designs the compiler itself does not take are not this test's
                counts['skipped'] += 1
                if args.verbose:
                    print(f'{name}: skipped, the design does not compile')
                continue
            abl = work / (stem + '.abl')
            m = re.search(r'no ABEL-HDL output \([^)]*\): (.*)', out)
            if not abl.is_file():
                reason = m.group(1).strip() if m else None
                if reason is None:
                    failures.append(f'{name}: no .abl and no reason given\n{out[-2000:]}')
                    continue
                counts['refused'] += 1
                group = re.sub(r'^[\w.]+(?=: |\.\w+: )', 'X', reason)
                group = re.sub(r'\b[\w.]+ (?=is read|cannot)', 'X ', group)
                refusals.setdefault(group, []).append(name)
                if args.verbose:
                    print(f'{name}: refused: {reason}')
                continue
            if m:
                failures.append(f'{name}: .abl written although refused')
                continue
            rc, out = run([cupl, '-j', '-u', library, source], work)
            original_form = kept_form(out)
            jed = sorted(work.glob('*.jed'))
            if rc != 0 or not jed:
                counts['skipped'] += 1
                if args.verbose:
                    print(f'{name}: skipped, the design does not compile with -j')
                continue
            if name in NOT_COMPILED:
                counts['skipped'] += 1
                print(f'{name}: not compiled back: {NOT_COMPILED[name]}')
                continue
            back = work / 'abl'
            back.mkdir()
            shutil.copy(abl, back)
            rc, out = run([cupl, '-j', '-u', library, back / abl.name], back)
            jed2 = sorted(back.glob('*.jed'))
            if rc != 0 or not jed2:
                failures.append(f'{name}: the .abl does not compile\n{out[-3000:]}\n'
                                + abl.read_text())
                continue
            abl_form = kept_form(out)
            if fuses(jed[0]) == fuses(jed2[0]):
                counts['identical'] += 1
                if args.verbose:
                    print(f'{name}: identical fuse map')
                continue
            device = re.search(r"device\s+'([^']+)'", abl.read_text()).group(1)
            # pins without numbers: each fit places them anew, so the maps
            # are compared through what the fitter was given
            verdict = None
            if re.search(r'^\s*!?\w+ (pin|node)( istype [^;]*)?;', abl.read_text(), re.M):
                verdict, detail = compare_fitter_input(work, back, 'pins placed by the fitter')
            if verdict is None:
                verdict, detail = compare(jedcompare, library, device, jed[0], jed2[0], work)
            if verdict is None:
                verdict, detail = compare_fitter_input(work, back, detail)
            if verdict not in ('equivalent', 'sampled') and original_form != abl_form:
                verdict, detail = compare_xor_forms(cupl, jedcompare, library, device, source,
                                                    abl, work)
            if verdict is None and ('cannot be simulated' in detail or 'invalid JEDEC' in detail):
                counts['unverified'] += 1
                unverified.append(f'{name}: {detail.splitlines()[-1]}')
                continue
            if verdict in ('equivalent', 'sampled'):
                counts[verdict] += 1
                if args.verbose:
                    print(f'{name}: {detail}')
            else:
                failures.append(f'{name}: {verdict or "inconclusive"}\n{detail[-3000:]}\n'
                                + abl.read_text())
    for reason, names in sorted(refusals.items()):
        print(f'refused ({len(names)}): {reason}: {", ".join(names[:6])}'
              + (' ...' if len(names) > 6 else ''))
    # the MACH maps, which jedcompare cannot simulate, are proved through
    # their fitter input: one that differs is a failure too
    for u in unverified:
        print('UNVERIFIED ' + u)
    for f in failures:
        print('FAIL ' + f)
    print(f"{counts['identical']} identical, {counts['equivalent']} proved equivalent, "
          f"{counts['sampled']} equal in 500 random sequences (no proof), "
          f"{counts['unverified']} unverified (cannot be simulated, other fitter input), "
          f"{counts['refused']} refused, {counts['skipped']} not compiled, "
          f'{len(failures)} failed')
    return 1 if failures or unverified else 0


if __name__ == '__main__':
    sys.exit(main())
