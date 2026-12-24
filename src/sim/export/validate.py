#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Rebuild this recovered project and prove it equal to the original map.

    python3 validate.py [--tools DIR] [--no-build]

jedsim --project wrote this directory and this script. The script runs
the build steps that project.json lists, then jedcompare proves the
rebuilt fuse map equivalent to the original (where project.json names
"unknown levels", such as a register whose clear and preset are active
together, an output unknown in both maps at the same step may agree,
and the PASS names --match-unknown), and
jedsim --options compares the device options of the two maps
(security, user code, slew rate, ...). It prints PASS, FAIL, INCONCLUSIVE or NOT RUN with the
reason, keeps the output of every command in validate.log and records
the result in project.json. The build steps run with the environment
variables project.json names, such as the fitter mode.

FuseCraft programs are taken from --tools DIR, $FUSECRAFT_BIN, the directory
of the jedsim that wrote the project, then PATH. Xilinx ISE comes from
PATH. Quartus II programs come from $FUSECRAFT_QUARTUS, MAX+PLUS II
(maxplus2) from $FUSECRAFT_MAXPLUS and the ispLEVER Classic compiler steps
(ahdl2blf, iblifopt, iblflink, idiofft and dpm for ispLSI; ahdl2blf,
mblifopt, mblflink, impsrc, abelvci, mdiofft, prefit and lpf4k for
ispMACH 4000) from $FUSECRAFT_ISPLEVER and the XACT 6.0.1 XEPLD fitter
(xemake6) from $FUSECRAFT_XEPLD: either the directory of the programs or a
command that runs the program named by its first argument in the
vendor's environment (such as a Wine or DOSBox-X wrapper), then PATH;
without the vendor tool the result is INCONCLUSIVE. --no-build compares
a map that is already built.

