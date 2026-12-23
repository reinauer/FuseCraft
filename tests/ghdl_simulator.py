# SPDX-License-Identifier: BSD-2-Clause
"""Find a GHDL that can run VHDL testbenches.

The bundled runtime simulates by interpretation when its metadata says
so; an older synthesis-only bundle is skipped. A GHDL without FuseCraft
metadata, such as a system installation, is taken to simulate.
"""
import json
import os
from pathlib import Path
import shutil

SIMULATING_BACKENDS = ('interpretation-synthesis',)
SUFFIX = '.exe' if os.name == 'nt' else ''


def simulates(program):
    if not program:
        return False
    program = Path(program)
    # The macOS app links share/fusecraft/ghdl/bin/ghdl to its Helpers, so
    # look for the metadata beside the link before resolving it.
    for root in (program.parent.parent, program.resolve().parent.parent):
        metadata = root / 'fusecraft-ghdl.json'
        if metadata.is_file():
            backend = json.loads(metadata.read_text()).get('backend')
            return backend in SIMULATING_BACKENDS
    return True


def bundled(bindir):
    """The runtime installed or staged beside FuseCraft's programs."""
    program = Path(bindir).parent / 'share/fusecraft/ghdl/bin' / ('ghdl' + SUFFIX)
    return program if program.is_file() else None


def find(bindir=None, explicit=None):
    """An explicit choice, FUSECRAFT_GHDL, the bundled runtime or PATH."""
    if explicit:
        return str(explicit)
    candidates = [os.environ.get('FUSECRAFT_GHDL'),
                  bundled(bindir) if bindir else None,
                  shutil.which('ghdl')]
    for candidate in candidates:
        if candidate and Path(candidate).is_file() and simulates(candidate):
            return str(candidate)
    return None
