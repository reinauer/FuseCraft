#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""jedsim --equations --format=palasm and --format=abel: the logic of a fuse
map as PALASM and as ABEL-HDL source for the same device.

The round trip is the oracle, with no files from elsewhere: the maps of
tests/jedsim_equations.py (the csim_jed designs, a design per device
family, the extra GAL/ATV designs, the ATF150x and PLS maps) are exported,
cupl compiles the source through its own PALASM or ABEL-HDL front end, and
the new map must have the same fuses, the same equations as jedsim reads
them, or be proved equivalent by jedcompare (combinational, else
--sequential).  A writer may refuse a map
it cannot express; the refusal must name the reason, and the reasons are
those listed in REFUSALS.  The same is checked for the generic ABEL-HDL
netlist of --profile=portable, which the ABEL-HDL input reads with the
device on the command line; its results are reported, not required.

    jedsim_sources.py BIN_DIR [--verbose]
"""
import importlib.util
import json
from pathlib import Path
import re
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location('jedsim_equations', ROOT / 'tests' / 'jedsim_equations.py')
eqs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(eqs)

# What each writer may refuse, as a pattern of its message.
REFUSALS = {
    'palasm': [
        r'PALASM describes PAL and GAL devices',
        r'PALASM cannot read the pin of a registered output',
        r'PALASM cannot read the extension',
        r'PALASM cannot read the input register of a pin',
        r'PALASM has no equivalent of \.(t|j|k|s|r|l|le|ce|ckmux|oemux|tec|byp)\b',
        r'PALASM has no intermediate variables',
        r'PALASM cannot complement a functional equation',
        r'PALASM cannot preserve',
    ],
    'abel': [
        r'the ABEL-HDL input cannot read the extension',
        r'the ABEL-HDL input has no equivalent of',
        r'the ABEL-HDL input cannot preserve',
        r'complemented \w+ equation',
        r'the ABEL-HDL input does not support the device',
        r'the ABEL-HDL input puts no inverter after a register',
    ],
}
SUFFIX = {'palasm': '.pds', 'abel': '.abl', 'portable': '.abl'}


def maps(runner):
    """(label, map, use the .pld names) of every map of jedsim_equations."""
    found = []
    for pld in sorted((ROOT / 'tests' / 'csim_jed').glob('*.pld')):
        work = runner.directory('csim-' + pld.stem)
        for f in pld.parent.iterdir():
            if f.suffix.lower() in ('.inc', '.pld'):
                (work / f.name).write_bytes(f.read_bytes())
        runner.run('cupl', ['-jxm4', '-u', runner.library, pld.name], work)
        found.append((pld.stem, work / (pld.stem + '.jed'), True))
    for device, clock, inputs, y, q in eqs.FAMILIES:
        for k, body in enumerate(eqs.family_bodies(device, clock, inputs, y, q)):
            jed = runner.compile(device, body, '%s-%d' % (device, k))
            if jed:
                found.append((device, jed, True))
                break
    for k, (device, body) in enumerate(eqs.EXTRA):
        found.append(('extra-%d %s' % (k, device), runner.compile(device, body, 'extra-%d' % k), True))
    for k, (device, body) in enumerate(eqs.ATF):
        found.append(('atf-%d %s' % (k, device), runner.compile(device, body, 'atf-%d' % k), False))
    for k, (device, body) in enumerate(eqs.PLS):
        found.append(('pls-%d %s' % (k, device), runner.compile(device, body, 'pls-%d' % k), True))
    return [m for m in found if m[1]]


def device_of(runner, jed):
    out = runner.dump(jed, '--json').stdout
    return re.search(r'"device":\s*"([^"]+)"', out).group(1)


def roundtrip(runner, label, jed, names, language):
    """('pass', how) | ('refused', message) | ('fail', message)."""
    options = ['--format=' + ('abel' if language == 'portable' else language)]
    if language == 'portable':
        options.append('--profile=portable')
    if not names:
        options.append('--no-names')
    result = runner.dump(jed, *options, code=None)
    if result.returncode != 0:
        return 'refused', result.stderr.strip()
    work = runner.directory('%s-%s' % (language, re.sub(r'\W', '_', label)))
    source = work / ('r' + SUFFIX[language])
    source.write_text(result.stdout)
    device = device_of(runner, jed)
    args = ['-jxm1', '-u', runner.library] + ([device] if language == 'portable' else [])
    result = runner.run('cupl', args + [source.name], work, code=None)
    copy = work / 'r.jed'
    if result.returncode != 0 or not copy.is_file():
        return 'fail', 'does not compile:\n' + (result.stdout + result.stderr)[-1500:] + \
            '\n' + source.read_text()[:3000]
    if runner.run('jedinspect', ['--diff', copy, '--limit', 0, jed], work,
                  code=None).returncode == 0:
        return 'pass', 'fuses'
    if equations(runner, jed) == equations(runner, copy):
        return 'pass', 'equations'
    text = ''
    for mode in ([], ['--sequential', '--max-transitions', '5000000']):
        ignored = []
        while True:
            extra = ['-i', ','.join(ignored)] if ignored else []
            result = runner.run('jedcompare', ['-u', runner.library, '-d', device, *mode, *extra,
                                               jed, copy], work, code=None)
            text = result.stdout + result.stderr
            m = re.search(r'P(\d+) is indeterminate', text)
            if result.returncode == 2 and m and len(ignored) < 4 and m.group(1) not in ignored:
                ignored.append(m.group(1))  # a design that reads a floating pin
                continue
            break
        if result.returncode == 0 and (not mode or 'Equivalent:' in result.stdout):
            how = 'sequential' if mode else 'combinational'
            return 'pass', how + (' (floating P%s not compared)' % ','.join(ignored)
                                  if ignored else '')
        if result.returncode == 1:
            return 'fail', text[-1500:] + '\n' + source.read_text()[:3000]
    # too many states for a proof: random input sequences, which is no proof
    extra = ['-i', ','.join(ignored)] if ignored else []
    result = runner.run('jedcompare', ['-u', runner.library, '-d', device, '--sequential',
                                       '--sample', '500', *extra, jed, copy], work, code=None)
    if result.returncode == 3:
        return 'pass', 'sampled, no proof'
    return 'fail', text[-1500:] + '\n' + source.read_text()[:3000]


def equations(runner, jed):
    """The equations jedsim reads from a map, without names and term order."""
    data = json.loads(runner.dump(jed, '--json', '--no-names').stdout)
    out = []
    for e in data['equations']:
        groups = [sorted(' '.join(sorted(t['literals'])) for t in g) for g in e['groups']]
        out.append(json.dumps([e['signal'], e['ext'], e.get('negated'), groups,
                               e.get('clock')]))
    signals = sorted(json.dumps([s['name'], s['ext'], s['pin'], s['role'], s['low']])
                     for s in data['signals'])
    return sorted(out), signals


def formats(runner, jed):
    """--formats lists the writers; jed2pld writes the same sources."""
    listing = runner.run('jedsim', ['-u', runner.library, '--formats', jed], jed.parent).stdout
    for line in ('palasm\tyes', 'abel\tyes', 'abel --profile=portable\t'):
        assert line in listing, listing
    pds = runner.dump(jed, '--format=palasm').stdout
    assert re.search(r'^CHIP \w+ \w+$', pds, re.M) and '\nEQUATIONS\n' in pds, pds
    abl = runner.dump(jed, '--format=abel').stdout
    assert re.search(r"^  device '\w+';$", abl, re.M) and '\nend recovered\n' in abl, abl
    work = runner.directory('jed2pld')
    runner.run('jed2pld', ['-u', runner.library, '--format=palasm', '-o', work / 'j', jed], work)
    # (jed2pld does not take the names of the .pld beside the map)
    assert len((work / 'j.pds').read_text().splitlines()) == len(pds.splitlines())
    runner.run('jed2pld', ['-u', runner.library, '--format=abel', '-o', work / 'j', jed], work)
    assert len((work / 'j.abl').read_text().splitlines()) == len(abl.splitlines())
    runner.run('jedsim', ['-u', runner.library, '--equations', '--format=abel-native', jed],
               work, code=2)


def main():
    bindir = Path(sys.argv[1]).resolve()
    verbose = '--verbose' in sys.argv[2:]
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    if not library.is_file():
        print('SKIP: device library is required')
        return 77
    failures = []
    summary = {}
    with tempfile.TemporaryDirectory(prefix='jedsim-src-') as temp:
        runner = eqs.Runner(bindir, library, Path(temp))
        found = maps(runner)
        formats(runner, found[0][1])
        for label, jed, names in found:
            for language in ('palasm', 'abel', 'portable'):
                verdict, detail = roundtrip(runner, label, jed, names, language)
                counts = summary.setdefault(language, {})
                key = verdict if verdict != 'pass' else 'pass (%s)' % detail
                counts[key] = counts.get(key, 0) + 1
                if verbose or (verdict != 'pass' and language != 'portable'):
                    print('%s %s: %s: %s' % (language, label, verdict, detail.splitlines()[0]
                                             if verdict != 'fail' else detail))
                if language == 'portable':
                    continue
                if verdict == 'fail':
                    failures.append('%s %s' % (language, label))
                elif verdict == 'refused' and not any(re.search(p, detail)
                                                      for p in REFUSALS[language]):
                    failures.append('%s %s: unexpected refusal: %s' % (language, label, detail))
    for language, counts in summary.items():
        print('%s: %s' % (language, ', '.join('%d %s' % (n, k) for k, n in sorted(counts.items()))))
    for f in failures:
        print('FAIL ' + f)
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