Exit status: 0 PASS, 1 FAIL, 2 INCONCLUSIVE, 3 NOT RUN.
"""
import argparse
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
FUSECRAFT = {'cupl', 'jedsim', 'jedcompare', 'xc95fit', 'max7fit', 'machfitr', 'jed2pld', 'csim'}
# toolchain: the variable that names the vendor programs, the programs,
# the product and where the variable points.
VENDORS = {
    'quartus': ('FUSECRAFT_QUARTUS', {'quartus_sh', 'quartus_map', 'quartus_fit', 'quartus_asm'},
                'Quartus', 'the Quartus II bin directory'),
    'maxplus': ('FUSECRAFT_MAXPLUS', {'maxplus2'}, 'MAX+PLUS II', 'the MAX+PLUS II directory'),
    'isplever': ('FUSECRAFT_ISPLEVER', {'ahdl2blf', 'iblifopt', 'iblflink', 'idiofft', 'dpm', 'mblifopt',
                                      'mblflink', 'impsrc', 'abelvci', 'mdiofft', 'prefit', 'lpf4k'},
                 'ispLEVER Classic', 'a directory of its programs'),
    'xepld': ('FUSECRAFT_XEPLD', {'xemake6'}, 'XACT 6.0.1', 'a directory holding xemake6'),
}
SUFFIX = '.exe' if os.name == 'nt' else ''
PASS, FAIL, INCONCLUSIVE, NOT_RUN = 0, 1, 2, 3
NAMES = {PASS: 'PASS', FAIL: 'FAIL', INCONCLUSIVE: 'INCONCLUSIVE', NOT_RUN: 'NOT RUN'}


def env_setting(name):
    """$FUSECRAFT_..., or until 4.0 its LinCUPL name $LINCUPL_... with a warning."""
    value = os.environ.get(name)
    legacy = 'LINCUPL_' + name[len('FUSECRAFT_'):]
    if value is None and legacy in os.environ:
        print(f'warning: {legacy} is deprecated; set {name} instead', file=sys.stderr)
        value = os.environ[legacy]
    return value


class Validation:
    def __init__(self, project, tools):
        self.project = project
        self.dirs = [d for d in (tools, env_setting('FUSECRAFT_BIN'), project.get('tools')) if d]
        library = project.get('library')
        self.library = ['-u', library] if library else []
        decoder = project.get('decoder')
        self.decoder = ['-d', decoder] if decoder else []
        self.log = open(HERE / 'validate.log', 'w', encoding='utf-8', errors='replace')
        self.env = dict(os.environ, **project.get('environment', {}))

    def command(self, tool):
        """The argument vector that starts tool, or None if it is missing."""
        if tool in FUSECRAFT:
            for d in self.dirs:
                path = Path(d) / (tool + SUFFIX)
                if path.is_file():
                    return [str(path)]
        for variable, programs, _, _ in VENDORS.values():
            setting = env_setting(variable) or ''
            if tool not in programs or not setting:
                continue
            if Path(setting).is_dir():
                for name in (tool, tool + '.exe'):
                    if (Path(setting) / name).is_file():
                        return [str(Path(setting) / name)]
                return None
            words = shlex.split(setting, posix=os.name != 'nt')
            return words + [tool] if words and shutil.which(words[0]) else None
        path = shutil.which(tool)
        return [path] if path else None

    def find(self, tool):
        return self.command(tool) is not None

    def run(self, argv):
        """argv with '{library}' replaced by the -u option; None if the tool is missing."""
        args = self.command(argv[0])
        if not args:
            return None
        for a in argv[1:]:
            args += self.library if a == '{library}' else [a]
        self.log.write('$ ' + ' '.join(args) + '\n')
        self.log.flush()
        p = subprocess.run(args, cwd=str(HERE), env=self.env, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, universal_newlines=True, errors='replace')
        self.log.write(p.stdout + f'[exit {p.returncode}]\n')
        self.log.flush()
        return p

    def build(self):
        tool = self.project.get('tool', 'FuseCraft')
        vendor = VENDORS.get(self.project.get('toolchain'))
        for step in self.project.get('steps', []):
            if not self.find(step[0]) and vendor:
                variable, _, product, where = vendor
                return INCONCLUSIVE, (f'{product} not available: {step[0]} not found; set {variable} '
                                      f'to {where} or a wrapper command')
            if not self.find(step[0]):
                return NOT_RUN, f'{step[0]} not found ({tool}); install it or put it on PATH'
        output = HERE / self.project['output']
        if output.exists():
            output.unlink()
        for step in self.project.get('steps', []):
            p = self.run(step)
            if p.returncode:
                return FAIL, f'{step[0]} failed with exit status {p.returncode}, see validate.log'
        if not output.exists():
            return FAIL, f'the build wrote no {output.name}'
        return PASS, ''

    def compare(self):
        original, output = self.project['original'], self.project['output']
        if not self.find('jedcompare'):
            return NOT_RUN, 'jedcompare not found'
        tried, reason = [], ''
        modes = [['--sequential'], ['--registers'], ['--sequential', '--max-inputs', '20'],
                 ['--sequential', '--wide']]
        # Last, where project.json names a cause ("unknown levels", such as
        # a register whose clear and preset are active together), the
        # three-valued comparison: an output unknown in both maps at the
        # same step agrees.
        if self.project.get('unknown levels'):
            modes.append(['--sequential', '--match-unknown'])
        for mode in modes:
            p = self.run(['jedcompare', '{library}', *self.decoder, *mode, original, output])
            tried.append(' '.join(mode))
            if mode[-1] == '--wide' and 'combined inputs exceed the limit' in reason:
                # --wide has no input limit: its own reason says more
                reason = ''
            if not reason:
                lines = [l for l in p.stdout.splitlines() if l.strip()]
                # why jedcompare gave up, such as a map it cannot read
                reason = ([l for l in lines if 'inconclusive:' in l] or lines or [''])[0]
            if p.returncode == 0:
                return PASS, f'{output} is equivalent to {original} (jedcompare {" ".join(mode)})'
            if p.returncode == 1:
                lines = [l for l in p.stdout.splitlines() if l.strip()][:3]
                return FAIL, f'{output} differs from {original}: ' + '; '.join(lines)
        p = self.run(['jedcompare', '{library}', *self.decoder, '--sample', '200', original, output])
        if p.returncode == 1:
            lines = [l for l in p.stdout.splitlines() if l.strip()][:3]
            return FAIL, f'{output} differs from {original}: ' + '; '.join(lines)
        if p.returncode == 3:
            return INCONCLUSIVE, (f'no proof ({", ".join(tried)}: {reason}); 200 random input '
                                  'sequences found no difference, which is not a proof')
        return INCONCLUSIVE, f'no proof ({", ".join(tried)}): {reason or "no result"}'

    def options(self, path):
        p = self.run(['jedsim', '{library}', *self.decoder, '--options', path])
        if p is None or p.returncode:
            self.unreadable = ([l for l in (p.stdout if p else '').splitlines() if l.strip()] or [path])[0]
            return None
        result = {}
        for line in p.stdout.splitlines():
            key, _, value = line.rpartition(' ')
            if key:
                result[key] = value
        return result

    def compare_options(self):
        if not self.find('jedsim'):
            return NOT_RUN, 'jedsim not found'
        before = self.options(self.project['original'])
        after = self.options(self.project['output'])
        if before is None or after is None:
            # Not a difference: jedcompare has given up on the same map.
            return INCONCLUSIVE, f'jedsim --options cannot read both maps ({self.unreadable})'
        lost = set(self.project.get('not carried', []))
        differ = []
        for key in sorted(set(before) | set(after)):
            if before.get(key) != after.get(key):
                note = ' (the project cannot set it)' if key in lost else ''
                differ.append(f'{key} {before.get(key, "absent")} became {after.get(key, "absent")}{note}')
        if differ:
            return FAIL, 'device options differ: ' + '; '.join(differ)
        return PASS, f'{len(before)} device options equal'


def record(text):
    path = HERE / 'project.json'
    project = json.loads(path.read_text(encoding='utf-8'))
    project['validation'] = text
    path.write_text(json.dumps(project, indent=2) + '\n', encoding='utf-8')


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--tools', help='directory of the FuseCraft programs')
    parser.add_argument('--no-build', action='store_true', help='compare the map that is already built')
    args = parser.parse_args()
    project = json.loads((HERE / 'project.json').read_text(encoding='utf-8'))
    v = Validation(project, args.tools)
    status, detail = PASS, ''
    if not args.no_build:
        status, detail = v.build()
    elif not (HERE / project['output']).exists():
        status, detail = NOT_RUN, f'{project["output"]} has not been built'
    if status == PASS:
        status, detail = v.compare()
        steps = [step[0] for step in project.get('steps', [])]
        if status == INCONCLUSIVE and not args.no_build and 'csim' in steps:
            detail += '; the rebuilt map passes the test vectors (csim -f)'
        if status in (PASS, INCONCLUSIVE):
            option_status, option_detail = v.compare_options()
            if option_status != PASS or status == PASS:
                detail = f'{detail}; {option_detail}'
            if option_status in (FAIL, NOT_RUN) or (option_status == INCONCLUSIVE and status == PASS):
                status = option_status
    text = f'{NAMES[status]}: {detail}'
    print(text)
    record(text)
    return status


if __name__ == '__main__':
    sys.exit(main())
