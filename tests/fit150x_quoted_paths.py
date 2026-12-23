#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Preserve direct fitter input and output filenames through parameter parsing."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from defects import fuses


DESIGN = '.i 2\n.o 1\n.type f\n.ilb a b\n.ob q\n.p 2\n10 1\n01 1\n.e\n'
DEVICE = 'P1504C44'


def main():
    tool = Path(sys.argv[1]).resolve()
    checks = 0
    with tempfile.TemporaryDirectory(prefix='fit150x-quoted-paths-') as directory:
        root = Path(directory)
        empty = root / 'empty-library'
        empty.mkdir()

        def fit(mode, source_name, output_name, form, input_words=None,
                output_values=None):
            nonlocal checks
            checks += 1
            work = root / str(checks)
            work.mkdir()
            source = work / source_name
            source.parent.mkdir(parents=True, exist_ok=True)
            source.write_text(DESIGN)
            output = work / output_name if output_name is not None else source.with_suffix('')
            output.parent.mkdir(parents=True, exist_ok=True)
            if form == 'positional':
                arguments = [source_name, output_name, '-dev', DEVICE]
            elif form == 'default':
                arguments = [source_name, '-dev', DEVICE]
            else:
                arguments = ['-i', *(input_words or [source_name]), '-dev', DEVICE]
                if form == 'explicit':
                    arguments += ['-o', output_name]
                elif form == 'strategy':
                    arguments += ['-str', 'o', output_name]
                elif form == 'equals':
                    arguments += ['-strategy', 'o=' + output_name]
                elif form == 'list':
                    arguments += ['-str', 'o', '=', output_name]
                elif form == 'repeated':
                    for value in output_values:
                        arguments += ['-o', value]
                else:
                    raise AssertionError(form)
            env = dict(os.environ, FITTERDIR=str(empty), FUSECRAFT_FIT150X_MODE=mode,
                       SOURCE_DATE_EPOCH='1700000000', TZ='UTC')
            result = subprocess.run([str(tool), *arguments], cwd=work, env=env,
                                    capture_output=True, text=True, timeout=60)
            log = result.stdout + result.stderr
            assert result.returncode == 0, (mode, form, arguments, result.returncode, log)
            assert 'Design fits successfully' in log, log
            assert source.read_text() == DESIGN
            for extension in ('.jed', '.fit'):
                expected = Path(str(output) + extension)
                actual = set(work.rglob('*' + extension))
                assert actual == {expected}, (mode, form, expected, actual)
                assert expected.stat().st_size > 0
            return fuses(Path(str(output) + '.jed'))

        cases = [('plain.tt2', 'plain'), ('input with spaces.tt2', 'output with spaces')]
        if os.name != 'nt':
            # Windows prohibits literal double quotes in filesystem names.
            cases += [('"leading.tt2', '"leading'),
                      ('mid"dle.tt2', 'mid"dle'),
                      ('trailing.tt2"', 'trailing"'),
                      ('"surrounded".tt2', '"surrounded"'),
                      ('white "space".tt2', 'white "space"')]
        for mode in ('legacy', 'extended'):
            reference = fit(mode, 'reference.tt2', 'reference', 'explicit')
            for source, output in cases:
                for form in ('positional', 'explicit', 'strategy', 'equals', 'list'):
                    assert fit(mode, source, output, form) == reference, (mode, source, form)
                assert fit(mode, source, None, 'default') == reference, (mode, source)
            if mode == 'extended':
                assert fit(mode, 'split input.tt2', 'split output', 'explicit',
                           ['split', 'input.tt2']) == reference
                # Extended mode joins repeated option values with commas.
                # Decode each value once before joining, preserving the
                # literal quotes and spaces in the resulting filename.
                assert fit(mode, 'repeated.tt2', 'first part,second part', 'repeated',
                           output_values=['first part', 'second part']) == reference
                if os.name != 'nt':
                    assert fit(mode, 'repeated.tt2', 'first "part",middle,"last"',
                               'repeated', output_values=[
                                   'first "part"', 'middle', '"last"']) == reference
                    assert fit(mode, 'split "input".tt2', 'split "output"', 'explicit',
                               ['split', '"input".tt2']) == reference
                    assert fit(mode, 'first "part second".tt2', 'joined "output"', 'explicit',
                               ['first "part', 'second".tt2']) == reference
            if os.name != 'nt':
                # Backslashes remain path separators, including immediately
                # before a literal quote; they are not consumed twice.
                assert fit(mode, 'folder/"input".tt2', 'folder/"output"', 'explicit',
                           ['folder\\"input".tt2']) == reference
    print(f'PASS: {checks} direct fitter filename cases in both modes')


if __name__ == '__main__':
    main()
